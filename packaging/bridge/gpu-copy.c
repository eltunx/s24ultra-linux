#define _GNU_SOURCE
#include "gpu-copy.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "gpu-copy-shaders.h"

#define OUT_W 1440U
#define OUT_H 3120U
#define BO_W 2048U
#define SOURCE_CACHE_SIZE 4U
#define DMA_BUF_ATTR_CAPACITY 20U

struct e3q_gpu_surface {
	EGLImageKHR image;
	GLuint renderbuffer;
	GLuint framebuffer;
	uint32_t format;
};

struct source_texture {
	bool valid;
	uint32_t fb_id;
	uint32_t gem_handle;
	uint32_t pitch;
	uint32_t offset;
	uint64_t modifier;
	dev_t dev;
	ino_t ino;
	int retained_fd;
	EGLImageKHR image;
	GLuint texture;
	uint64_t age;
};

struct e3q_gpu_copy {
	int render_fd;
	struct gbm_device *gbm;
	EGLDisplay display;
	EGLContext context;
	EGLSurface pbuffer;
	bool owns_display;
	bool has_dma_buf_modifiers;
	EGLImageKHR (*create_image)(EGLDisplay, EGLContext, EGLenum,
			EGLClientBuffer, const EGLint *);
	EGLBoolean (*destroy_image)(EGLDisplay, EGLImageKHR);
	PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_to_texture;
	PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC image_to_renderbuffer;
	GLuint program;
	GLint source_uniform;
	GLint width_uniform;
	GLint overlay_uniform;
	bool ready;
	char renderer[96];
	char version[96];
	struct source_texture sources[SOURCE_CACHE_SIZE];
	uint64_t source_age;
};

static uint64_t monotonic_ns(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * UINT64_C(1000000000) +
		(uint64_t)ts.tv_nsec;
}

static void reason(char *why, uint32_t len, const char *text)
{
	if (why && len)
		snprintf(why, len, "%s", text);
}

static bool make_current(struct e3q_gpu_copy *gpu, EGLDisplay *old_display,
		EGLContext *old_context, EGLSurface *old_draw, EGLSurface *old_read)
{
	*old_display = eglGetCurrentDisplay();
	*old_context = eglGetCurrentContext();
	*old_draw = eglGetCurrentSurface(EGL_DRAW);
	*old_read = eglGetCurrentSurface(EGL_READ);
	if (*old_context != EGL_NO_CONTEXT &&
	    !eglMakeCurrent(*old_display, EGL_NO_SURFACE, EGL_NO_SURFACE,
			EGL_NO_CONTEXT))
		return false;
	if (!eglBindAPI(EGL_OPENGL_ES_API)) {
		if (*old_context != EGL_NO_CONTEXT)
			(void)eglMakeCurrent(*old_display, *old_draw, *old_read,
				*old_context);
		return false;
	}
	if (!eglMakeCurrent(gpu->display, gpu->pbuffer, gpu->pbuffer,
			gpu->context)) {
		if (*old_display != EGL_NO_DISPLAY && *old_context != EGL_NO_CONTEXT)
			(void)eglMakeCurrent(*old_display, *old_draw, *old_read,
				*old_context);
		return false;
	}
	return true;
}

static void restore_current(struct e3q_gpu_copy *gpu, EGLDisplay old_display,
		EGLContext old_context, EGLSurface old_draw, EGLSurface old_read)
{
	(void)eglMakeCurrent(gpu->display, EGL_NO_SURFACE, EGL_NO_SURFACE,
		EGL_NO_CONTEXT);
	if (old_display != EGL_NO_DISPLAY && old_context != EGL_NO_CONTEXT)
		(void)eglMakeCurrent(old_display, old_draw, old_read, old_context);
}

static GLuint compile_shader(GLenum type, const char *source, char *why,
		uint32_t why_len)
{
	GLuint shader = glCreateShader(type);
	GLint status = GL_FALSE;
	GLint log_len = 0;
	char log[512] = { 0 };
	if (!shader) {
		reason(why, why_len, "glCreateShader failed");
		return 0;
	}
	glShaderSource(shader, 1, &source, NULL);
	glCompileShader(shader);
	glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
	if (status == GL_TRUE)
		return shader;
	glGetShaderInfoLog(shader, (GLsizei)sizeof(log) - 1, &log_len, log);
	glDeleteShader(shader);
	if (why && why_len)
		snprintf(why, why_len, "shader compile failed: %.440s", log);
	return 0;
}

