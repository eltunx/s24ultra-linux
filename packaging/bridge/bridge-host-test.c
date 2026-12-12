#define _GNU_SOURCE
#include <assert.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge.c"

static void check_copy(void)
{
	const uint32_t width = 260U, alloc_width = 384U, height = 2U;
	const uint32_t src_pitch = width * 4U, dst_pitch = alloc_width * 4U;
	const uint32_t dest_x = 64U;
	uint8_t src[2U * 260U * 4U];
	uint8_t before[sizeof(src)];
	uint8_t b[2U * 384U * 4U];
	uint32_t y, x;
	memset(src, 0, sizeof(src));
	memset(b, 0xa5, sizeof(b));
	for (y = 0; y < height; y++) {
		for (x = 0; x < width; x++) {
			uint8_t *p = src + (size_t)y * src_pitch + (size_t)x * 4U;
			p[0] = (uint8_t)(11U + y * 29U + x * 3U);
			p[1] = (uint8_t)(31U + y * 17U + x * 5U);
			p[2] = (uint8_t)(51U + y * 13U + x * 7U);
			p[3] = (uint8_t)(71U + y * 11U + x * 9U);
		}
	}
	memcpy(before, src, sizeof(src));
	assert(copy_overlay_visible_xrgb8888(src, src_pitch, b, dst_pitch,
					      alloc_width, width, height, dest_x));
	for (y = 0; y < height; y++) {
		for (x = 0; x < width; x++) {
			const uint8_t *base = src + (size_t)y * src_pitch + (size_t)x * 4U;
			const uint8_t *overlay = b + (size_t)y * dst_pitch +
				(size_t)(dest_x + x) * 4U;
			uint8_t alpha = ((x / 64U) & 1U) ? 0U : 255U;
			assert(overlay[3] == alpha);
			if (alpha)
				assert(memcmp(overlay, base, 3U) == 0);
			for (uint32_t c = 0; c < 3U; c++)
				assert((alpha ? overlay[c] : base[c]) == base[c]);
		}
		for (x = 0; x < dest_x; x++)
			assert(b[(size_t)y * dst_pitch + (size_t)x * 4U] == 0xa5);
		for (x = dest_x + width; x < alloc_width; x++)
			assert(b[(size_t)y * dst_pitch + (size_t)x * 4U] == 0xa5);
	}
	assert(memcmp(src, before, sizeof(src)) == 0);
	assert(!copy_overlay_visible_xrgb8888(src, src_pitch - 1U, b, dst_pitch,
					      alloc_width, width, height, dest_x));
	assert(!copy_overlay_visible_xrgb8888(src, src_pitch, b, dst_pitch,
					      alloc_width, width, height, 125U));
	puts("direct-primary sparse overlay: PASS; primary remains byte-identical, overlay RGB matches opaque bands, alpha boundaries composite to the exact source");
}

