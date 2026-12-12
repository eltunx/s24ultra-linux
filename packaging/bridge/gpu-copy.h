#ifndef E3Q_GPU_COPY_H
#define E3Q_GPU_COPY_H

#include <gbm.h>
#include <stdbool.h>
#include <stdint.h>

struct e3q_gpu_copy;
struct e3q_gpu_surface;

struct e3q_gpu_copy *e3q_gpu_copy_create(int render_fd, struct gbm_device *gbm,
		char *why, uint32_t why_len);
void e3q_gpu_copy_destroy(struct e3q_gpu_copy *gpu);
const char *e3q_gpu_copy_renderer(struct e3q_gpu_copy *gpu);
const char *e3q_gpu_copy_version(struct e3q_gpu_copy *gpu);
struct e3q_gpu_surface *e3q_gpu_surface_create(struct e3q_gpu_copy *gpu,
		struct gbm_bo *bo, uint32_t format, char *why, uint32_t why_len);
void e3q_gpu_surface_destroy(struct e3q_gpu_copy *gpu,
		struct e3q_gpu_surface *surface);
bool e3q_gpu_copy_pair(struct e3q_gpu_copy *gpu, int source_prime_fd,
		uint32_t source_fb, uint32_t source_handle,
		uint32_t source_width, uint32_t source_height, uint32_t source_pitch,
		uint32_t source_offset, uint64_t source_modifier,
		uint32_t phase_x, struct e3q_gpu_surface *primary,
		struct e3q_gpu_surface *overlay, uint64_t *elapsed_ns,
		char *why, uint32_t why_len);

#endif