static bool build_program(struct e3q_gpu_copy *gpu, char *why,
		uint32_t why_len)
{
	GLuint vs = compile_shader(GL_VERTEX_SHADER, E3Q_VERTEX_SHADER,
		why, why_len);
	GLuint fs;
	GLint status = GL_FALSE;
	GLint log_len = 0;
	char log[512] = { 0 };
	if (!vs)
		return false;
	fs = compile_shader(GL_FRAGMENT_SHADER, E3Q_FRAGMENT_SHADER,
		why, why_len);
	if (!fs) {
		glDeleteShader(vs);
		return false;
	}
	gpu->program = glCreateProgram();
	if (!gpu->program) {
		glDeleteShader(vs);
		glDeleteShader(fs);
		reason(why, why_len, "glCreateProgram failed");
		return false;
	}
	glAttachShader(gpu->program, vs);
	glAttachShader(gpu->program, fs);
	glBindAttribLocation(gpu->program, 0, "a_pos");
	glLinkProgram(gpu->program);
	glDeleteShader(vs);
	glDeleteShader(fs);
	glGetProgramiv(gpu->program, GL_LINK_STATUS, &status);
	if (status != GL_TRUE) {
		glGetProgramInfoLog(gpu->program, (GLsizei)sizeof(log) - 1,
			&log_len, log);
		if (why && why_len)
			snprintf(why, why_len, "program link failed: %.440s", log);
		glDeleteProgram(gpu->program);
		gpu->program = 0;
		return false;
	}
	gpu->source_uniform = glGetUniformLocation(gpu->program, "u_source");
	gpu->width_uniform = glGetUniformLocation(gpu->program, "u_width");
	gpu->overlay_uniform = glGetUniformLocation(gpu->program, "u_overlay");
	if (gpu->source_uniform < 0 || gpu->width_uniform < 0 ||
	    gpu->overlay_uniform < 0) {
		reason(why, why_len, "required shader uniform missing");
		glDeleteProgram(gpu->program);
		gpu->program = 0;
		return false;
	}
	return true;
}