static void check_parallel_copy(void)
{
	const uint32_t width = 1440U, alloc_width = 2048U, height = 12U;
	const uint32_t src_pitch = width * 4U, dst_pitch = alloc_width * 4U;
	const uint32_t dest_x = 64U;
	size_t src_bytes = (size_t)src_pitch * height;
	size_t dst_bytes = (size_t)dst_pitch * height;
	uint8_t *src = malloc(src_bytes);
	uint8_t *before = malloc(src_bytes);
	uint8_t *b = malloc(dst_bytes);
	uint32_t y, x, iteration;
	assert(src && before && b);
	for (iteration = 0; iteration < 16U; iteration++) {
		memset(b, 0x5a, dst_bytes);
		for (y = 0; y < height; y++) {
			for (x = 0; x < width; x++) {
				uint8_t *p = src + (size_t)y * src_pitch + (size_t)x * 4U;
				p[0] = (uint8_t)(x + 3U * y + iteration * 17U);
				p[1] = (uint8_t)(7U * x + y + iteration * 29U);
				p[2] = (uint8_t)(x ^ (y * 19U) ^ iteration);
				p[3] = (uint8_t)(0x40U + y + iteration);
			}
		}
		memcpy(before, src, src_bytes);
		assert(copy_overlay_visible_xrgb8888(src, src_pitch, b, dst_pitch,
						      alloc_width, width, height,
						      dest_x));
		assert(memcmp(src, before, src_bytes) == 0);
		for (y = 0; y < height; y++) {
			for (x = 0; x < width; x++) {
				const uint8_t *base = src + (size_t)y * src_pitch +
					(size_t)x * 4U;
				const uint8_t *overlay = b + (size_t)y * dst_pitch +
					(size_t)(dest_x + x) * 4U;
				uint8_t alpha = ((x / 64U) & 1U) ? 0U : 255U;
				assert(overlay[3] == alpha);
				if (alpha)
					assert(memcmp(overlay, base, 3U) == 0);
				for (uint32_t c = 0; c < 3U; c++)
					assert((alpha ? overlay[c] : base[c]) == base[c]);
			}
			for (x = 0; x < dest_x; x++)
				assert(b[(size_t)y * dst_pitch + (size_t)x * 4U] == 0x5a);
			for (x = dest_x + width; x < alloc_width; x++)
				assert(b[(size_t)y * dst_pitch + (size_t)x * 4U] == 0x5a);
		}
	}
	assert(g_copy_pool.available &&
	       g_copy_pool.started == COPY_BACKGROUND_WORKERS);
	free(b);
	free(before);
	free(src);
	puts("parallel sparse overlay 1440x12 x16: PASS; four-way updates preserve source, output alpha for every pixel, and composite exactly to each changing source frame");
}
static void check_full_frame_dynamic_sparse_overlay(void)
{
	const uint32_t width = OUT_W, alloc_width = BO_W, height = OUT_H;
	const uint32_t src_pitch = width * 4U, dst_pitch = alloc_width * 4U;
	const uint32_t dest_x = PHASE_X;
	const size_t src_bytes = (size_t)src_pitch * height;
	const size_t dst_bytes = (size_t)dst_pitch * height;
	uint8_t *src = malloc(src_bytes);
	uint8_t *before = malloc(src_bytes);
	uint8_t *b = malloc(dst_bytes);
	uint32_t iteration, y, x;
	assert(src && before && b);
	assert(alloc_width >= dest_x + width);
	for (iteration = 0; iteration < 3U; iteration++) {
		size_t i;
		memset(b, 0x5a, dst_bytes);
		for (i = 0; i < src_bytes; i++)
			src[i] = (uint8_t)(i * 37U + iteration * 53U + (i >> 11));
		memcpy(before, src, src_bytes);
		assert(copy_overlay_visible_xrgb8888(src, src_pitch, b, dst_pitch,
						      alloc_width, width, height,
						      dest_x));
		assert(memcmp(src, before, src_bytes) == 0);
		for (y = 0; y < height; y++) {
			for (x = 0; x < width; x++) {
				const uint8_t *base = src + (size_t)y * src_pitch +
					(size_t)x * 4U;
				const uint8_t *overlay = b + (size_t)y * dst_pitch +
					(size_t)(dest_x + x) * 4U;
				const uint8_t *composited =
					overlay[3] ? overlay : base;
				const uint8_t expected_alpha =
					((x / 64U) & 1U) ? 0U : 255U;
				assert(overlay[3] == expected_alpha);
				assert(memcmp(composited, base, 3U) == 0);
			}
			for (x = 0; x < dest_x; x++)
				assert(b[(size_t)y * dst_pitch + (size_t)x * 4U] ==
				       0x5a);
			for (x = dest_x + width; x < alloc_width; x++)
				assert(b[(size_t)y * dst_pitch + (size_t)x * 4U] ==
				       0x5a);
		}
	}
	free(b);
	free(before);
	free(src);
	puts("full-frame sparse overlay 1440x3120 x3: PASS; dynamic source, 64-pixel phase/tail, all alpha bytes, unchanged primary, and exact binary blend");
}

