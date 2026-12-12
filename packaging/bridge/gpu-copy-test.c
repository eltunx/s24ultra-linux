#define _GNU_SOURCE
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gpu-copy-shaders.h"

#define W 1440U
#define H 3120U
#define BO_W 2048U

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok = GL_FALSE;
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (ok != GL_TRUE)
		return 0;
	return s;
}

static GLuint program_create(void)
{
	GLuint vs = shader(GL_VERTEX_SHADER, E3Q_VERTEX_SHADER);
	GLuint fs = shader(GL_FRAGMENT_SHADER, E3Q_FRAGMENT_SHADER);
	GLuint p = glCreateProgram();
	GLint ok = GL_FALSE;
	glAttachShader(p, vs);
	glAttachShader(p, fs);
	glBindAttribLocation(p, 0, "a_pos");
	glLinkProgram(p);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	glDeleteShader(vs);
	glDeleteShader(fs);
	return ok == GL_TRUE ? p : 0;
}

static bool render(GLuint p, GLuint src, GLuint fbo, GLuint dst_texture,
		float dest_x,
		bool overlay, const uint8_t *pixels, const char *label)
{
	static const GLfloat vertices[] = { -1.f,-1.f, 3.f,-1.f, -1.f,3.f };
	GLint u_src = glGetUniformLocation(p, "u_source");
	GLint u_w = glGetUniformLocation(p, "u_width");
	GLint u_o = glGetUniformLocation(p, "u_overlay");
	uint8_t *actual = calloc(BO_W * H, 4);
	bool ok = true;
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
		GL_TEXTURE_2D, dst_texture, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return false;
	glViewport((GLint)dest_x, 0, W, H);
	glDisable(GL_BLEND);
	glDisable(GL_DITHER);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_STENCIL_TEST);
	glDisable(GL_SCISSOR_TEST);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glUseProgram(p);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, src);
	glUniform1i(u_src, 0);
	glUniform1f(u_w, W);
	glUniform1f(u_o, overlay ? 1.f : 0.f);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, vertices);
	glEnableVertexAttribArray(0);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glDisableVertexAttribArray(0);
	glReadPixels(0, 0, BO_W, H, GL_RGBA, GL_UNSIGNED_BYTE, actual);
	for (uint32_t y = 0; y < H && ok; y++) {
		for (uint32_t x = 0; x < BO_W; x++) {
			const uint8_t *got = actual + ((size_t)y * BO_W + x) * 4U;
			const uint8_t *want = NULL;
			uint8_t zero[4] = { 0,0,0,0 };
			if (!overlay && x < W)
				want = pixels + ((size_t)y * W + x) * 4U;
			else if (overlay && x >= (uint32_t)dest_x &&
				x < (uint32_t)dest_x + W) {
				uint32_t sx = x - (uint32_t)dest_x;
				if (((sx / 64U) & 1U) == 0U) {
					want = pixels + ((size_t)y * W + sx) * 4U;
				} else {
					/* The R13 shader discards alpha-zero bands. The BO is
					 * zeroed before scanout, so these bytes must remain zero
					 * on every later frame as well. */
					want = zero;
				}
			} else {
				want = zero;
			}
			if (memcmp(got, want, 4) != 0) {
				fprintf(stderr,
					"%s mismatch x=%u y=%u got=%u,%u,%u,%u want=%u,%u,%u,%u\n",
					label, x, y, got[0], got[1], got[2], got[3],
					want[0], want[1], want[2], want[3]);
				ok = false;
				break;
			}
		}
	}
	free(actual);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	return ok;
}

int main(void)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display;
	EGLDisplay display;
	EGLConfig config;
	EGLContext context;
	EGLSurface surface;
	EGLint count = 0;
	EGLint config_attrs[] = {
		EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
		EGL_ALPHA_SIZE, 8, EGL_NONE
	};
	EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLint pb_attrs[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
	uint8_t *pixels = calloc(W * H, 4);
	uint8_t *zeros = calloc(BO_W * H, 4);
	GLuint source, primary, overlay, fbo, p;
	bool ok;
	if (!pixels || !zeros)
		return 2;
	for (uint32_t y = 0; y < H; y++) {
		for (uint32_t x = 0; x < W; x++) {
			uint8_t *v = pixels + ((size_t)y * W + x) * 4U;
			v[0] = (uint8_t)(x * 13U + y * 17U);
			v[1] = (uint8_t)(x * 7U + y * 29U);
			v[2] = (uint8_t)(x * 3U + y * 43U);
			v[3] = 255;
		}
	}
	get_platform_display = (PFNEGLGETPLATFORMDISPLAYEXTPROC)
		eglGetProcAddress("eglGetPlatformDisplayEXT");
	if (!get_platform_display)
		return 3;
	display = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA,
		EGL_DEFAULT_DISPLAY, NULL);
	if (display == EGL_NO_DISPLAY || !eglInitialize(display, NULL, NULL))
		return 4;
	if (!eglBindAPI(EGL_OPENGL_ES_API) ||
	    !eglChooseConfig(display, config_attrs, &config, 1, &count) ||
	    count != 1)
		return 5;
	context = eglCreateContext(display, config, EGL_NO_CONTEXT, ctx_attrs);
	if (context == EGL_NO_CONTEXT)
		return 6;
	surface = eglCreatePbufferSurface(display, config, pb_attrs);
	if (surface == EGL_NO_SURFACE ||
	    !eglMakeCurrent(display, surface, surface, context))
		return 7;
	p = program_create();
	if (!p)
		return 8;
	glGenTextures(1, &source);
	glBindTexture(GL_TEXTURE_2D, source);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA,
		GL_UNSIGNED_BYTE, pixels);
	glGenTextures(1, &primary);
	glBindTexture(GL_TEXTURE_2D, primary);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, BO_W, H, 0, GL_RGBA,
		GL_UNSIGNED_BYTE, zeros);
	glGenTextures(1, &overlay);
	glBindTexture(GL_TEXTURE_2D, overlay);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, BO_W, H, 0, GL_RGBA,
		GL_UNSIGNED_BYTE, zeros);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
		GL_TEXTURE_2D, primary, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return 9;
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
		GL_TEXTURE_2D, overlay, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return 10;
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	ok = render(p, source, fbo, primary, 0, false, pixels, "primary") &&
		render(p, source, fbo, overlay, 64, true, pixels, "overlay");
	if (ok) {
		/* A second, different frame proves discarded stripes retain their
		 * initialized transparent contents instead of exposing stale pixels. */
		for (uint32_t y = 0; y < H; y++) {
			for (uint32_t x = 0; x < W; x++) {
				uint8_t *v = pixels + ((size_t)y * W + x) * 4U;
				v[0] = (uint8_t)(255U - v[0]);
				v[1] = (uint8_t)(x * 19U + y * 5U);
				v[2] = (uint8_t)(x * 11U + y * 31U);
			}
		}
		glBindTexture(GL_TEXTURE_2D, source);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA,
			GL_UNSIGNED_BYTE, pixels);
		ok = render(p, source, fbo, primary, 0, false, pixels, "primary-frame2") &&
			render(p, source, fbo, overlay, 64, true, pixels, "overlay-frame2");
	}
	glFinish();
	printf("E3Q_R13_SHADER_HOST_EGL=%s renderer=%s version=%s bytes_checked=%u frames=2 discarded_overlay_bytes=verified-zero\n",
		ok ? "PASS" : "FAIL",
		(const char *)glGetString(GL_RENDERER),
		(const char *)glGetString(GL_VERSION), BO_W * H * 8U);
	return ok ? 0 : 11;
}