struct e3q_gpu_copy *e3q_gpu_copy_create(int render_fd, struct gbm_device *gbm,
		char *why, uint32_t why_len)
{
	struct e3q_gpu_copy *gpu = calloc(1, sizeof(*gpu));
	EGLDisplay old_display = eglGetCurrentDisplay();
	EGLContext old_context = eglGetCurrentContext();
	EGLSurface old_draw = eglGetCurrentSurface(EGL_DRAW);
	EGLSurface old_read = eglGetCurrentSurface(EGL_READ);
	EGLenum old_api = eglQueryAPI();
	EGLDisplay display = EGL_NO_DISPLAY;
	PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display;
	EGLConfig config = NULL;
	EGLint count = 0;
	EGLint context_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLint pbuffer_attrs[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
	EGLint config_attrs[] = {
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
		EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
		EGL_NONE
	};
	EGLint surface_type = 0, renderable_type = 0;
	const char *egl_exts;
	bool old_unbound = false;
	bool gpu_current = false;
	if (!gpu)
		goto no_memory;
	gpu->render_fd = render_fd;
	gpu->gbm = gbm;
	gpu->pbuffer = EGL_NO_SURFACE;
	gpu->context = EGL_NO_CONTEXT;
	if (!gbm) {
		reason(why, why_len, "missing GBM device for independent EGL display");
		goto fail;
	}
	get_platform_display = (PFNEGLGETPLATFORMDISPLAYEXTPROC)
		eglGetProcAddress("eglGetPlatformDisplayEXT");
	if (!get_platform_display) {
		reason(why, why_len, "eglGetPlatformDisplayEXT unavailable");
		goto fail;
	}
	display = get_platform_display(EGL_PLATFORM_GBM_KHR,
			(EGLNativeDisplayType)gbm, NULL);
	if (display == EGL_NO_DISPLAY) {
		reason(why, why_len, "GBM EGL display creation failed");
		goto fail;
	}
	gpu->display = display;
	gpu->owns_display = true;
	if (!eglInitialize(display, NULL, NULL)) {
		reason(why, why_len, "GBM EGL display initialization failed");
		goto fail;
	}
	egl_exts = eglQueryString(display, EGL_EXTENSIONS);
	if (!egl_exts || !strstr(egl_exts, "EGL_EXT_image_dma_buf_import")) {
		reason(why, why_len, "EGL_EXT_image_dma_buf_import unavailable");
		goto fail;
	}
	gpu->has_dma_buf_modifiers = strstr(egl_exts,
		"EGL_EXT_image_dma_buf_import_modifiers") != NULL;
	if (!eglChooseConfig(display, config_attrs, &config, 1, &count) ||
	    count != 1 ||
	    !eglGetConfigAttrib(display, config, EGL_SURFACE_TYPE, &surface_type) ||
	    !eglGetConfigAttrib(display, config, EGL_RENDERABLE_TYPE,
			&renderable_type) ||
	    !(renderable_type & EGL_OPENGL_ES2_BIT)) {
		reason(why, why_len, "no compatible GBM EGL ES2 config");
		goto fail;
	}
	if (surface_type & EGL_PBUFFER_BIT)
		gpu->pbuffer = eglCreatePbufferSurface(display, config, pbuffer_attrs);
	if (gpu->pbuffer == EGL_NO_SURFACE) {
		if (!strstr(egl_exts, "EGL_KHR_surfaceless_context")) {
			reason(why, why_len, "GBM EGL has neither pbuffer nor surfaceless support");
			goto fail;
		}
	}
	if (!eglBindAPI(EGL_OPENGL_ES_API)) {
		reason(why, why_len, "eglBindAPI ES failed");
		goto fail;
	}
	if (old_context != EGL_NO_CONTEXT) {
		if (!eglMakeCurrent(old_display, EGL_NO_SURFACE, EGL_NO_SURFACE,
				EGL_NO_CONTEXT)) {
			reason(why, why_len, "could not release caller EGL context");
			goto fail;
		}
		old_unbound = true;
	}
	gpu->context = eglCreateContext(display, config, EGL_NO_CONTEXT,
			context_attrs);
	if (gpu->context == EGL_NO_CONTEXT) {
		reason(why, why_len, "independent GBM EGL ES2 context creation failed");
		goto fail;
	}
	if (!eglMakeCurrent(display, gpu->pbuffer, gpu->pbuffer, gpu->context)) {
		reason(why, why_len, "independent GBM EGL context activation failed");
		goto fail;
	}
	gpu_current = true;
	gpu->create_image = (void *)eglGetProcAddress("eglCreateImageKHR");
	gpu->destroy_image = (void *)eglGetProcAddress("eglDestroyImageKHR");
	gpu->image_to_texture = (void *)eglGetProcAddress(
		"glEGLImageTargetTexture2DOES");
	gpu->image_to_renderbuffer = (void *)eglGetProcAddress(
		"glEGLImageTargetRenderbufferStorageOES");
	if (!gpu->create_image || !gpu->destroy_image ||
	    !gpu->image_to_texture || !gpu->image_to_renderbuffer) {
		reason(why, why_len, "EGLImage import/renderbuffer entry points unavailable");
		goto fail;
	}
	if (!build_program(gpu, why, why_len))
		goto fail;
	glDisable(GL_BLEND);
	glDisable(GL_DITHER);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_STENCIL_TEST);
	glDisable(GL_SCISSOR_TEST);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glUseProgram(0);
	{
		const GLubyte *renderer = glGetString(GL_RENDERER);
		const GLubyte *version = glGetString(GL_VERSION);
		if (renderer)
			snprintf(gpu->renderer, sizeof(gpu->renderer), "%s",
				(const char *)renderer);
		if (version)
			snprintf(gpu->version, sizeof(gpu->version), "%s",
				(const char *)version);
	}
	(void)eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE,
		EGL_NO_CONTEXT);
	gpu_current = false;
	if (old_unbound) {
		if (!eglMakeCurrent(old_display, old_draw, old_read, old_context)) {
			reason(why, why_len, "could not restore caller EGL context");
			goto fail;
		}
	}
	(void)eglBindAPI(old_api == EGL_NONE ? EGL_OPENGL_ES_API : old_api);
	gpu->ready = true;
	return gpu;
fail:
	if (gpu_current)
		(void)eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE,
			EGL_NO_CONTEXT);
	if (old_unbound)
		(void)eglMakeCurrent(old_display, old_draw, old_read, old_context);
	if (gpu->context != EGL_NO_CONTEXT)
		eglDestroyContext(display, gpu->context);
	if (gpu->pbuffer != EGL_NO_SURFACE)
		eglDestroySurface(display, gpu->pbuffer);
	if (gpu->owns_display)
		(void)eglTerminate(display);
	(void)eglBindAPI(old_api == EGL_NONE ? EGL_OPENGL_ES_API : old_api);
	free(gpu);
	return NULL;