static void check_padded_primary_copy(void)
{
	const uint32_t width = 17U, alloc_width = 32U, height = 5U;
	const uint32_t src_pitch = width * 4U + 12U;
	const uint32_t dst_pitch = alloc_width * 4U;
	const size_t src_bytes = (size_t)src_pitch * height;
	const size_t dst_bytes = (size_t)dst_pitch * height;
	uint8_t *src = malloc(src_bytes);
	uint8_t *dst = malloc(dst_bytes);
	uint8_t *before = malloc(src_bytes);
	uint32_t x, y, c;
	assert(src && dst && before);
	for (y = 0; y < height; y++)
		for (x = 0; x < src_pitch; x++)
			src[(size_t)y * src_pitch + x] =
				(uint8_t)(x * 13U + y * 47U + 5U);
	memcpy(before, src, src_bytes);
	memset(dst, 0xa5, dst_bytes);
	assert(copy_padded_primary_xrgb8888(src, src_pitch, dst, dst_pitch,
					    alloc_width, width, height));
	assert(memcmp(src, before, src_bytes) == 0);
	for (y = 0; y < height; y++) {
		const uint8_t *s = src + (size_t)y * src_pitch;
		const uint8_t *d = dst + (size_t)y * dst_pitch;
		assert(memcmp(s, d, (size_t)width * 4U) == 0);
		for (x = width * 4U; x < dst_pitch; x++)
			assert(d[x] == 0);
		for (c = 0; c < 4U; c++)
			assert(d[(size_t)(width - 1U) * 4U + c] ==
			       s[(size_t)(width - 1U) * 4U + c]);
	}
	assert(!copy_padded_primary_xrgb8888(src, src_pitch, dst, dst_pitch,
					     width - 1U, width, height));
	assert(!copy_padded_primary_xrgb8888(src, width * 4U - 1U, dst,
					     dst_pitch, alloc_width,
					     width, height));
	free(before);
	free(dst);
	free(src);
	puts("padded primary copy: PASS; dynamic visible XR24 bytes are exact at a wider row stride, tail initialized, invalid pitch/allocation rejected");
}

static void check_full_resolution_padded_primary_copy(void)
{
	const uint32_t width = OUT_W, alloc_width = BO_W, height = OUT_H;
	const uint32_t src_pitch = width * 4U, dst_pitch = alloc_width * 4U;
	const size_t src_bytes = (size_t)src_pitch * height;
	const size_t dst_bytes = (size_t)dst_pitch * height;
	uint8_t *src = malloc(src_bytes);
	uint8_t *before = malloc(src_bytes);
	uint8_t *dst = malloc(dst_bytes);
	uint32_t iteration, y;
	assert(src && before && dst);
	for (iteration = 0; iteration < 2U; iteration++) {
		size_t i;
		for (i = 0; i < src_bytes; i++)
			src[i] = (uint8_t)(i * 31U + (i >> 9) + iteration * 73U);
		memcpy(before, src, src_bytes);
		memset(dst, 0xa5, dst_bytes);
		assert(copy_padded_primary_xrgb8888(src, src_pitch, dst, dst_pitch,
						    alloc_width, width, height));
		assert(memcmp(src, before, src_bytes) == 0);
		for (y = 0; y < height; y++) {
			const uint8_t *s = src + (size_t)y * src_pitch;
			const uint8_t *d = dst + (size_t)y * dst_pitch;
			assert(memcmp(s, d, src_pitch) == 0);
			for (size_t x = src_pitch; x < dst_pitch; x++)
				assert(d[x] == 0);
		}
	}
	free(dst);
	free(before);
	free(src);
	puts("full-resolution padded primary 1440x3120 x2: PASS; every changing visible byte is preserved with pitch8192 and initialized tail");
}

