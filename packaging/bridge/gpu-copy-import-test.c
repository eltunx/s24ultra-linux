#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <drm_fourcc.h>

extern bool e3q_gpu_copy_test_build_dma_buf_attrs(EGLint *attrs,
		size_t capacity, uint32_t width, uint32_t height, uint32_t format,
		int fd, uint32_t offset, uint32_t pitch, uint64_t modifier,
		bool pass_modifier, size_t *count);

static int fail(const char *what)
{
	fprintf(stderr, "FAIL: %s\n", what);
	return 1;
}

int main(void)
{
	EGLint attrs[21];
	size_t count = 0;
	const uint64_t modifier = UINT64_C(0x0123456789abcdef);
	for (size_t i = 0; i < sizeof(attrs) / sizeof(attrs[0]); i++)
		attrs[i] = 0x5a5a5a5a;
	if (!e3q_gpu_copy_test_build_dma_buf_attrs(attrs, 20, 1440, 3120,
		DRM_FORMAT_XRGB8888, 17, 64, 8192, modifier, true, &count))
		return fail("full modifier attribute list rejected");
	if (count != 19 || attrs[18] != EGL_NONE ||
	    attrs[8] != EGL_DMA_BUF_PLANE0_OFFSET_EXT || attrs[9] != 64 ||
	    attrs[10] != EGL_DMA_BUF_PLANE0_PITCH_EXT || attrs[11] != 8192 ||
	    attrs[12] != EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT ||
	    (uint32_t)attrs[13] != UINT32_C(0x89abcdef) ||
	    attrs[14] != EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT ||
	    (uint32_t)attrs[15] != UINT32_C(0x01234567))
		return fail("offset, pitch, modifier halves, or terminator mismatch");
	if (attrs[19] != 0x5a5a5a5a || attrs[20] != 0x5a5a5a5a)
		return fail("full attribute list wrote beyond EGL_NONE");
	for (size_t i = 0; i < sizeof(attrs) / sizeof(attrs[0]); i++)
		attrs[i] = 0x5a5a5a5a;
	count = 0;
	if (e3q_gpu_copy_test_build_dma_buf_attrs(attrs, 18, 1440, 3120,
		DRM_FORMAT_XRGB8888, 17, 64, 8192, modifier, true, &count))
		return fail("short capacity unexpectedly accepted");
	if (attrs[18] != 0x5a5a5a5a || attrs[19] != 0x5a5a5a5a)
		return fail("short-capacity path wrote past supplied storage");
	for (size_t i = 0; i < sizeof(attrs) / sizeof(attrs[0]); i++)
		attrs[i] = 0x5a5a5a5a;
	count = 0;
	if (!e3q_gpu_copy_test_build_dma_buf_attrs(attrs, 20, 1440, 3120,
		DRM_FORMAT_XRGB8888, 17, 0, 5760, DRM_FORMAT_MOD_INVALID,
		false, &count))
		return fail("implicit-modifier attribute list rejected");
	if (count != 15 || attrs[14] != EGL_NONE ||
	    attrs[12] != EGL_IMAGE_PRESERVED_KHR || attrs[13] != EGL_TRUE)
		return fail("implicit modifier attribute list malformed");
	if (attrs[15] != 0x5a5a5a5a)
		return fail("implicit modifier list wrote past terminator");
	puts("E3Q_R12_DMA_BUF_EGL_IMPORT_ATTRS=PASS explicit-offset-pitch-modifier=19-entries capacity-checked implicit=15-entries");
	return 0;
}