no_memory:
	reason(why, why_len, "GPU copy allocation failed");
	return NULL;
}

const char *e3q_gpu_copy_renderer(struct e3q_gpu_copy *gpu)
{
	return gpu && gpu->renderer[0] ? gpu->renderer : "unknown";
}

const char *e3q_gpu_copy_version(struct e3q_gpu_copy *gpu)
{
	return gpu && gpu->version[0] ? gpu->version : "unknown";
}

void e3q_gpu_copy_destroy(struct e3q_gpu_copy *gpu)
{
	EGLDisplay old_display, display;
	EGLContext old_context;
	EGLSurface old_draw, old_read;
	EGLenum old_api;
	if (!gpu)
		return;
	display = gpu->display;
	old_display = eglGetCurrentDisplay();
	old_context = eglGetCurrentContext();
	old_draw = eglGetCurrentSurface(EGL_DRAW);
	old_read = eglGetCurrentSurface(EGL_READ);
	old_api = eglQueryAPI();
	if (old_context != EGL_NO_CONTEXT)
		(void)eglMakeCurrent(old_display, EGL_NO_SURFACE,
			EGL_NO_SURFACE, EGL_NO_CONTEXT);
	if (gpu->context != EGL_NO_CONTEXT && display != EGL_NO_DISPLAY) {
		(void)eglBindAPI(EGL_OPENGL_ES_API);
		if (eglMakeCurrent(display, gpu->pbuffer, gpu->pbuffer,
				gpu->context)) {
			for (unsigned int i = 0; i < SOURCE_CACHE_SIZE; i++) {
				struct source_texture *source = &gpu->sources[i];
				if (source->texture)
					glDeleteTextures(1, &source->texture);
				if (source->image != EGL_NO_IMAGE_KHR)
					(void)gpu->destroy_image(display, source->image);
			}
			if (gpu->program)
				glDeleteProgram(gpu->program);
			(void)eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE,
				EGL_NO_CONTEXT);
		}
		if (gpu->pbuffer != EGL_NO_SURFACE)
			eglDestroySurface(display, gpu->pbuffer);
		eglDestroyContext(display, gpu->context);
	}
	if (gpu->owns_display && display != EGL_NO_DISPLAY)
		(void)eglTerminate(display);
	if (old_display != EGL_NO_DISPLAY && old_context != EGL_NO_CONTEXT) {
		(void)eglBindAPI(EGL_OPENGL_ES_API);
		(void)eglMakeCurrent(old_display, old_draw, old_read, old_context);
	}
	(void)eglBindAPI(old_api == EGL_NONE ? EGL_OPENGL_ES_API : old_api);
	for (unsigned int i = 0; i < SOURCE_CACHE_SIZE; i++) {
		if (gpu->sources[i].valid && gpu->sources[i].retained_fd >= 0)
			close(gpu->sources[i].retained_fd);
	}
	free(gpu);
}

static bool build_dma_buf_attrs(EGLint *attrs, size_t capacity,
		uint32_t width, uint32_t height, uint32_t format, int fd,
		uint32_t offset, uint32_t pitch, uint64_t modifier,
		bool pass_modifier, size_t *count)
{
	size_t n = 0;
#define ADD_PAIR(key, value) do { \
	if (capacity - n < 2) return false; \
	attrs[n++] = (key); \
	attrs[n++] = (EGLint)(value); \
} while (0)
	if (!attrs || !count)
		return false;
	ADD_PAIR(EGL_WIDTH, width);
	ADD_PAIR(EGL_HEIGHT, height);
	ADD_PAIR(EGL_LINUX_DRM_FOURCC_EXT, format);
	ADD_PAIR(EGL_DMA_BUF_PLANE0_FD_EXT, fd);
	ADD_PAIR(EGL_DMA_BUF_PLANE0_OFFSET_EXT, offset);
	ADD_PAIR(EGL_DMA_BUF_PLANE0_PITCH_EXT, pitch);
	if (pass_modifier) {
		ADD_PAIR(EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
			 modifier & UINT32_MAX);
		ADD_PAIR(EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
			 modifier >> 32);
	}
	ADD_PAIR(EGL_IMAGE_PRESERVED_KHR, EGL_TRUE);
	if (n >= capacity)
		return false;
	attrs[n++] = EGL_NONE;
	*count = n;