static void check_fused_pair_small(void)
{
	const uint32_t width = 260U, alloc_width = 384U, height = 5U;
	const uint32_t src_pitch = width * 4U + 8U;
	const uint32_t dst_pitch = alloc_width * 4U;
	const size_t src_bytes = (size_t)src_pitch * height;
	const size_t dst_bytes = (size_t)dst_pitch * height;
	uint8_t *src = malloc(src_bytes);
	uint8_t *before = malloc(src_bytes);
	uint8_t *primary = malloc(dst_bytes);
	uint8_t *primary_ref = malloc(dst_bytes);
	uint8_t *overlay = malloc(dst_bytes);
	uint8_t *overlay_ref = malloc(dst_bytes);
	uint32_t iteration, i;
	assert(src && before && primary && primary_ref && overlay && overlay_ref);
	for (iteration = 0; iteration < 7U; iteration++) {
		for (i = 0; i < src_bytes; i++)
			src[i] = (uint8_t)(i * 13U + iteration * 31U);
		memcpy(before, src, src_bytes);
		memset(primary, 0xa5, dst_bytes);
		memset(primary_ref, 0xa5, dst_bytes);
		memset(overlay, 0x5a, dst_bytes);
		memset(overlay_ref, 0x5a, dst_bytes);
		assert(copy_padded_primary_xrgb8888(src, src_pitch,
						   primary_ref, dst_pitch,
						   alloc_width, width, height));
		assert(copy_overlay_visible_xrgb8888(src, src_pitch,
						      overlay_ref, dst_pitch,
						      alloc_width, width, height,
						      PHASE_X));
		assert(copy_pair_visible_xrgb8888(src, src_pitch, primary,
						   dst_pitch, overlay,
						   dst_pitch, alloc_width,
						   width, height, PHASE_X));
		assert(memcmp(src, before, src_bytes) == 0);
		assert(memcmp(primary, primary_ref, dst_bytes) == 0);
		assert(memcmp(overlay, overlay_ref, dst_bytes) == 0);
	}
	assert(!copy_pair_visible_xrgb8888(src, width * 4U - 1U,
						   primary, dst_pitch,
						   overlay, dst_pitch,
						   alloc_width, width, height,
						   PHASE_X));
	free(overlay_ref);
	free(overlay);
	free(primary_ref);
	free(primary);
	free(before);
	free(src);
	puts("fused padded primary + phase overlay small dynamic frames: PASS; byte-identical to R5 two-pass reference, source untouched, invalid pitch rejected");
}

static void check_fused_pair_full_resolution(void)
{
	const uint32_t width = OUT_W, alloc_width = BO_W, height = OUT_H;
	const uint32_t src_pitch = width * 4U, dst_pitch = alloc_width * 4U;
	const size_t src_bytes = (size_t)src_pitch * height;
	const size_t dst_bytes = (size_t)dst_pitch * height;
	uint8_t *src = malloc(src_bytes);
	uint8_t *primary = malloc(dst_bytes);
	uint8_t *primary_ref = malloc(dst_bytes);
	uint8_t *overlay = malloc(dst_bytes);
	uint8_t *overlay_ref = malloc(dst_bytes);
	uint32_t iteration;
	assert(src && primary && primary_ref && overlay && overlay_ref);
	for (iteration = 0; iteration < 2U; iteration++) {
		size_t i;
		for (i = 0; i < src_bytes; i++)
			src[i] = (uint8_t)(i * 37U + (i >> 11) +
					    iteration * 53U);
		memset(primary, 0xa5, dst_bytes);
		memset(primary_ref, 0xa5, dst_bytes);
		memset(overlay, 0x5a, dst_bytes);
		memset(overlay_ref, 0x5a, dst_bytes);
		assert(copy_padded_primary_xrgb8888(src, src_pitch,
						   primary_ref, dst_pitch,
						   alloc_width, width, height));
		assert(copy_overlay_visible_xrgb8888(src, src_pitch,
						      overlay_ref, dst_pitch,
						      alloc_width, width, height,
						      PHASE_X));
		assert(copy_pair_visible_xrgb8888(src, src_pitch, primary,
						   dst_pitch, overlay,
						   dst_pitch, alloc_width,
						   width, height, PHASE_X));
		assert(memcmp(primary, primary_ref, dst_bytes) == 0);
		assert(memcmp(overlay, overlay_ref, dst_bytes) == 0);
	}
	assert(g_copy_pool.available &&
	       g_copy_pool.started == COPY_BACKGROUND_WORKERS);
	free(overlay_ref);
	free(overlay);
	free(primary_ref);
	free(primary);
	free(src);
	puts("fused padded primary + phase overlay 1440x3120 x2: PASS; four-worker outputs byte-identical to both R5 reference outputs on changing full frames");
}

static void check_static_mask_full_resolution(void)
{
	const uint32_t width = OUT_W, alloc_width = BO_W, height = OUT_H;
	const uint32_t src_pitch = width * 4U, dst_pitch = alloc_width * 4U;
	const size_t src_bytes = (size_t)src_pitch * height;
	const size_t dst_bytes = (size_t)dst_pitch * height;
	uint8_t *src = malloc(src_bytes);
	uint8_t *before = malloc(src_bytes);
	uint8_t *primary = malloc(dst_bytes);
	uint8_t *overlay = malloc(dst_bytes);
	uint32_t iteration, y, x;
	assert(src && before && primary && overlay);
	memset(primary, 0xa5, dst_bytes);
	memset(overlay, 0x5a, dst_bytes);
	assert(initialize_pair_contents(primary, dst_pitch, overlay, dst_pitch,
					alloc_width, width, height, PHASE_X));
	/* Initialization zeros unused columns and the row tail once. */
	for (y = 0; y < height; y++) {
		const uint8_t *pa = primary + (size_t)y * dst_pitch;
		const uint8_t *ob = overlay + (size_t)y * dst_pitch;
		for (x = 0; x < alloc_width; x++) {
			const uint8_t expected_alpha =
				x >= PHASE_X && x < PHASE_X + width &&
				(((x - PHASE_X) / 64U) & 1U) == 0 ? 255U : 0U;
			assert(pa[(size_t)x * 4U] == 0);
			assert(ob[(size_t)x * 4U] == 0);
			assert(ob[(size_t)x * 4U + 3U] == expected_alpha);
		}
	}
	for (iteration = 0; iteration < 3U; iteration++) {
		size_t i;
		for (i = 0; i < src_bytes; i++)
			src[i] = (uint8_t)(i * 37U + (i >> 11) +
					    iteration * 53U);
		memcpy(before, src, src_bytes);
		assert(copy_pair_visible_static_mask_xrgb8888(src, src_pitch,
			primary, dst_pitch, overlay, dst_pitch, alloc_width,
			width, height, PHASE_X));
		assert(memcmp(src, before, src_bytes) == 0);
		for (y = 0; y < height; y++) {
			const uint8_t *s = src + (size_t)y * src_pitch;
			const uint8_t *pa = primary + (size_t)y * dst_pitch;
			const uint8_t *ob = overlay + (size_t)y * dst_pitch;
			assert(memcmp(s, pa, src_pitch) == 0);
			for (x = 0; x < width; x++) {
				const uint8_t *pixel = s + (size_t)x * 4U;
				const uint8_t *over = ob +
					(size_t)(PHASE_X + x) * 4U;
				const uint8_t alpha = ((x / 64U) & 1U) ? 0U : 255U;
				assert(over[3] == alpha);
				if (alpha)
					assert(memcmp(over, pixel, 3U) == 0);
				else
					assert(over[0] == 0 && over[1] == 0 &&
					       over[2] == 0);
				for (uint32_t c = 0; c < 3U; c++)
					assert((alpha ? over[c] : pixel[c]) == pixel[c]);
			}
			for (x = width; x < alloc_width; x++)
				assert(pa[(size_t)x * 4U] == 0);
			for (x = 0; x < PHASE_X; x++)
				assert(ob[(size_t)x * 4U + 3U] == 0);
			for (x = PHASE_X + width; x < alloc_width; x++)
				assert(ob[(size_t)x * 4U + 3U] == 0);
		}
	}
	assert(!initialize_pair_contents(primary, dst_pitch - 1U, overlay,
					 dst_pitch, alloc_width, width,
					 height, PHASE_X));
	free(overlay);
	free(primary);
	free(before);
	free(src);
	puts("R9 row-memcpy phase-64 mask 1440x3120 x3: PASS; exact dynamic composition, unchanged alpha/padding, source untouched, crop edge checked");
}