#undef ADD_PAIR
	return true;
}

#ifdef E3Q_GPU_COPY_IMPORT_TEST
bool e3q_gpu_copy_test_build_dma_buf_attrs(EGLint *attrs, size_t capacity,
		uint32_t width, uint32_t height, uint32_t format, int fd,
		uint32_t offset, uint32_t pitch, uint64_t modifier,
		bool pass_modifier, size_t *count)
{
	return build_dma_buf_attrs(attrs, capacity, width, height, format, fd,
		offset, pitch, modifier, pass_modifier, count);
}
#endif

static EGLImageKHR import_dmabuf(struct e3q_gpu_copy *gpu, int fd,
		uint32_t width, uint32_t height, uint32_t format, uint32_t pitch,
		uint32_t offset, uint64_t modifier, EGLint *error,
		bool *modifier_passed)
{
	EGLint attrs[DMA_BUF_ATTR_CAPACITY];
	size_t attr_count = 0;
	EGLImageKHR image;
	bool pass_modifier = modifier != DRM_FORMAT_MOD_INVALID &&
		gpu->has_dma_buf_modifiers;
	if (!build_dma_buf_attrs(attrs, sizeof(attrs) / sizeof(attrs[0]),
			width, height, format, fd, offset, pitch, modifier,
			pass_modifier, &attr_count)) {
		if (modifier_passed)
			*modifier_passed = pass_modifier;
		if (error)
			*error = EGL_BAD_PARAMETER;
		return EGL_NO_IMAGE_KHR;
	}
	while (eglGetError() != EGL_SUCCESS) { }
	image = gpu->create_image(gpu->display, EGL_NO_CONTEXT,
		EGL_LINUX_DMA_BUF_EXT, (EGLClientBuffer)NULL, attrs);
	if (modifier_passed)
		*modifier_passed = pass_modifier;
	if (error)
		*error = image == EGL_NO_IMAGE_KHR ? eglGetError() : EGL_SUCCESS;
	return image;
}

static void source_texture_clear(struct e3q_gpu_copy *gpu,
		struct source_texture *source)
{
	if (source->texture)
		glDeleteTextures(1, &source->texture);
	if (source->image != EGL_NO_IMAGE_KHR)
		(void)gpu->destroy_image(gpu->display, source->image);
	if (source->retained_fd >= 0)
		close(source->retained_fd);
	memset(source, 0, sizeof(*source));
	source->retained_fd = -1;
	source->image = EGL_NO_IMAGE_KHR;
}