static void check_fb_modifier_contract(void)
{
	/* UAPI: modifier[] is ignored unless DRM_MODE_FB_MODIFIERS is set.
	 * Phoc's DRM dumb allocator creates an implicit-linear framebuffer, so
	 * an unset flag must not be rejected based on an ignored field value. */
	assert(fb2_layout_is_linear(0, DRM_FORMAT_MOD_LINEAR));
	assert(fb2_layout_is_linear(0, DRM_FORMAT_MOD_QCOM_COMPRESSED));
	assert(fb2_layout_is_linear(0, UINT64_MAX));
	assert(fb2_layout_is_linear(DRM_MODE_FB_MODIFIERS,
				    DRM_FORMAT_MOD_LINEAR));
	assert(!fb2_layout_is_linear(DRM_MODE_FB_MODIFIERS,
				     DRM_FORMAT_MOD_QCOM_COMPRESSED));
	assert(!fb2_layout_is_linear(DRM_MODE_FB_MODIFIERS, UINT64_MAX));
	puts("FB2 modifier contract: PASS; implicit layout ignores modifier[], explicit Linear passes, explicit UBWC/invalid reject");
}

static void check_source_dmabuf_sync_contract(void)
{
	assert(source_read_sync_flags(true) ==
	       (DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ));
	assert(source_read_sync_flags(false) ==
	       (DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ));
	puts("source DMA-BUF CPU access: PASS; read access is bracketed by START/END sync");
}

static void reset_track(struct req_track *track)
{
	free(track->items);
	memset(track, 0, sizeof(*track));
}

static void check_primary_classifier(void)
{
	struct plane_info p = { 0 };
	struct req_track t = { 0 };
	p.id = 43;
	p.fb.id = 1;
	p.crtc.id = 2;
	p.src_x.id = 3;
	p.src_y.id = 4;
	p.src_w.id = 5;
	p.src_h.id = 6;
	p.dst_x.id = 7;
	p.dst_y.id = 8;
	p.dst_w.id = 9;
	p.dst_h.id = 10;

	assert(classify_primary_update(&t, &p) == PRIMARY_UPDATE_PASS_THROUGH);
	assert(request_set(&t, p.id, p.fb.id, 101));
	assert(classify_primary_update(&t, &p) == PRIMARY_UPDATE_FRAME);
	reset_track(&t);
	assert(request_set(&t, p.id, p.fb.id, 0));
	assert(classify_primary_update(&t, &p) == PRIMARY_UPDATE_DISABLE);
	reset_track(&t);
	assert(request_set(&t, p.id, p.crtc.id, 0));
	assert(classify_primary_update(&t, &p) == PRIMARY_UPDATE_DISABLE);
	reset_track(&t);
	assert(request_set(&t, p.id, p.crtc.id, 103));
	assert(classify_primary_update(&t, &p) == PRIMARY_UPDATE_REJECT);
	reset_track(&t);
	assert(request_set(&t, p.id, p.src_x.id, 256U << 16));
	assert(classify_primary_update(&t, &p) == PRIMARY_UPDATE_REJECT);
	reset_track(&t);
	t.overflow = true;
	assert(classify_primary_update(&t, &p) == PRIMARY_UPDATE_REJECT);
	reset_track(&t);
	puts("primary commit classification: PASS; unrelated commits pass, frames/disables are distinct, partial geometry fails closed");
}

static void check_libdrm_tracking(void)
{
	void *handle = dlopen("libdrm.so.2", RTLD_NOW | RTLD_LOCAL);
	drmModeAtomicReqPtr (*alloc_fn)(void);
	int (*add_fn)(drmModeAtomicReqPtr, uint32_t, uint32_t, uint64_t);
	int (*cursor_fn)(const drmModeAtomicReqPtr);
	int (*commit_fn)(int, drmModeAtomicReqPtr, uint32_t, void *);
	void (*free_fn)(drmModeAtomicReqPtr);
	drmModeAtomicReqPtr req;
	struct req_track *track;
	uint64_t value = 0;
	assert(handle != NULL);
	alloc_fn = dlsym(handle, "drmModeAtomicAlloc");
	add_fn = dlsym(handle, "drmModeAtomicAddProperty");
	cursor_fn = dlsym(handle, "drmModeAtomicGetCursor");
	commit_fn = dlsym(handle, "drmModeAtomicCommit");
	free_fn = dlsym(handle, "drmModeAtomicFree");
	assert(alloc_fn && add_fn && cursor_fn && commit_fn && free_fn);
	real_atomic_add = add_fn;
	real_atomic_commit = commit_fn;
	real_atomic_free = free_fn;
	g_enabled = true;
	req = alloc_fn();
	assert(req != NULL);
	assert(drmModeAtomicAddProperty(req, 43, 7, 11) >= 0);
	assert(drmModeAtomicAddProperty(req, 43, 7, 22) >= 0);
	assert(cursor_fn(req) == 2);
	track = find_request(req);
	assert(track != NULL && !track->overflow && track->count == 1);
	assert(request_value(track, 43, 7, 0, &value) && value == 22);
	drmModeAtomicFree(req);
	assert(find_request(req) == NULL);
	/* Reproduce libdrm 2.134's internal sorted-copy cleanup while the bridge
	 * commit lock is held. Without the internal-call bypass, libdrm's
	 * drmModeAtomicCommit calls the interposed drmModeAtomicFree on its
	 * temporary duplicate, which recursively waits forever on g_lock. An
	 * invalid fd is intentional: it reaches the real ioctl failure path while
	 * still exercising libdrm's unconditional duplicate cleanup. */
	req = alloc_fn();
	assert(req != NULL);
	assert(drmModeAtomicAddProperty(req, 43, 7, 33) >= 0);
	pthread_mutex_lock(&g_lock);
	assert(real_atomic_commit_internal(-1, req, 0, NULL) < 0);
	pthread_mutex_unlock(&g_lock);
	assert(find_request(req) != NULL);
	drmModeAtomicFree(req);
	assert(find_request(req) == NULL);
	/* Keep the explicit handle alive until process exit: the same libdrm is
	 * also a DT_NEEDED dependency and the test's wrapper points into it. */
	puts("libdrm interposer tracking: PASS; duplicate property resolves to the last requested value; nested sorted-copy free while bridge g_lock is held completes without recursion");
}

static unsigned int pageflip2_calls;
static unsigned int legacy_pageflip_calls;

static void pageflip2_test(int fd, unsigned int sequence, unsigned int sec,
			   unsigned int usec, unsigned int crtc_id,
			   void *user_data)
{
	(void)fd;
	(void)sequence;
	(void)sec;
	(void)usec;
	(void)crtc_id;
	(void)user_data;
	pageflip2_calls++;
}

static void pageflip_legacy_test(int fd, unsigned int sequence,
				 unsigned int sec, unsigned int usec,
				 void *user_data)
{
	(void)fd;
	(void)sequence;
	(void)sec;
	(void)usec;
	(void)user_data;
	legacy_pageflip_calls++;
}

static void check_pageflip_retirement(void)
{
	int expected = 1, wrong = 2;
	drmEventContext ctx = { 0 };
	ctx.version = 3;
	ctx.page_flip_handler2 = pageflip2_test;
	g_kms_fd = 9;
	g_current_pair = 0;
	g_pending_pair = 1;
	g_pending_user_data = &expected;
	g_event_context = &ctx;
	bridge_flip_handler2(9, 10, 11, 12, 103, &wrong);
	assert(g_current_pair == 0 && g_pending_pair == 1);
	bridge_flip_handler2(9, 10, 11, 12, 103, &expected);
	assert(g_current_pair == 1 && g_pending_pair == -1);
	assert(pageflip2_calls == 2);
	ctx.page_flip_handler2 = NULL;
	ctx.page_flip_handler = pageflip_legacy_test;
	g_pending_pair = -2;
	g_pending_user_data = &expected;
	bridge_flip_handler2(9, 11, 11, 13, 103, &expected);
	assert(g_current_pair == -1 && g_pending_pair == -1);
	assert(legacy_pageflip_calls == 1);
	g_event_context = NULL;
	g_kms_fd = -1;
	puts("pageflip lifetime: PASS; only matching events retire surfaces and v3 fallback callback is preserved");
}

int main(void)
{
	check_copy();
	check_parallel_copy();
	check_full_frame_dynamic_sparse_overlay();
	check_padded_primary_copy();
	check_full_resolution_padded_primary_copy();
	check_fused_pair_small();
	check_fused_pair_full_resolution();
	check_static_mask_full_resolution();
	check_fb_modifier_contract();
	check_source_dmabuf_sync_contract();
	check_primary_classifier();
	check_libdrm_tracking();
	check_pageflip_retirement();
	return 0;
}