static GLuint source_texture_get(struct e3q_gpu_copy *gpu, int fd,
		uint32_t fb_id, uint32_t gem_handle, uint32_t width,
		uint32_t height, uint32_t pitch, uint32_t offset,
		uint64_t modifier, char *why, uint32_t why_len)
{
	struct stat st;
	struct source_texture *slot = NULL;
	EGLint first_error = EGL_SUCCESS, second_error = EGL_SUCCESS;
	bool modifier_passed = false;
	if (fstat(fd, &st) != 0) {
		reason(why, why_len, "source dma-buf fstat failed");
		return 0;
	}
	for (unsigned int i = 0; i < SOURCE_CACHE_SIZE; i++) {
		struct source_texture *candidate = &gpu->sources[i];
		if (candidate->valid && candidate->fb_id == fb_id &&
		    candidate->gem_handle == gem_handle &&
		    candidate->pitch == pitch && candidate->offset == offset &&
		    candidate->modifier == modifier && candidate->dev == st.st_dev &&
		    candidate->ino == st.st_ino) {
			candidate->age = ++gpu->source_age;
			return candidate->texture;
		}
		if (!candidate->valid && !slot)
			slot = candidate;
		else if (!slot || (slot->valid && candidate->valid &&
				candidate->age < slot->age))
			slot = candidate;
	}
	if (!slot) {
		reason(why, why_len, "source texture cache unavailable");
		return 0;
	}
	if (slot->valid)
		source_texture_clear(gpu, slot);
	else {
		slot->retained_fd = -1;
		slot->image = EGL_NO_IMAGE_KHR;
	}
	slot->image = import_dmabuf(gpu, fd, width, height,
		DRM_FORMAT_XRGB8888, pitch, offset, modifier, &first_error,
		&modifier_passed);
	if (slot->image == EGL_NO_IMAGE_KHR) {
		if (modifier_passed) {
			slot->image = import_dmabuf(gpu, fd, width, height,
				DRM_FORMAT_XRGB8888, pitch, offset,
				DRM_FORMAT_MOD_INVALID, &second_error, NULL);
		}
		if (slot->image == EGL_NO_IMAGE_KHR) {
			if (why && why_len)
				snprintf(why, why_len,
					"source EGLImage import failed XR24 errors=0x%04x/0x%04x modifier=0x%016" PRIx64 " explicit=%d pitch=%u offset=%u",
					first_error, second_error, modifier,
					modifier_passed ? 1 : 0, pitch, offset);
			return 0;
		}
	}
	glGenTextures(1, &slot->texture);
	glBindTexture(GL_TEXTURE_2D, slot->texture);
	gpu->image_to_texture(GL_TEXTURE_2D, (GLeglImageOES)slot->image);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindTexture(GL_TEXTURE_2D, 0);
	if (!slot->texture || glGetError() != GL_NO_ERROR) {
		source_texture_clear(gpu, slot);
		reason(why, why_len, "source texture binding failed");
		return 0;
	}
	slot->retained_fd = dup(fd);
	if (slot->retained_fd < 0) {
		source_texture_clear(gpu, slot);
		reason(why, why_len, "source dma-buf reference failed");
		return 0;
	}
	slot->valid = true;
	slot->fb_id = fb_id;
	slot->gem_handle = gem_handle;
	slot->pitch = pitch;
	slot->offset = offset;
	slot->modifier = modifier;
	slot->dev = st.st_dev;
	slot->ino = st.st_ino;
	slot->age = ++gpu->source_age;
	return slot->texture;
}

struct e3q_gpu_surface *e3q_gpu_surface_create(struct e3q_gpu_copy *gpu,
		struct gbm_bo *bo, uint32_t format, char *why, uint32_t why_len)
{
	struct e3q_gpu_surface *surface = calloc(1, sizeof(*surface));
	int fd;
	GLenum status;
	if (!gpu || !gpu->ready || !bo || !surface) {
		reason(why, why_len, "invalid gpu/surface allocation");
		free(surface);
		return NULL;
	}
	surface->image = EGL_NO_IMAGE_KHR;
	surface->format = format;
	fd = gbm_bo_get_fd_for_plane(bo, 0);
	if (fd < 0) {
		reason(why, why_len, "gbm_bo_get_fd_for_plane failed");
		goto fail;
	}
	surface->image = import_dmabuf(gpu, fd,
		gbm_bo_get_width(bo), gbm_bo_get_height(bo), format,
		gbm_bo_get_stride_for_plane(bo, 0),
		gbm_bo_get_offset(bo, 0), gbm_bo_get_modifier(bo), NULL, NULL);
	close(fd);
	if (surface->image == EGL_NO_IMAGE_KHR) {
		reason(why, why_len, "target eglCreateImageKHR failed");
		goto fail;
	}
	{
		EGLDisplay old_display;
		EGLContext old_context;
		EGLSurface old_draw, old_read;
		if (!make_current(gpu, &old_display, &old_context,
				&old_draw, &old_read)) {
			reason(why, why_len, "target make-current failed");
			goto fail;
		}
		glGenRenderbuffers(1, &surface->renderbuffer);
		glBindRenderbuffer(GL_RENDERBUFFER, surface->renderbuffer);
		gpu->image_to_renderbuffer(GL_RENDERBUFFER, surface->image);
		glGenFramebuffers(1, &surface->framebuffer);
		glBindFramebuffer(GL_FRAMEBUFFER, surface->framebuffer);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			GL_RENDERBUFFER, surface->renderbuffer);
		status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glBindRenderbuffer(GL_RENDERBUFFER, 0);
		restore_current(gpu, old_display, old_context, old_draw, old_read);
	}
	if (status != GL_FRAMEBUFFER_COMPLETE) {
		if (why && why_len)
			snprintf(why, why_len, "target FBO incomplete 0x%04x",
				status);
		goto fail;
	}
	return surface;
fail:
	e3q_gpu_surface_destroy(gpu, surface);
	return NULL;
}

void e3q_gpu_surface_destroy(struct e3q_gpu_copy *gpu,
		struct e3q_gpu_surface *surface)
{
	if (!surface)
		return;
	if (gpu && gpu->ready) {
		EGLDisplay old_display;
		EGLContext old_context;
		EGLSurface old_draw, old_read;
		if (make_current(gpu, &old_display, &old_context,
				&old_draw, &old_read)) {
			if (surface->framebuffer)
				glDeleteFramebuffers(1, &surface->framebuffer);
			if (surface->renderbuffer)
				glDeleteRenderbuffers(1, &surface->renderbuffer);
			restore_current(gpu, old_display, old_context,
				old_draw, old_read);
		}
		if (surface->image != EGL_NO_IMAGE_KHR)
			gpu->destroy_image(gpu->display, surface->image);
	}
	free(surface);
}

static void draw_surface(struct e3q_gpu_copy *gpu,
		struct e3q_gpu_surface *target, GLuint source_texture,
		uint32_t width, uint32_t height, uint32_t dest_x, bool overlay)
{
	static const GLfloat vertices[] = {
		-1.0f, -1.0f,
		 3.0f, -1.0f,
		-1.0f,  3.0f,
	};
	glBindFramebuffer(GL_FRAMEBUFFER, target->framebuffer);
	glViewport((GLint)dest_x, 0, (GLsizei)width, (GLsizei)height);
	glDisable(GL_BLEND);
	glDisable(GL_DITHER);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_STENCIL_TEST);
	glDisable(GL_SCISSOR_TEST);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glUseProgram(gpu->program);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, source_texture);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glUniform1i(gpu->source_uniform, 0);
	glUniform1f(gpu->width_uniform, (GLfloat)width);
	glUniform1f(gpu->overlay_uniform, overlay ? 1.0f : 0.0f);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, vertices);
	glEnableVertexAttribArray(0);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glDisableVertexAttribArray(0);
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

bool e3q_gpu_copy_pair(struct e3q_gpu_copy *gpu, int source_prime_fd,
		uint32_t source_fb, uint32_t source_handle,
		uint32_t source_width, uint32_t source_height, uint32_t source_pitch,
		uint32_t source_offset, uint64_t source_modifier,
		uint32_t phase_x, struct e3q_gpu_surface *primary,
		struct e3q_gpu_surface *overlay, uint64_t *elapsed_ns,
		char *why, uint32_t why_len)
{
	uint64_t start = monotonic_ns();
	EGLDisplay old_display;
	EGLContext old_context;
	EGLSurface old_draw, old_read;
	GLuint source_texture = 0;
	bool ok = false;
	const char *gl_exts;
	if (!gpu || !gpu->ready || !primary || !overlay ||
	    source_width != OUT_W || source_height != OUT_H ||
	    source_pitch < OUT_W * 4U || phase_x != 64U) {
		reason(why, why_len, "source/target contract mismatch");
		return false;
	}
	/* If Phoc's producer context is current on this thread, retire its work
	 * before switching to the independent GBM context. The imported DMA-BUF
	 * still relies on the driver's implicit fence handling when no producer
	 * context is current here. */
	if (eglGetCurrentContext() != EGL_NO_CONTEXT)
		glFinish();
	if (!make_current(gpu, &old_display, &old_context, &old_draw, &old_read)) {
		reason(why, why_len, "frame make-current failed");
		return false;
	}
	gl_exts = (const char *)glGetString(GL_EXTENSIONS);
	if (!gl_exts || !strstr(gl_exts, "GL_OES_EGL_image")) {
		reason(why, why_len, "GL_OES_EGL_image unavailable");
		goto out;
	}
	source_texture = source_texture_get(gpu, source_prime_fd, source_fb,
		source_handle, source_width, source_height, source_pitch,
		source_offset, source_modifier,
		why, why_len);
	if (!source_texture)
		goto out;
	draw_surface(gpu, primary, source_texture, source_width,
		source_height, 0, false);
	draw_surface(gpu, overlay, source_texture, source_width,
		source_height, phase_x, true);
	glFinish();
	if (glGetError() != GL_NO_ERROR) {
		reason(why, why_len, "copy draw GL error");
		goto out;
	}
	ok = true;
out:
	restore_current(gpu, old_display, old_context, old_draw, old_read);
	if (elapsed_ns) {
		uint64_t end = monotonic_ns();
		*elapsed_ns = end >= start ? end - start : 0;
	}
	return ok;
}
