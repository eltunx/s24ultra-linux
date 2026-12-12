#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include <linux/dma-buf.h>
#include <drm.h>
#include <drm_fourcc.h>
#include <drm_mode.h>
#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include "gpu-copy.h"

#define OUT_W 1440U
#define OUT_H 3120U
#define BO_W 2048U
#define PHASE_X 64U
#define BRIDGE_MODIFIER DRM_FORMAT_MOD_LINEAR
#define MAX_REQS 96U
#define COPY_WORKERS 4U
#define COPY_BACKGROUND_WORKERS (COPY_WORKERS - 1U)

struct tracked_property {
	uint32_t object_id;
	uint32_t property_id;
	uint64_t value;
};

struct req_track {
	drmModeAtomicReqPtr req;
	struct tracked_property *items;
	size_t count;
	size_t capacity;
	bool overflow;
	struct req_track *next;
};

struct prop_info {
	uint32_t id;
	uint64_t current;
	drmModePropertyPtr desc;
};

struct plane_info {
	uint32_t id;
	uint32_t possible_crtcs;
	struct prop_info type;
	struct prop_info fb;
	struct prop_info crtc;
	struct prop_info src_x;
	struct prop_info src_y;
	struct prop_info src_w;
	struct prop_info src_h;
	struct prop_info dst_x;
	struct prop_info dst_y;
	struct prop_info dst_w;
	struct prop_info dst_h;
	struct prop_info alpha;
	struct prop_info blend;
	struct prop_info zpos;
	uint64_t coverage_value;
};

struct surface {
	struct gbm_bo *bo;
	struct e3q_gpu_surface *gpu;
	uint32_t gem_handle;
	uint32_t fb_id;
	uint32_t pitch;
	uint32_t offset;
	uint64_t modifier;
};

struct surface_pair {
	struct surface a;
	struct surface b;
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static struct req_track *g_requests;
static size_t g_request_count;
static int g_log_fd = -1;
static bool g_enabled;
static bool g_init_attempted;
static bool g_ready;
static int g_kms_fd = -1;
static int g_gpu_fd = -1;
static struct gbm_device *g_gbm;
static struct e3q_gpu_copy *g_gpu_copy;
#ifndef E3Q_HOST_TEST
static bool g_gpu_copy_disabled;
static bool g_gpu_copy_success_logged;
#endif
static uint32_t g_crtc_id;
static uint32_t g_crtc_index;
static struct plane_info g_primary;
static struct plane_info g_overlay;
static struct surface_pair g_pairs[2];
static int g_current_pair = -1;
static int g_pending_pair = -1;
static void *g_pending_user_data;
static uint64_t g_frame_seq;
static bool g_logged_source_write_failure;
static uint64_t g_sample_start_ns;
static uint64_t g_sample_frames;
static uint64_t g_sample_pageflips;
static uint64_t g_sample_fb_id_changes;
static uint64_t g_sample_transform_ns;
static uint64_t g_sample_submit_ns;
static uint64_t g_sample_pageflip_ns;
static uint64_t g_pending_submit_ns;
static uint64_t g_last_source_fb;
static bool g_have_source_fb;
static __thread const drmEventContext *g_event_context;
static __thread int g_event_fd = -1;
static __thread bool g_internal;

struct copy_job {
	const uint8_t *src;
	uint32_t src_pitch;
	uint8_t *dst_a;
	uint32_t pitch_a;
	uint8_t *dst_b;
	uint32_t pitch_b;
	uint32_t width;
	uint32_t height;
	uint32_t dest_x;
	bool preserve_overlay_alpha;
};

struct copy_pool {
	pthread_mutex_t lock;
	pthread_cond_t wake;
	pthread_cond_t done;
	pthread_t threads[COPY_BACKGROUND_WORKERS];
	unsigned int started;
	unsigned int completed;
	uint64_t generation;
	bool stopping;
	bool available;
	struct copy_job job;
};

static struct copy_pool g_copy_pool = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.wake = PTHREAD_COND_INITIALIZER,
	.done = PTHREAD_COND_INITIALIZER,
};
static pthread_once_t g_copy_pool_once = PTHREAD_ONCE_INIT;

static int (*real_atomic_add)(drmModeAtomicReqPtr, uint32_t, uint32_t, uint64_t);
static int (*real_atomic_commit)(int, const drmModeAtomicReqPtr, uint32_t, void *);
static void (*real_atomic_free)(drmModeAtomicReqPtr);
static int (*real_handle_event)(int, drmEventContextPtr);

static void bridge_log(const char *fmt, ...)
{
	char line[1024];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if ((size_t)n >= sizeof(line))
		n = (int)sizeof(line) - 1;
	if (n == 0 || line[n - 1] != '\n') {
		if ((size_t)n + 1 < sizeof(line))
			line[n++] = '\n';
	}
	pthread_mutex_lock(&g_log_lock);
	{
		int fds[2] = { g_log_fd, STDERR_FILENO };
		size_t target;
		for (target = 0; target < 2; target++) {
			size_t done = 0;
			if (fds[target] < 0)
				continue;
			while (done < (size_t)n) {
				ssize_t written = write(fds[target], line + done,
						       (size_t)n - done);
				if (written < 0 && errno == EINTR)
					continue;
				if (written <= 0)
					break;
				done += (size_t)written;
			}
		}
	}
	pthread_mutex_unlock(&g_log_lock);
}

static bool env_is_one(const char *name)
{
	const char *value = getenv(name);
	return value && strcmp(value, "1") == 0;
}

__attribute__((constructor)) static void bridge_constructor(void)
{
	real_atomic_add = dlsym(RTLD_NEXT, "drmModeAtomicAddProperty");
	real_atomic_commit = dlsym(RTLD_NEXT, "drmModeAtomicCommit");
	real_atomic_free = dlsym(RTLD_NEXT, "drmModeAtomicFree");
	real_handle_event = dlsym(RTLD_NEXT, "drmHandleEvent");
	g_enabled = env_is_one("E3Q_LINEAR_ALPHA_BRIDGE_ENABLE");
	if (!g_enabled)
		return;
	g_log_fd = open("/dev/e3q-ubwc-phoc-bridge.log",
			O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_START enabled=yes preload=%s renderer=%s",
		   getenv("LD_PRELOAD") ? getenv("LD_PRELOAD") : "<unset>",
		   getenv("WLR_RENDERER") ? getenv("WLR_RENDERER") : "<unset>");
	if (!real_atomic_add || !real_atomic_commit || !real_atomic_free ||
	    !real_handle_event)
		bridge_log("E3Q_UBWC_PHOC_BRIDGE_SYMBOL_GATE=FAIL add=%d commit=%d free=%d event=%d",
			   real_atomic_add != NULL, real_atomic_commit != NULL,
			   real_atomic_free != NULL, real_handle_event != NULL);
}

static struct req_track *find_request(drmModeAtomicReqPtr req)
{
	struct req_track *item;
	for (item = g_requests; item; item = item->next)
		if (item->req == req)
			return item;
	return NULL;
}

static struct req_track *get_request(drmModeAtomicReqPtr req, bool create)
{
	struct req_track *item = find_request(req);
	if (item || !create || g_request_count >= MAX_REQS)
		return item;
	item = calloc(1, sizeof(*item));
	if (!item)
		return NULL;
	item->req = req;
	item->next = g_requests;
	g_requests = item;
	g_request_count++;
	return item;
}

static bool request_set(struct req_track *track, uint32_t object_id,
			uint32_t property_id, uint64_t value)
{
	size_t i;
	struct tracked_property *next;
	for (i = 0; i < track->count; i++) {
		if (track->items[i].object_id == object_id &&
		    track->items[i].property_id == property_id) {
			track->items[i].value = value;
			return true;
		}
	}
	if (track->count == track->capacity) {
		size_t capacity = track->capacity ? track->capacity * 2U : 32U;
		next = realloc(track->items, capacity * sizeof(*next));
		if (!next) {
			track->overflow = true;
			return false;
		}
		track->items = next;
		track->capacity = capacity;
	}
	track->items[track->count++] = (struct tracked_property){
		.object_id = object_id,
		.property_id = property_id,
		.value = value,
	};
	return true;
}

static bool request_value(const struct req_track *track, uint32_t object_id,
			  uint32_t property_id, uint64_t fallback,
			  uint64_t *value)
{
	size_t i;
	if (!property_id)
		return false;
	for (i = 0; track && i < track->count; i++) {
		if (track->items[i].object_id == object_id &&
		    track->items[i].property_id == property_id) {
			*value = track->items[i].value;
			return true;
		}
	}
	*value = fallback;
	return true;
}

static bool request_has_property(const struct req_track *track,
				 uint32_t object_id, uint32_t property_id)
{
	size_t i;
	for (i = 0; track && i < track->count; i++)
		if (track->items[i].object_id == object_id &&
		    track->items[i].property_id == property_id)
			return true;
	return false;
}

static bool request_value_for(const struct req_track *track,
			      const struct plane_info *p,
			      const struct prop_info *prop, uint64_t *out);

enum primary_update {
	PRIMARY_UPDATE_PASS_THROUGH,
	PRIMARY_UPDATE_FRAME,
	PRIMARY_UPDATE_DISABLE,
	PRIMARY_UPDATE_REJECT,
};

static enum primary_update classify_primary_update(
		const struct req_track *track, const struct plane_info *primary)
{
	uint64_t value;
	if (!track || track->overflow)
		return PRIMARY_UPDATE_REJECT;
	if (request_has_property(track, primary->id, primary->fb.id)) {
		if (!request_value_for(track, primary, &primary->fb, &value))
			return PRIMARY_UPDATE_REJECT;
		if (value)
			return PRIMARY_UPDATE_FRAME;
		if (request_has_property(track, primary->id, primary->crtc.id) &&
		    request_value_for(track, primary, &primary->crtc, &value) && value)
			return PRIMARY_UPDATE_REJECT;
		return PRIMARY_UPDATE_DISABLE;
	}
	if (request_has_property(track, primary->id, primary->crtc.id)) {
		if (!request_value_for(track, primary, &primary->crtc, &value))
			return PRIMARY_UPDATE_REJECT;
		return value ? PRIMARY_UPDATE_REJECT : PRIMARY_UPDATE_DISABLE;
	}
	if (request_has_property(track, primary->id, primary->src_x.id) ||
	    request_has_property(track, primary->id, primary->src_y.id) ||
	    request_has_property(track, primary->id, primary->src_w.id) ||
	    request_has_property(track, primary->id, primary->src_h.id) ||
	    request_has_property(track, primary->id, primary->dst_x.id) ||
	    request_has_property(track, primary->id, primary->dst_y.id) ||
	    request_has_property(track, primary->id, primary->dst_w.id) ||
	    request_has_property(track, primary->id, primary->dst_h.id))
		return PRIMARY_UPDATE_REJECT;
	return PRIMARY_UPDATE_PASS_THROUGH;
}

int drmModeAtomicAddProperty(drmModeAtomicReqPtr req, uint32_t object_id,
			     uint32_t property_id, uint64_t value)
{
	int ret;
	struct req_track *track;
	if (!real_atomic_add)
		real_atomic_add = dlsym(RTLD_NEXT, "drmModeAtomicAddProperty");
	if (!real_atomic_add) {
		errno = ENOSYS;
		return -1;
	}
	ret = real_atomic_add(req, object_id, property_id, value);
	if (ret < 0 || g_internal)
		return ret;
	pthread_mutex_lock(&g_lock);
	track = get_request(req, true);
	if (!track || !request_set(track, object_id, property_id, value)) {
		if (track)
			track->overflow = true;
	}
	pthread_mutex_unlock(&g_lock);
	return ret;
}

void drmModeAtomicFree(drmModeAtomicReqPtr req)
{
	struct req_track **link, *item;
	if (!real_atomic_free)
		real_atomic_free = dlsym(RTLD_NEXT, "drmModeAtomicFree");
	if (!real_atomic_free)
		return;
	real_atomic_free(req);
	/* libdrm's drmModeAtomicCommit frees its private sorted duplicate by
	 * calling the public drmModeAtomicFree symbol. With LD_PRELOAD that call
	 * comes back through this wrapper while bridge drmModeAtomicCommit holds
	 * g_lock. Internal libdrm frees are not Phoc request-lifetime events and
	 * must not acquire or mutate the bridge's tracking lock/list. */
	if (g_internal)
		return;
	pthread_mutex_lock(&g_lock);
	for (link = &g_requests; (item = *link) != NULL; link = &item->next) {
		if (item->req == req) {
			*link = item->next;
			free(item->items);
			free(item);
			g_request_count--;
			break;
		}
	}
	pthread_mutex_unlock(&g_lock);
}

static bool get_named_prop(int fd, uint32_t object_id, uint32_t object_type,
			   const char *name, struct prop_info *out)
{
	drmModeObjectPropertiesPtr props;
	uint32_t i;
	bool found = false;
	memset(out, 0, sizeof(*out));
	props = drmModeObjectGetProperties(fd, object_id, object_type);
	if (!props)
		return false;
	for (i = 0; i < props->count_props; i++) {
		drmModePropertyPtr desc = drmModeGetProperty(fd, props->props[i]);
		if (!desc)
			continue;
		if (strcmp(desc->name, name) == 0) {
			out->id = desc->prop_id;
			out->current = props->prop_values[i];
			out->desc = desc;
			found = true;
			break;
		}
		drmModeFreeProperty(desc);
	}
	drmModeFreeObjectProperties(props);
	return found;
}

static void free_plane_info(struct plane_info *p)
{
	drmModePropertyPtr *items[] = {
		&p->type.desc, &p->fb.desc, &p->crtc.desc, &p->src_x.desc,
		&p->src_y.desc, &p->src_w.desc, &p->src_h.desc, &p->dst_x.desc,
		&p->dst_y.desc, &p->dst_w.desc, &p->dst_h.desc, &p->alpha.desc,
		&p->blend.desc, &p->zpos.desc,
	};
	size_t i;
	for (i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
		if (*items[i]) {
			drmModeFreeProperty(*items[i]);
			*items[i] = NULL;
		}
	}
}

static bool plane_info_read(int fd, uint32_t id, struct plane_info *p)
{
	drmModePlanePtr plane = drmModeGetPlane(fd, id);
	bool ok = false;
	memset(p, 0, sizeof(*p));
	if (!plane)
		return false;
	p->id = id;
	p->possible_crtcs = plane->possible_crtcs;
	if (!get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "type", &p->type) ||
	    !get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "FB_ID", &p->fb) ||
	    !get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "CRTC_ID", &p->crtc) ||
	    !get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "SRC_X", &p->src_x) ||
	    !get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "SRC_Y", &p->src_y) ||
	    !get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "SRC_W", &p->src_w) ||
	    !get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "SRC_H", &p->src_h) ||
	    !get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "CRTC_X", &p->dst_x) ||
	    !get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "CRTC_Y", &p->dst_y) ||
	    !get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "CRTC_W", &p->dst_w) ||
	    !get_named_prop(fd, id, DRM_MODE_OBJECT_PLANE, "CRTC_H", &p->dst_h))
		goto out;
	ok = true;
out:
	if (!ok)
		free_plane_info(p);
	drmModeFreePlane(plane);
	return ok;
}

static bool prop_range(drmModePropertyPtr desc, uint64_t *min, uint64_t *max)
{
	if (!desc || !(desc->flags & DRM_MODE_PROP_RANGE) || desc->count_values < 2)
		return false;
	*min = desc->values[0];
	*max = desc->values[1];
	return true;
}

static bool enum_value(drmModePropertyPtr desc, const char *name, uint64_t *value)
{
	int i;
	if (!desc || !(desc->flags & DRM_MODE_PROP_ENUM))
		return false;
	for (i = 0; i < desc->count_enums; i++) {
		if (strcmp(desc->enums[i].name, name) == 0) {
			*value = desc->enums[i].value;
			return true;
		}
	}
	return false;
}

static bool plane_supports_modifier(int fd, uint32_t plane_id,
				    uint32_t format, uint64_t modifier)
{
	struct prop_info in_formats = { 0 };
	drmModePropertyBlobPtr blob = NULL;
	const struct drm_format_modifier_blob *header;
	const uint32_t *formats;
	const struct drm_format_modifier *mods;
	uint32_t i;
	bool found = false;
	if (!get_named_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE,
			    "IN_FORMATS", &in_formats) || !in_formats.current)
		goto out;
	blob = drmModeGetPropertyBlob(fd, (uint32_t)in_formats.current);
	if (!blob || blob->length < sizeof(*header))
		goto out;
	header = blob->data;
	if (header->version != 1 || header->formats_offset > blob->length ||
	    header->modifiers_offset > blob->length ||
	    header->count_formats >
		(blob->length - header->formats_offset) / sizeof(uint32_t) ||
	    header->count_modifiers >
		(blob->length - header->modifiers_offset) /
		sizeof(struct drm_format_modifier))
		goto out;
	formats = (const uint32_t *)((const uint8_t *)blob->data +
				     header->formats_offset);
	mods = (const struct drm_format_modifier *)((const uint8_t *)blob->data +
						   header->modifiers_offset);
	for (i = 0; i < header->count_modifiers; i++) {
		uint32_t bit;
		if (mods[i].modifier != modifier)
			continue;
		for (bit = 0; bit < 64; bit++) {
			uint32_t index;
			if (!(mods[i].formats & (UINT64_C(1) << bit)))
				continue;
			index = mods[i].offset + bit;
			if (index < header->count_formats && formats[index] == format) {
				found = true;
				goto out;
			}
		}
	}
out:
	if (blob)
		drmModeFreePropertyBlob(blob);
	if (in_formats.desc)
		drmModeFreeProperty(in_formats.desc);
	return found;
}

static bool request_value_for(const struct req_track *track,
			      const struct plane_info *p,
			      const struct prop_info *prop, uint64_t *out)
{
	return request_value(track, p->id, prop->id, prop->current, out);
}

static bool find_crtc_index(drmModeResPtr res, uint32_t crtc_id,
			    uint32_t *index)
{
	int i;
	for (i = 0; i < res->count_crtcs; i++) {
		if (res->crtcs[i] == crtc_id) {
			*index = (uint32_t)i;
			return true;
		}
	}
	return false;
}

static bool choose_route(int fd, const struct req_track *track,
			struct plane_info *primary, uint32_t *crtc_id,
			uint32_t *crtc_index, uint32_t *source_fb)
{
	drmModeResPtr res = drmModeGetResources(fd);
	drmModePlaneResPtr planes = drmModeGetPlaneResources(fd);
	uint32_t i;
	unsigned int matches = 0;
	bool ok = false;
	if (!res || !planes)
		goto out;
	for (i = 0; i < planes->count_planes; i++) {
		struct plane_info p;
		uint64_t type, fb, crtc;
		if (!plane_info_read(fd, planes->planes[i], &p))
			continue;
		if (!request_value_for(track, &p, &p.type, &type) ||
		    !request_value_for(track, &p, &p.fb, &fb) ||
		    !request_value_for(track, &p, &p.crtc, &crtc)) {
			free_plane_info(&p);
			continue;
		}
		if (type == DRM_PLANE_TYPE_PRIMARY && fb != 0 && crtc != 0 &&
		    find_crtc_index(res, (uint32_t)crtc, crtc_index)) {
			matches++;
			if (matches == 1) {
				*primary = p;
				*crtc_id = (uint32_t)crtc;
				*source_fb = (uint32_t)fb;
				memset(&p, 0, sizeof(p));
			}
		}
		free_plane_info(&p);
	}
	if (matches == 1)
		ok = true;
out:
	if (planes)
		drmModeFreePlaneResources(planes);
	if (res)
		drmModeFreeResources(res);
	if (!ok)
		bridge_log("E3Q_LINEAR_ALPHA_BRIDGE_ROUTE_GATE=FAIL primary_matches=%u", matches);
	return ok;
}

static bool request_has_primary_scanout(int fd, const struct req_track *track)
{
	drmModePlaneResPtr planes = drmModeGetPlaneResources(fd);
	uint32_t i;
	bool found = false;
	if (!planes)
		return false;
	for (i = 0; i < planes->count_planes; i++) {
		struct plane_info p;
		uint64_t type, fb;
		if (!plane_info_read(fd, planes->planes[i], &p))
			continue;
		if (request_value_for(track, &p, &p.type, &type) &&
		    type == DRM_PLANE_TYPE_PRIMARY &&
		    request_value_for(track, &p, &p.fb, &fb) && fb != 0 &&
		    request_has_property(track, p.id, p.fb.id))
			found = true;
		free_plane_info(&p);
		if (found)
			break;
	}
	drmModeFreePlaneResources(planes);
	return found;
}

static bool source_geometry_ok(const struct req_track *track,
			       const struct plane_info *p)
{
	uint64_t sx, sy, sw, sh, dx, dy, dw, dh;
	return request_value_for(track, p, &p->src_x, &sx) &&
	       request_value_for(track, p, &p->src_y, &sy) &&
	       request_value_for(track, p, &p->src_w, &sw) &&
	       request_value_for(track, p, &p->src_h, &sh) &&
	       request_value_for(track, p, &p->dst_x, &dx) &&
	       request_value_for(track, p, &p->dst_y, &dy) &&
	       request_value_for(track, p, &p->dst_w, &dw) &&
	       request_value_for(track, p, &p->dst_h, &dh) &&
	       sx == 0 && sy == 0 && sw == ((uint64_t)OUT_W << 16) &&
	       sh == ((uint64_t)OUT_H << 16) && (int64_t)dx == 0 &&
	       (int64_t)dy == 0 && dw == OUT_W && dh == OUT_H;
}

static bool choose_overlay(int fd, const struct req_track *track,
			   uint32_t crtc_index, const struct plane_info *primary,
			   struct plane_info *overlay)
{
	drmModePlaneResPtr planes = drmModeGetPlaneResources(fd);
	uint64_t primary_z, amin, amax, zmin, zmax, coverage;
	uint32_t i;
	bool found = false;
	if (!planes || !request_value_for(track, primary, &primary->zpos,
						  &primary_z))
		goto out;
	for (i = 0; i < planes->count_planes; i++) {
		struct plane_info p;
	uint64_t type, fb, crtc;
		if (planes->planes[i] == primary->id ||
		    !plane_info_read(fd, planes->planes[i], &p))
			continue;
		if (!(p.possible_crtcs & (1U << crtc_index)) ||
		    !request_value_for(track, &p, &p.type, &type) ||
		    !request_value_for(track, &p, &p.fb, &fb) ||
		    !request_value_for(track, &p, &p.crtc, &crtc) ||
		    type != DRM_PLANE_TYPE_OVERLAY || fb != 0 || crtc != 0 ||
		    !get_named_prop(fd, p.id, DRM_MODE_OBJECT_PLANE, "alpha", &p.alpha) ||
		    !get_named_prop(fd, p.id, DRM_MODE_OBJECT_PLANE,
				    "pixel blend mode", &p.blend) ||
		    !get_named_prop(fd, p.id, DRM_MODE_OBJECT_PLANE, "zpos", &p.zpos) ||
		    !prop_range(p.alpha.desc, &amin, &amax) || amin != 0 || amax < 65535 ||
		    !enum_value(p.blend.desc, "Coverage", &coverage) ||
		    !prop_range(p.zpos.desc, &zmin, &zmax) ||
		    zmin > primary_z + 1 || zmax <= primary_z ||
		    !plane_supports_modifier(fd, p.id, DRM_FORMAT_ARGB8888,
					     BRIDGE_MODIFIER)) {
			free_plane_info(&p);
			continue;
		}
		p.coverage_value = coverage;
		*overlay = p;
		found = true;
		break;
	}
out:
	if (planes)
		drmModeFreePlaneResources(planes);
	return found;
}

static uint64_t monotonic_ns(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * UINT64_C(1000000000) +
	       (uint64_t)ts.tv_nsec;
}

/* Keep the original Phoc Linear XR24 framebuffer as the primary plane. The
 * auxiliary AR24 plane only needs RGB for opaque 64-pixel bands; alpha is
 * rewritten for every visible pixel so stale or staged-map contents cannot
 * reveal old image data. */
static void copy_overlay_rows(const struct copy_job *job, uint32_t y0,
			      uint32_t y1);
static void copy_pair_rows(const struct copy_job *job, uint32_t y0,
			   uint32_t y1);
static void copy_pool_initialize(void);

/* Both allocations are private and unused when this runs. The mask and every
 * otherwise-unused byte are initialized once, before either BO can be scanned
 * out. Later frame updates only touch changing RGB and primary pixels. */
static bool initialize_pair_contents(uint8_t *primary, uint32_t pitch_a,
				     uint8_t *overlay, uint32_t pitch_b,
				     uint32_t alloc_width,
				     uint32_t width, uint32_t height,
				     uint32_t dest_x)
{
	uint32_t y, x;
	if (!primary || !overlay || !width || !height || !alloc_width ||
	    dest_x > alloc_width || width > alloc_width - dest_x ||
	    (uint64_t)pitch_a < (uint64_t)alloc_width * 4U ||
	    (uint64_t)pitch_b < (uint64_t)alloc_width * 4U ||
	    height > SIZE_MAX / pitch_a || height > SIZE_MAX / pitch_b)
		return false;
	memset(primary, 0, (size_t)pitch_a * height);
	memset(overlay, 0, (size_t)pitch_b * height);
	for (y = 0; y < height; y++) {
		uint8_t *row = overlay + (size_t)y * pitch_b;
		for (x = 0; x < width; x++)
			row[(size_t)(dest_x + x) * 4U + 3U] =
				((x / 64U) & 1U) ? 0U : 0xffU;
	}
	return true;
}

/* In one source walk, preserve the R5 padded primary byte-for-byte and make
 * the same phase-64 binary-mask overlay. Both outputs remain 2048x3120,
 * pitch 8192, Linear; scanout crops to 1440x3120. */
static bool copy_pair_visible_xrgb8888_mode(const uint8_t *src,
					    uint32_t src_pitch,
					    uint8_t *dst_a,
					    uint32_t pitch_a,
					    uint8_t *dst_b,
					    uint32_t pitch_b,
					    uint32_t dst_width,
					    uint32_t width,
					    uint32_t height,
					    uint32_t dest_x,
					    bool preserve_overlay_alpha)
{
	struct copy_job job;
	int once_rc;
	if (!src || !dst_a || !dst_b || !width || !height ||
	    dest_x > dst_width || width > dst_width - dest_x ||
	    (uint64_t)src_pitch < (uint64_t)width * 4U ||
	    (uint64_t)pitch_a < (uint64_t)dst_width * 4U ||
	    (uint64_t)pitch_b < (uint64_t)dst_width * 4U ||
	    height > SIZE_MAX / src_pitch || height > SIZE_MAX / pitch_a ||
	    height > SIZE_MAX / pitch_b)
		return false;
	job.src = src;
	job.src_pitch = src_pitch;
	job.dst_a = dst_a;
	job.pitch_a = pitch_a;
	job.dst_b = dst_b;
	job.pitch_b = pitch_b;
	job.width = width;
	job.height = height;
	job.dest_x = dest_x;
	job.preserve_overlay_alpha = preserve_overlay_alpha;
	once_rc = pthread_once(&g_copy_pool_once, copy_pool_initialize);
	if (once_rc != 0 || !g_copy_pool.available || height < COPY_WORKERS) {
		copy_pair_rows(&job, 0, height);
		return true;
	}
	pthread_mutex_lock(&g_copy_pool.lock);
	g_copy_pool.job = job;
	g_copy_pool.completed = 0;
	g_copy_pool.generation++;
	pthread_cond_broadcast(&g_copy_pool.wake);
	pthread_mutex_unlock(&g_copy_pool.lock);
	copy_pair_rows(&job, 0, height / COPY_WORKERS);
	pthread_mutex_lock(&g_copy_pool.lock);
	while (g_copy_pool.completed < g_copy_pool.started)
		pthread_cond_wait(&g_copy_pool.done, &g_copy_pool.lock);
	pthread_mutex_unlock(&g_copy_pool.lock);
	return true;
}


static bool __attribute__((unused)) copy_pair_visible_xrgb8888(const uint8_t *src,
				       uint32_t src_pitch,
				       uint8_t *dst_a,
				       uint32_t pitch_a,
				       uint8_t *dst_b,
				       uint32_t pitch_b,
				       uint32_t dst_width,
				       uint32_t width,
				       uint32_t height,
				       uint32_t dest_x)
{
	return copy_pair_visible_xrgb8888_mode(src, src_pitch, dst_a, pitch_a,
		dst_b, pitch_b, dst_width, width, height, dest_x, false);
}

static bool copy_pair_visible_static_mask_xrgb8888(const uint8_t *src,
						   uint32_t src_pitch,
						   uint8_t *dst_a,
						   uint32_t pitch_a,
						   uint8_t *dst_b,
						   uint32_t pitch_b,
						   uint32_t dst_width,
						   uint32_t width,
						   uint32_t height,
						   uint32_t dest_x)
{
	return copy_pair_visible_xrgb8888_mode(src, src_pitch, dst_a, pitch_a,
		dst_b, pitch_b, dst_width, width, height, dest_x, true);
}


static bool __attribute__((unused)) copy_overlay_visible_xrgb8888(const uint8_t *src,
					  uint32_t src_pitch,
					  uint8_t *dst_b,
					  uint32_t pitch_b,
					  uint32_t dst_width,
					  uint32_t width,
					  uint32_t height,
					  uint32_t dest_x)
{
	struct copy_job job;
	int once_rc;
	if (!src || !dst_b || !width || !height ||
	    dest_x > dst_width || width > dst_width - dest_x ||
	    (uint64_t)src_pitch < (uint64_t)width * 4U ||
	    (uint64_t)pitch_b < (uint64_t)dst_width * 4U ||
	    height > SIZE_MAX / src_pitch || height > SIZE_MAX / pitch_b)
		return false;
	job.src = src;
	job.src_pitch = src_pitch;
	job.dst_a = NULL;
	job.pitch_a = 0;
	job.dst_b = dst_b;
	job.pitch_b = pitch_b;
	job.width = width;
	job.height = height;
	job.dest_x = dest_x;
	once_rc = pthread_once(&g_copy_pool_once, copy_pool_initialize);
	if (once_rc != 0 || !g_copy_pool.available || height < COPY_WORKERS) {
		copy_overlay_rows(&job, 0, height);
		return true;
	}
	pthread_mutex_lock(&g_copy_pool.lock);
	g_copy_pool.job = job;
	g_copy_pool.completed = 0;
	g_copy_pool.generation++;
	pthread_cond_broadcast(&g_copy_pool.wake);
	pthread_mutex_unlock(&g_copy_pool.lock);
	copy_overlay_rows(&job, 0, height / COPY_WORKERS);
	pthread_mutex_lock(&g_copy_pool.lock);
	while (g_copy_pool.completed < g_copy_pool.started)
		pthread_cond_wait(&g_copy_pool.done, &g_copy_pool.lock);
	pthread_mutex_unlock(&g_copy_pool.lock);
	return true;
}

static void copy_overlay_rows(const struct copy_job *job, uint32_t y0,
			      uint32_t y1)
{
	uint32_t y, x;
	for (y = y0; y < y1; y++) {
		const uint8_t *s = job->src + (size_t)y * job->src_pitch;
		uint8_t *b = job->dst_b + (size_t)y * job->pitch_b +
			(size_t)job->dest_x * 4U;
		for (x = 0; x < job->width;) {
			uint32_t end = x + 64U;
			if (end > job->width)
				end = job->width;
			if (((x / 64U) & 1U) == 0) {
#if defined(__aarch64__)
				for (; x + 16U <= end; x += 16U) {
					uint8x16x4_t pixels =
						vld4q_u8(s + (size_t)x * 4U);
					uint8x16x4_t out;
					out.val[0] = pixels.val[0];
					out.val[1] = pixels.val[1];
					out.val[2] = pixels.val[2];
					out.val[3] = vdupq_n_u8(0xff);
					vst4q_u8(b + (size_t)x * 4U, out);
				}
#endif
				for (; x < end; x++) {
					const uint8_t *pixel =
						s + (size_t)x * 4U;
					uint8_t *out = b + (size_t)x * 4U;
					out[0] = pixel[0];
					out[1] = pixel[1];
					out[2] = pixel[2];
					out[3] = 0xff;
				}
			} else {
				for (; x < end; x++)
					b[(size_t)x * 4U + 3U] = 0;
			}
		}
	}
}

static void copy_pair_rows(const struct copy_job *job, uint32_t y0,
			   uint32_t y1)
{
	uint32_t y, x;
	for (y = y0; y < y1; y++) {
		const uint8_t *s = job->src + (size_t)y * job->src_pitch;
		uint8_t *a = job->dst_a + (size_t)y * job->pitch_a;
		uint8_t *b = job->dst_b + (size_t)y * job->pitch_b +
			(size_t)job->dest_x * 4U;
		/* The primary is a plain byte-preserving row copy. Using the target
		 * libc's tuned memcpy avoids NEON structure load/store instructions
		 * for the entire 1440-pixel row and leaves the padded tail untouched. */
		memcpy(a, s, (size_t)job->width * 4U);

		/* The overlay only contributes in alternating 64-pixel bands. Copy
		 * each opaque band contiguously, then replace XR24's undefined X byte
		 * with AR24 alpha. Transparent-band RGB is deliberately left alone,
			 * matching the R7 initialized-buffer contract. */
		for (x = 0; x < job->width;) {
			uint32_t count = 64U - (x & 63U);
			uint32_t end = count > job->width - x ?
				job->width : x + count;
			if (((x / 64U) & 1U) == 0U) {
				uint32_t i;
				memcpy(b + (size_t)x * 4U,
				       s + (size_t)x * 4U,
				       (size_t)(end - x) * 4U);
				for (i = x; i < end; i++)
					b[(size_t)i * 4U + 3U] = 0xffU;
			} else if (!job->preserve_overlay_alpha) {
				uint32_t i;
				for (i = x; i < end; i++)
					b[(size_t)i * 4U + 3U] = 0U;
			}
			x = end;
		}
		/* R6's legacy/reference path initializes padding per frame. R7
		 * zeroes the complete BO once and leaves this memory untouched. */
		if (!job->preserve_overlay_alpha &&
		    job->pitch_a > (size_t)job->width * 4U)
			memset(a + (size_t)job->width * 4U, 0,
			       job->pitch_a - (size_t)job->width * 4U);
	}
}

/* Copy the exact visible XR24 bytes from Phoc into a legal padded primary BO.
 * KMS scans the first 1440 columns; each BO row has the R3/R4 8192-byte pitch. */
static bool __attribute__((unused)) copy_padded_primary_xrgb8888(const uint8_t *src,
					 uint32_t src_pitch,
					 uint8_t *dst_a,
					 uint32_t pitch_a,
					 uint32_t alloc_width,
					 uint32_t width,
					 uint32_t height)
{
	uint32_t y;
	if (!src || !dst_a || !width || !height || alloc_width < width ||
	    (uint64_t)src_pitch < (uint64_t)width * 4U ||
	    (uint64_t)pitch_a < (uint64_t)alloc_width * 4U ||
	    height > SIZE_MAX / src_pitch || height > SIZE_MAX / pitch_a)
		return false;
	for (y = 0; y < height; y++) {
		const uint8_t *s = src + (size_t)y * src_pitch;
		uint8_t *a = dst_a + (size_t)y * pitch_a;
		memcpy(a, s, (size_t)width * 4U);
		memset(a + (size_t)width * 4U, 0,
		       pitch_a - (size_t)width * 4U);
	}
	return true;
}

static void *copy_worker_main(void *opaque)
{
	const unsigned int worker = (unsigned int)(uintptr_t)opaque;
	uint64_t seen_generation = 0;
	pthread_mutex_lock(&g_copy_pool.lock);
	while (!g_copy_pool.stopping) {
		struct copy_job job;
		uint32_t y0, y1;
		while (!g_copy_pool.stopping &&
		       g_copy_pool.generation == seen_generation)
			pthread_cond_wait(&g_copy_pool.wake, &g_copy_pool.lock);
		if (g_copy_pool.stopping)
			break;
		seen_generation = g_copy_pool.generation;
		job = g_copy_pool.job;
		pthread_mutex_unlock(&g_copy_pool.lock);
		y0 = (uint32_t)((uint64_t)job.height * worker / COPY_WORKERS);
		y1 = (uint32_t)((uint64_t)job.height * (worker + 1U) /
				COPY_WORKERS);
		if (job.dst_a)
			copy_pair_rows(&job, y0, y1);
		else
			copy_overlay_rows(&job, y0, y1);
		pthread_mutex_lock(&g_copy_pool.lock);
		g_copy_pool.completed++;
		if (g_copy_pool.completed == g_copy_pool.started)
			pthread_cond_signal(&g_copy_pool.done);
	}
	pthread_mutex_unlock(&g_copy_pool.lock);
	return NULL;
}

static void copy_pool_initialize(void)
{
	unsigned int i;
	int rc;
	for (i = 1; i < COPY_WORKERS; i++) {
		rc = pthread_create(&g_copy_pool.threads[i - 1U], NULL,
				    copy_worker_main, (void *)(uintptr_t)i);
		if (rc != 0)
			break;
		g_copy_pool.started++;
	}
	if (g_copy_pool.started == COPY_BACKGROUND_WORKERS) {
		g_copy_pool.available = true;
		bridge_log("E3Q_LINEAR_ALPHA_COPY_POOL=PASS workers=%u backend=neon-fused-output-pair",
			   COPY_WORKERS);
		return;
	}
	pthread_mutex_lock(&g_copy_pool.lock);
	g_copy_pool.stopping = true;
	pthread_cond_broadcast(&g_copy_pool.wake);
	pthread_mutex_unlock(&g_copy_pool.lock);
	for (i = 0; i < g_copy_pool.started; i++)
		pthread_join(g_copy_pool.threads[i], NULL);
	g_copy_pool.started = 0;
	bridge_log("E3Q_LINEAR_ALPHA_COPY_POOL=FALLBACK reason=thread-create rc=%d backend=serial",
		   rc);
}

static void copy_pool_shutdown(void) __attribute__((destructor));
static void copy_pool_shutdown(void)
{
	unsigned int i;
	if (!g_copy_pool.started)
		return;
	pthread_mutex_lock(&g_copy_pool.lock);
	g_copy_pool.stopping = true;
	pthread_cond_broadcast(&g_copy_pool.wake);
	pthread_mutex_unlock(&g_copy_pool.lock);
	for (i = 0; i < g_copy_pool.started; i++)
		pthread_join(g_copy_pool.threads[i], NULL);
	g_copy_pool.started = 0;
}

static void surface_destroy(int kms_fd, struct surface *surface)
{
#ifndef E3Q_HOST_TEST
	if (surface->gpu)
		e3q_gpu_surface_destroy(g_gpu_copy, surface->gpu);
#endif
	if (surface->fb_id)
		drmModeRmFB(kms_fd, surface->fb_id);
	if (surface->gem_handle)
		drmCloseBufferHandle(kms_fd, surface->gem_handle);
	if (surface->bo)
		gbm_bo_destroy(surface->bo);
	memset(surface, 0, sizeof(*surface));
}

static bool surface_create(int kms_fd, struct surface *surface,
			   uint32_t format)
{
	uint64_t modifier = BRIDGE_MODIFIER;
	uint32_t handles[4] = { 0 }, pitches[4] = { 0 }, offsets[4] = { 0 };
	uint64_t modifiers[4] = { 0 };
	int prime_fd = -1;
	memset(surface, 0, sizeof(*surface));
	surface->bo = gbm_bo_create_with_modifiers2(g_gbm, BO_W, OUT_H,
		format, &modifier, 1,
		GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
	if (!surface->bo)
		goto fail;
	if (gbm_bo_get_width(surface->bo) != BO_W ||
	    gbm_bo_get_height(surface->bo) != OUT_H ||
	    gbm_bo_get_format(surface->bo) != format ||
	    gbm_bo_get_modifier(surface->bo) != BRIDGE_MODIFIER ||
	    gbm_bo_get_plane_count(surface->bo) != 1)
		goto fail;
	surface->modifier = gbm_bo_get_modifier(surface->bo);
	surface->pitch = gbm_bo_get_stride_for_plane(surface->bo, 0);
	surface->offset = gbm_bo_get_offset(surface->bo, 0);
	if (surface->pitch != BO_W * 4U || surface->offset != 0)
		goto fail;
	prime_fd = gbm_bo_get_fd_for_plane(surface->bo, 0);
	if (prime_fd < 0 || drmPrimeFDToHandle(kms_fd, prime_fd,
						 &surface->gem_handle) != 0)
		goto fail;
	close(prime_fd);
	prime_fd = -1;
	handles[0] = surface->gem_handle;
	pitches[0] = surface->pitch;
	offsets[0] = surface->offset;
	modifiers[0] = surface->modifier;
	if (drmModeAddFB2WithModifiers(kms_fd, BO_W, OUT_H,
				       format, handles, pitches,
				       offsets, modifiers, &surface->fb_id,
				       DRM_MODE_FB_MODIFIERS) != 0)
		goto fail;
#ifndef E3Q_HOST_TEST
	if (g_gpu_copy && !g_gpu_copy_disabled) {
		char why[192] = "unclassified";
		surface->gpu = e3q_gpu_surface_create(g_gpu_copy, surface->bo,
			format, why, sizeof(why));
		if (!surface->gpu) {
			g_gpu_copy_disabled = true;
			bridge_log("E3Q_LINEAR_GPU_COPY_TARGET=FALLBACK format=%08x reason=%s",
				   format, why);
		}
	}
#endif
	return true;
fail:
	if (prime_fd >= 0)
		close(prime_fd);
	surface_destroy(kms_fd, surface);
	return false;
}

static bool fb2_layout_is_linear(uint32_t flags, uint64_t modifier)
{
	/* The FB2 UAPI says modifier[] is ignored without this flag. */
	return !(flags & DRM_MODE_FB_MODIFIERS) ||
	       modifier == DRM_FORMAT_MOD_LINEAR;
}

static uint64_t source_read_sync_flags(bool start)
{
	return (start ? DMA_BUF_SYNC_START : DMA_BUF_SYNC_END) |
	       DMA_BUF_SYNC_READ;
}

static bool source_map_read(int fd, uint32_t fb_id, drmModeFB2Ptr *fb_out,
			    uint8_t **map_out, size_t *map_len_out,
			    int *prime_fd_out, char *why, size_t why_len)
{
	drmModeFB2Ptr fb = drmModeGetFB2(fd, fb_id);
	struct dma_buf_sync sync = { 0 };
	uint64_t size64;
	int prime_fd = -1;
	void *mapped;
	if (!fb) {
		snprintf(why, why_len, "get-fb2 errno=%d", errno);
		return false;
	}
	if (fb->width != OUT_W || fb->height != OUT_H ||
	    fb->pixel_format != DRM_FORMAT_XRGB8888 || !fb->handles[0] ||
	    fb->offsets[0] != 0 ||
	    fb->pitches[0] != OUT_W * 4U ||
	    !fb2_layout_is_linear(fb->flags, fb->modifier)) {
		snprintf(why, why_len,
			 "fb-contract width=%u height=%u format=%08x handle=%u offset=%u pitch=%u flags=%08x modifier=%016" PRIx64,
			 fb->width, fb->height, fb->pixel_format, fb->handles[0],
			 fb->offsets[0], fb->pitches[0], fb->flags, fb->modifier);
		goto fail;
	}
	size64 = (uint64_t)fb->pitches[0] * fb->height;
	if (size64 > SIZE_MAX || size64 < (uint64_t)OUT_W * 4U * OUT_H) {
		snprintf(why, why_len, "fb-size bytes=%" PRIu64, size64);
		goto fail;
	}
	/* FB2 handles are GEM handles, not necessarily CREATE_DUMB handles.
	 * Export the exact source GEM object and use the DMA-BUF CPU access
	 * protocol; MODE_MAP_DUMB is only valid for dumb-buffer objects. */
	if (drmPrimeHandleToFD(fd, fb->handles[0], DRM_CLOEXEC, &prime_fd) != 0) {
		snprintf(why, why_len, "prime-export errno=%d handle=%u", errno,
			 fb->handles[0]);
		goto fail;
	}
	sync.flags = source_read_sync_flags(true);
	if (ioctl(prime_fd, DMA_BUF_IOCTL_SYNC, &sync) != 0) {
		snprintf(why, why_len, "dma-buf-sync-start errno=%d fd=%d",
			 errno, prime_fd);
		goto fail;
	}
	mapped = mmap(NULL, (size_t)size64, PROT_READ, MAP_SHARED, prime_fd, 0);
	if (mapped == MAP_FAILED) {
		snprintf(why, why_len, "dma-buf-mmap errno=%d bytes=%" PRIu64,
			 errno, size64);
		sync.flags = source_read_sync_flags(false);
		(void)ioctl(prime_fd, DMA_BUF_IOCTL_SYNC, &sync);
		goto fail;
	}
	*fb_out = fb;
	*map_out = mapped;
	*map_len_out = (size_t)size64;
	*prime_fd_out = prime_fd;
	return true;
fail:
	if (prime_fd >= 0)
		close(prime_fd);
	drmModeFreeFB2(fb);
	return false;
}

static bool surface_map_write(struct surface *surface, uint8_t **mapped_out,
			      void **map_data_out, const char *label,
			      char *why, size_t why_len)
{
	uint32_t map_stride = 0;
	void *map_data = NULL;
	uint8_t *mapped = gbm_bo_map(surface->bo, 0, 0, BO_W, OUT_H,
				     GBM_BO_TRANSFER_WRITE, &map_stride, &map_data);
	if (!mapped || !map_data || map_stride != surface->pitch ||
	    map_stride != BO_W * 4U) {
		snprintf(why, why_len,
			 "%s-gbm-map errno=%d mapped=%d map_data=%d stride=%u pitch=%u fb=%u",
			 label, errno, mapped != NULL, map_data != NULL, map_stride,
			 surface->pitch, surface->fb_id);
		if (map_data)
			gbm_bo_unmap(surface->bo, map_data);
		return false;
	}
	*mapped_out = mapped;
	*map_data_out = map_data;
	return true;
}

static bool surface_pair_initialize(struct surface_pair *pair,
				    char *why, size_t why_len)
{
	uint8_t *map_a = NULL, *map_b = NULL;
	void *map_data_a = NULL, *map_data_b = NULL;
	bool ok = false;
	if (!surface_map_write(&pair->a, &map_a, &map_data_a,
				"r9-init-primary", why, why_len) ||
	    !surface_map_write(&pair->b, &map_b, &map_data_b,
				"r9-init-overlay", why, why_len))
		goto out;
	if (!initialize_pair_contents(map_a, pair->a.pitch, map_b,
				      pair->b.pitch, BO_W, OUT_W,
				      OUT_H, PHASE_X)) {
		snprintf(why, why_len,
			 "r7-init-layout primary_pitch=%u overlay_pitch=%u alloc=%u visible=%u dest_x=%u height=%u",
			 pair->a.pitch, pair->b.pitch, BO_W, OUT_W,
			 PHASE_X, OUT_H);
		goto out;
	}
	ok = true;
out:
	if (map_data_b)
		gbm_bo_unmap(pair->b.bo, map_data_b);
	if (map_data_a)
		gbm_bo_unmap(pair->a.bo, map_data_a);
	return ok;
}

static bool write_pair(struct surface_pair *pair, int fd, uint32_t source_fb,
		       uint64_t *transform_ns_out,
		       uint32_t *source_pitch_out,
		       char *why, size_t why_len)
{
	drmModeFB2Ptr source = NULL;
	uint8_t *map = NULL;
	uint8_t *map_a = NULL;
	uint8_t *map_b = NULL;
	void *map_data_a = NULL, *map_data_b = NULL;
	size_t map_len = 0;
	int prime_fd = -1;
	uint64_t start_ns = monotonic_ns();
	bool ok = false;
#ifndef E3Q_HOST_TEST
	if (g_gpu_copy && !g_gpu_copy_disabled && pair->a.gpu && pair->b.gpu) {
		drmModeFB2Ptr source = drmModeGetFB2(fd, source_fb);
		int prime_fd = -1;
		uint64_t gpu_elapsed = 0;
		uint32_t input_pitch = 0;
		uint32_t input_width = 0;
		uint32_t input_height = 0;
		uint32_t input_offset = 0;
		uint64_t input_modifier = 0;
		bool gpu_ok = false;
		char gpu_why[192] = "source framebuffer unavailable";
		if (source && source->width == OUT_W && source->height == OUT_H &&
		    source->pixel_format == DRM_FORMAT_XRGB8888 &&
		    source->handles[0] &&
		    source->pitches[0] >= OUT_W * 4U &&
		    fb2_layout_is_linear(source->flags, source->modifier) &&
		    drmPrimeHandleToFD(fd, source->handles[0], DRM_CLOEXEC,
				      &prime_fd) == 0) {
			input_width = source->width;
			input_height = source->height;
			input_pitch = source->pitches[0];
			input_offset = source->offsets[0];
			input_modifier = source->modifier;
			gpu_ok = e3q_gpu_copy_pair(g_gpu_copy, prime_fd, source_fb,
				source->handles[0], input_width,
				input_height, input_pitch, input_offset,
				input_modifier, PHASE_X, pair->a.gpu, pair->b.gpu,
				&gpu_elapsed, gpu_why,
				sizeof(gpu_why));
		}
		if (prime_fd >= 0)
			close(prime_fd);
		if (source)
			drmModeFreeFB2(source);
		if (gpu_ok) {
			if (!g_gpu_copy_success_logged) {
				bridge_log("E3Q_LINEAR_GPU_COPY=PASS source_fb=%u source=XR24-Linear-%ux%u pitch=%u offset=%u modifier=%016" PRIx64 " import=EGLImage-texture draw=independent-GLES2-context outputs=primary+phase64-overlay transform_us=%" PRIu64,
					   source_fb, input_width, input_height,
					   input_pitch, input_offset, input_modifier,
					   gpu_elapsed / 1000U);
				g_gpu_copy_success_logged = true;
			}
			if (source_pitch_out)
				*source_pitch_out = input_pitch;
			if (transform_ns_out)
				*transform_ns_out = gpu_elapsed;
			return true;
		}
		g_gpu_copy_disabled = true;
		bridge_log("E3Q_LINEAR_GPU_COPY=FALLBACK source_fb=%u reason=%s",
			   source_fb, gpu_why);
	}
#endif
	if (!source_map_read(fd, source_fb, &source, &map, &map_len,
			     &prime_fd, why, why_len))
		goto out;
	if (map_len < (size_t)source->pitches[0] * OUT_H) {
		snprintf(why, why_len, "source-map-length actual=%zu expected=%zu",
			 map_len, (size_t)source->pitches[0] * OUT_H);
		goto out;
	}
	if (!surface_map_write(&pair->a, &map_a, &map_data_a,
			       "surface-a-padded-primary", why, why_len) ||
	    !surface_map_write(&pair->b, &map_b, &map_data_b,
			       "surface-b-ar24-mask64", why, why_len))
		goto out;
	if (!copy_pair_visible_static_mask_xrgb8888(map, source->pitches[0],
					 map_a, pair->a.pitch,
					 map_b, pair->b.pitch,
					 BO_W, OUT_W, OUT_H, PHASE_X)) {
		snprintf(why, why_len,
			 "fused-pair-copy src_pitch=%u pitch_a=%u pitch_b=%u dest_x=%u",
			 source->pitches[0], pair->a.pitch, pair->b.pitch, PHASE_X);
		goto out;
	}
	*source_pitch_out = source->pitches[0];
	ok = true;
out:
	if (map_data_b)
		gbm_bo_unmap(pair->b.bo, map_data_b);
	if (map_data_a)
		gbm_bo_unmap(pair->a.bo, map_data_a);
	if (map && map != MAP_FAILED)
		munmap(map, map_len);
	if (prime_fd >= 0) {
		struct dma_buf_sync sync = {
			.flags = source_read_sync_flags(false),
		};
		if (ioctl(prime_fd, DMA_BUF_IOCTL_SYNC, &sync) != 0) {
			if (ok) {
				snprintf(why, why_len,
					 "dma-buf-sync-end errno=%d fd=%d", errno,
					 prime_fd);
				ok = false;
			}
		}
		close(prime_fd);
	}
	if (source)
		drmModeFreeFB2(source);
	if (transform_ns_out) {
		uint64_t end_ns = monotonic_ns();
		*transform_ns_out = end_ns >= start_ns ? end_ns - start_ns : 0;
	}
	return ok;
}
/* Called with g_lock held. These are software pipeline timings, not a panel
 * FPS measurement; page-flip events are reported separately from submits. */
static void maybe_log_performance_sample(uint64_t now_ns, uint32_t source_fb,
					 uint32_t source_pitch, int slot)
{
	uint64_t elapsed_ns;
	if (!g_sample_start_ns) {
		g_sample_start_ns = now_ns;
		return;
	}
	if (now_ns < g_sample_start_ns)
		return;
	elapsed_ns = now_ns - g_sample_start_ns;
	if (elapsed_ns < UINT64_C(1000000000))
		return;
	bridge_log("E3Q_LINEAR_ALPHA_PHOC_PERF seq=%" PRIu64 " source_fb=%u src_pitch=%u slot=%d submit_fps_milli=%" PRIu64 " pageflip_hz_milli=%" PRIu64 " avg_transform_us=%" PRIu64 " avg_commit_return_us=%" PRIu64 " avg_pageflip_latency_us=%" PRIu64 " source_fb_switches=%" PRIu64,
		   g_frame_seq, source_fb, source_pitch, slot,
		   g_sample_frames * UINT64_C(1000000000000) / elapsed_ns,
		   g_sample_pageflips * UINT64_C(1000000000000) / elapsed_ns,
		   g_sample_frames ? g_sample_transform_ns / g_sample_frames / 1000U : 0,
		   g_sample_frames ? g_sample_submit_ns / g_sample_frames / 1000U : 0,
		   g_sample_pageflips ? g_sample_pageflip_ns / g_sample_pageflips / 1000U : 0,
		   g_sample_fb_id_changes);
	g_sample_start_ns = now_ns;
	g_sample_frames = 0;
	g_sample_pageflips = 0;
	g_sample_fb_id_changes = 0;
	g_sample_transform_ns = 0;
	g_sample_submit_ns = 0;
	g_sample_pageflip_ns = 0;
}

static bool bridge_initialize(int fd, const struct req_track *track,
			      uint32_t *source_fb)
{
	drmVersionPtr version = NULL;
	drmVersionPtr gpu_version = NULL;
	drmModeResPtr res = NULL;
	struct plane_info primary = { 0 }, overlay = { 0 };
	uint32_t crtc_id = 0, crtc_index = 0, fb = 0;
	uint64_t sw, sh, dw, dh, primary_z;
	bool ok = false;
	int i;
	if (g_init_attempted)
		return g_ready;
	g_init_attempted = true;
	version = drmGetVersion(fd);
	if (!version || !version->name || strcmp(version->name, "msm-kms") != 0 ||
	    drmIsMaster(fd) != 1) {
		bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_INIT=FAIL reason=not-msm-kms-master");
		goto out;
	}
	if (!choose_route(fd, track, &primary, &crtc_id, &crtc_index, &fb) ||
	    !source_geometry_ok(track, &primary) ||
	    !request_value_for(track, &primary, &primary.src_w, &sw) ||
	    !request_value_for(track, &primary, &primary.src_h, &sh) ||
	    !request_value_for(track, &primary, &primary.dst_w, &dw) ||
	    !request_value_for(track, &primary, &primary.dst_h, &dh) ||
	    !get_named_prop(fd, primary.id, DRM_MODE_OBJECT_PLANE, "zpos",
			    &primary.zpos) ||
	    !get_named_prop(fd, primary.id, DRM_MODE_OBJECT_PLANE, "alpha",
			    &primary.alpha) ||
	    !get_named_prop(fd, primary.id, DRM_MODE_OBJECT_PLANE,
			    "pixel blend mode", &primary.blend) ||
	    !request_value_for(track, &primary, &primary.zpos, &primary_z)) {
		bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_INIT=FAIL reason=primary-route-or-geometry");
		goto out;
	}
	if (sw != ((uint64_t)OUT_W << 16) || sh != ((uint64_t)OUT_H << 16) ||
	    dw != OUT_W || dh != OUT_H ||
	    !plane_supports_modifier(fd, primary.id, DRM_FORMAT_XRGB8888,
				     BRIDGE_MODIFIER) ||
	    !choose_overlay(fd, track, crtc_index, &primary, &overlay)) {
		bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_INIT=FAIL reason=plane-contract primary=%u crtc=%u", primary.id, crtc_id);
		goto out;
	}
	res = drmModeGetResources(fd);
	if (!res || crtc_index >= (uint32_t)res->count_crtcs ||
	    res->crtcs[crtc_index] != crtc_id) {
		bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_INIT=FAIL reason=crtc-index");
		goto out;
	}
	g_gpu_fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
	if (g_gpu_fd < 0)
		goto out;
	gpu_version = drmGetVersion(g_gpu_fd);
	if (!gpu_version || !gpu_version->name ||
	    strcmp(gpu_version->name, "msm") != 0)
		goto out;
	g_gbm = gbm_create_device(g_gpu_fd);
	if (!g_gbm)
		goto out;
#ifndef E3Q_HOST_TEST
	char gpu_init_why[192] = "unclassified";
	g_gpu_copy = e3q_gpu_copy_create(g_gpu_fd, g_gbm, gpu_init_why,
					 sizeof(gpu_init_why));
	if (g_gpu_copy)
		bridge_log("E3Q_LINEAR_GPU_COPY_INIT=PASS renderer=%s version=%s mode=independent-gbm-egl-context src=XR24-linear-offset+modifier output=XR24+AR24-linear sync=producer-glfinish-if-current+target-glfinish+implicit-dmabuf",
			   e3q_gpu_copy_renderer(g_gpu_copy),
			   e3q_gpu_copy_version(g_gpu_copy));
	else
		bridge_log("E3Q_LINEAR_GPU_COPY_INIT=FALLBACK reason=%s", gpu_init_why);
#endif
	g_kms_fd = fd;
	g_crtc_id = crtc_id;
	g_crtc_index = crtc_index;
	g_primary = primary;
	g_overlay = overlay;
	memset(&primary, 0, sizeof(primary));
	memset(&overlay, 0, sizeof(overlay));
	for (i = 0; i < 2; i++) {
		struct surface_pair *pair = &g_pairs[i];
		char why[192] = "unclassified";
		if (!surface_create(fd, &pair->a, DRM_FORMAT_XRGB8888) ||
		    !surface_create(fd, &pair->b, DRM_FORMAT_ARGB8888)) {
			bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_INIT=FAIL reason=surface-create slot=%d", i);
			goto out;
		}
		if (!surface_pair_initialize(pair, why, sizeof(why))) {
			bridge_log("E3Q_LINEAR_PADDED_PRIMARY_R12_INIT=FAIL reason=buffer-initialize slot=%d detail=%s",
				   i, why);
			goto out;
		}
		bridge_log("E3Q_LINEAR_PADDED_PRIMARY_R12_BUFFER_INIT=PASS slot=%d primary_pitch=%u overlay_pitch=%u allocation=2048x3120 visible=1440x3120 mask=static-phase64 padding=zeroed-once",
			   i, pair->a.pitch, pair->b.pitch);
	}
	g_ready = true;
	*source_fb = fb;
	bridge_log("E3Q_LINEAR_PADDED_PRIMARY_R12_INIT=PASS kms_fd=%d gpu_fd=%d crtc=%u crtc_index=%u primary=%u overlay=%u source_fb=%u source_geometry=1440x3120 primary_bo=2048x3120 primary_pitch=8192 formats=XR24(padded-primary)+AR24(overlay) modifiers=LINEAR scanout_surfaces=4 direct_phoc_primary=NO transform=gpu-eglimage-blit-with-cpu-fallback gpu=%s",
		   g_kms_fd, g_gpu_fd, g_crtc_id, g_crtc_index, g_primary.id,
		   g_overlay.id, fb, g_gpu_copy ? "available" : "unavailable");
	ok = true;
out:
	if (res)
		drmModeFreeResources(res);
	if (version)
		drmFreeVersion(version);
	if (gpu_version)
		drmFreeVersion(gpu_version);
	free_plane_info(&primary);
	free_plane_info(&overlay);
	if (!ok) {
		for (i = 0; i < 2; i++) {
			surface_destroy(fd, &g_pairs[i].a);
			surface_destroy(fd, &g_pairs[i].b);
		}
		free_plane_info(&g_primary);
		free_plane_info(&g_overlay);
#ifndef E3Q_HOST_TEST
		if (g_gpu_copy) {
			e3q_gpu_copy_destroy(g_gpu_copy);
			g_gpu_copy = NULL;
		}
#endif
		if (g_gbm) {
			gbm_device_destroy(g_gbm);
			g_gbm = NULL;
		}
		if (g_gpu_fd >= 0) {
			close(g_gpu_fd);
			g_gpu_fd = -1;
		}
		g_kms_fd = -1;
	}
	return ok;
}

static int add_prop(drmModeAtomicReqPtr req, uint32_t object, uint32_t prop,
		    uint64_t value)
{
	int ret;
	if (!prop || !real_atomic_add)
		return -1;
	g_internal = true;
	ret = real_atomic_add(req, object, prop, value);
	g_internal = false;
	return ret;
}

/* Called while g_lock is held. libdrm may call the interposed
 * drmModeAtomicFree() from inside its real commit implementation; mark that
 * nested library work so the free wrapper bypasses user-request tracking. */
static int real_atomic_commit_internal(int fd, const drmModeAtomicReqPtr req,
				       uint32_t flags, void *user_data)
{
	bool was_internal = g_internal;
	int ret;
	g_internal = true;
	ret = real_atomic_commit(fd, req, flags, user_data);
	g_internal = was_internal;
	return ret;
}

static bool apply_overlay_state(drmModeAtomicReqPtr req, uint32_t fb_id)
{
	uint64_t zpos;
	if (!request_value_for(NULL, &g_primary, &g_primary.zpos, &zpos))
		zpos = g_primary.zpos.current;
	if (fb_id == 0) {
		return add_prop(req, g_overlay.id, g_overlay.fb.id, 0) >= 0 &&
		       add_prop(req, g_overlay.id, g_overlay.crtc.id, 0) >= 0;
	}
	return add_prop(req, g_overlay.id, g_overlay.fb.id, fb_id) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.crtc.id, g_crtc_id) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.src_x.id,
			(uint64_t)PHASE_X << 16) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.src_y.id, 0) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.src_w.id,
			(uint64_t)OUT_W << 16) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.src_h.id,
			(uint64_t)OUT_H << 16) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.dst_x.id, 0) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.dst_y.id, 0) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.dst_w.id, OUT_W) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.dst_h.id, OUT_H) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.alpha.id, 65535) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.blend.id,
			g_overlay.coverage_value) >= 0 &&
	       add_prop(req, g_overlay.id, g_overlay.zpos.id, zpos + 1) >= 0;
}

static int fallback_to_original(int fd, drmModeAtomicReqPtr req,
				uint32_t flags, void *user_data,
				uint32_t source_fb, bool restore_primary,
				const char *reason)
{
	if (restore_primary &&
	    add_prop(req, g_primary.id, g_primary.fb.id, source_fb) < 0) {
		bridge_log("E3Q_LINEAR_ALPHA_FALLBACK=FAIL reason=restore-primary-property cause=%s",
			   reason);
		errno = EIO;
		return -1;
	}
	if (g_ready && !apply_overlay_state(req, 0)) {
		bridge_log("E3Q_LINEAR_ALPHA_FALLBACK=FAIL reason=disable-overlay cause=%s",
			   reason);
		errno = EIO;
		return -1;
	}
	g_enabled = false;
	bridge_log("E3Q_LINEAR_ALPHA_FALLBACK=ORIGINAL_PHOC_FRAME cause=%s overlay_disabled=%d",
		   reason, g_ready ? 1 : 0);
	return real_atomic_commit_internal(fd, req, flags, user_data);
}

static bool commit_properties_match(const struct req_track *track,
				    uint32_t *source_fb, bool *disabled)
{
	uint64_t fb, crtc, sx, sy, sw, sh, dx, dy, dw, dh;
	if (!request_value_for(track, &g_primary, &g_primary.fb, &fb))
		return false;
	if (fb == 0) {
		*source_fb = 0;
		*disabled = true;
		return true;
	}
	if (!request_value_for(track, &g_primary, &g_primary.crtc, &crtc) ||
	    crtc != g_crtc_id ||
	    !request_value_for(track, &g_primary, &g_primary.src_x, &sx) ||
	    !request_value_for(track, &g_primary, &g_primary.src_y, &sy) ||
	    !request_value_for(track, &g_primary, &g_primary.src_w, &sw) ||
	    !request_value_for(track, &g_primary, &g_primary.src_h, &sh) ||
	    !request_value_for(track, &g_primary, &g_primary.dst_x, &dx) ||
	    !request_value_for(track, &g_primary, &g_primary.dst_y, &dy) ||
	    !request_value_for(track, &g_primary, &g_primary.dst_w, &dw) ||
	    !request_value_for(track, &g_primary, &g_primary.dst_h, &dh) ||
	    sx != 0 || sy != 0 || sw != ((uint64_t)OUT_W << 16) ||
	    sh != ((uint64_t)OUT_H << 16) || (int64_t)dx != 0 ||
	    (int64_t)dy != 0 || dw != OUT_W || dh != OUT_H)
		return false;
	*source_fb = (uint32_t)fb;
	*disabled = false;
	return true;
}

int drmModeAtomicCommit(int fd, const drmModeAtomicReqPtr req_const,
		uint32_t flags, void *user_data)
{
	drmModeAtomicReqPtr req = (drmModeAtomicReqPtr)req_const;
	struct req_track *track;
	enum primary_update update;
	uint32_t source_fb = 0;
	bool disabled = false;
	int ret, slot;
	uint64_t transform_ns = 0;
	uint64_t submit_start_ns, submit_end_ns;
	uint32_t source_pitch = 0;
	char write_error[256] = "unclassified";
	if (!real_atomic_commit)
		real_atomic_commit = dlsym(RTLD_NEXT, "drmModeAtomicCommit");
	if (!real_atomic_commit) {
		errno = ENOSYS;
		return -1;
	}
	if (!g_enabled || g_internal || (flags & DRM_MODE_ATOMIC_TEST_ONLY))
		return real_atomic_commit(fd, req, flags, user_data);
	pthread_mutex_lock(&g_lock);
	track = find_request(req);
	if (track && track->overflow) {
			bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_COMMIT=FAIL reason=request-tracking-overflow");
		errno = EOVERFLOW;
		pthread_mutex_unlock(&g_lock);
		return -1;
	}
	if (!g_ready) {
		if (!track || !request_has_primary_scanout(fd, track)) {
			pthread_mutex_unlock(&g_lock);
			return real_atomic_commit(fd, req, flags, user_data);
		}
		if (!bridge_initialize(fd, track, &source_fb)) {
			bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_INIT=FALLBACK original_frame=unchanged");
			g_enabled = false;
			pthread_mutex_unlock(&g_lock);
			return real_atomic_commit(fd, req, flags, user_data);
		}
	}
	if (fd != g_kms_fd) {
		pthread_mutex_unlock(&g_lock);
		return real_atomic_commit(fd, req, flags, user_data);
	}
	update = classify_primary_update(track, &g_primary);
	if (update == PRIMARY_UPDATE_PASS_THROUGH) {
		pthread_mutex_unlock(&g_lock);
		return real_atomic_commit(fd, req, flags, user_data);
	}
	if (update == PRIMARY_UPDATE_REJECT) {
		bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_COMMIT=FAIL reason=primary-update-without-new-frame");
		ret = fallback_to_original(fd, req, flags, user_data,
					   source_fb, false,
					   "unexpected-primary-state");
		pthread_mutex_unlock(&g_lock);
		return ret;
	}
	if (update == PRIMARY_UPDATE_DISABLE) {
		source_fb = 0;
		disabled = true;
	} else if (!track ||
		   !commit_properties_match(track, &source_fb, &disabled)) {
		bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_COMMIT=FAIL reason=untracked-or-unexpected-primary-state");
		errno = EOPNOTSUPP;
		pthread_mutex_unlock(&g_lock);
		return -1;
	}
	if (disabled) {
		if (g_pending_pair != -1 ||
		    ((flags & DRM_MODE_ATOMIC_NONBLOCK) &&
		     (!(flags & DRM_MODE_PAGE_FLIP_EVENT) || user_data == NULL))) {
			bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_COMMIT=FAIL reason=disable-with-unsafe-pageflip-retirement pending=%d flags=%x user_data=%p",
				   g_pending_pair, flags, user_data);
			errno = EBUSY;
			pthread_mutex_unlock(&g_lock);
			return -1;
		}
		if (update == PRIMARY_UPDATE_DISABLE &&
		    !request_has_property(track, g_primary.id, g_primary.fb.id) &&
		    add_prop(req, g_primary.id, g_primary.fb.id, 0) < 0) {
			errno = EIO;
			pthread_mutex_unlock(&g_lock);
			return -1;
		}
		if (update == PRIMARY_UPDATE_DISABLE &&
		    !request_has_property(track, g_primary.id, g_primary.crtc.id) &&
		    add_prop(req, g_primary.id, g_primary.crtc.id, 0) < 0) {
			errno = EIO;
			pthread_mutex_unlock(&g_lock);
			return -1;
		}
		if (!apply_overlay_state(req, 0)) {
			errno = EIO;
			pthread_mutex_unlock(&g_lock);
			return -1;
		}
		ret = real_atomic_commit_internal(fd, req, flags, user_data);
		if (ret == 0 && !(flags & DRM_MODE_ATOMIC_NONBLOCK))
			g_current_pair = -1;
		else if (ret == 0) {
			g_pending_pair = -2;
			g_pending_user_data = user_data;
		}
		pthread_mutex_unlock(&g_lock);
		return ret;
	}
	if (g_pending_pair != -1 ||
	    ((flags & DRM_MODE_ATOMIC_NONBLOCK) &&
	     (!(flags & DRM_MODE_PAGE_FLIP_EVENT) || user_data == NULL))) {
		bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_COMMIT=FAIL reason=unsafe-pageflip-lifetime pending=%d flags=%x user_data=%p",
			   g_pending_pair, flags, user_data);
		errno = EBUSY;
		pthread_mutex_unlock(&g_lock);
		return -1;
	}
	slot = g_current_pair < 0 ? 0 : 1 - g_current_pair;
	if (!write_pair(&g_pairs[slot], fd, source_fb, &transform_ns,
			&source_pitch,
			write_error, sizeof(write_error))) {
		if (!g_logged_source_write_failure) {
			bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_COMMIT=FAIL reason=source-map-or-Linear-write detail=%s source_fb=%u",
				   write_error, source_fb);
			g_logged_source_write_failure = true;
		}
		ret = fallback_to_original(fd, req, flags, user_data,
					   source_fb, false,
					   "source-map-or-copy-failed");
		pthread_mutex_unlock(&g_lock);
		return ret;
	}
	if (add_prop(req, g_primary.id, g_primary.fb.id,
		     g_pairs[slot].a.fb_id) < 0) {
		bridge_log("E3Q_LINEAR_PADDED_PRIMARY_R12_COMMIT=FAIL reason=primary-property-insertion");
		ret = fallback_to_original(fd, req, flags, user_data,
					   source_fb, false,
					   "primary-property-insertion");
		pthread_mutex_unlock(&g_lock);
		return ret;
	}
	if (!apply_overlay_state(req, g_pairs[slot].b.fb_id)) {
		bridge_log("E3Q_LINEAR_ALPHA_PHOC_BRIDGE_COMMIT=FAIL reason=overlay-property-insertion");
		ret = fallback_to_original(fd, req, flags, user_data,
					   source_fb, true,
					   "overlay-property-insertion");
		pthread_mutex_unlock(&g_lock);
		return ret;
	}
	if (!g_frame_seq) {
		uint32_t test_flags = DRM_MODE_ATOMIC_TEST_ONLY |
			(flags & DRM_MODE_ATOMIC_ALLOW_MODESET);
		ret = real_atomic_commit_internal(fd, req, test_flags, NULL);
		if (ret != 0) {
			bridge_log("E3Q_LINEAR_PADDED_PRIMARY_R12_TEST_ONLY=FAIL errno=%d primary=%u overlay=%u",
				   errno, g_primary.id, g_overlay.id);
			ret = fallback_to_original(fd, req, flags, user_data,
					   source_fb, true,
					   "atomic-test-only-failed");
			pthread_mutex_unlock(&g_lock);
			return ret;
		}
		bridge_log("E3Q_LINEAR_PADDED_PRIMARY_R12_TEST_ONLY=PASS crtc=%u primary=%u overlay=%u formats=XR24(primary-2048x3120,pitch8192)+AR24(overlay-2048x3120,pitch8192) modifier=LINEAR alpha=65535 mask=64-on/64-off primary_src=1440x3120 overlay_src_x=%u",
			   g_crtc_id, g_primary.id, g_overlay.id,
			   PHASE_X);
	}
	submit_start_ns = monotonic_ns();
	ret = real_atomic_commit_internal(fd, req, flags, user_data);
	submit_end_ns = monotonic_ns();
	if (ret == 0) {
		uint64_t submit_elapsed_ns = submit_end_ns >= submit_start_ns ?
			submit_end_ns - submit_start_ns : 0;
		if (g_frame_seq < 4U)
			bridge_log("E3Q_LINEAR_PADDED_PRIMARY_R12_COMMIT=ACCEPTED seq=%" PRIu64 " source_fb=%u source_pitch=%u primary_fb=%u primary_fb_width=2048 primary_pitch=8192 primary_src=1440x3120 overlay_fb=%u overlay_pitch=8192 flags=%x",
				   g_frame_seq + 1U, source_fb, source_pitch,
				   g_pairs[slot].a.fb_id, g_pairs[slot].b.fb_id,
				   flags);
		g_frame_seq++;
		if (g_have_source_fb && g_last_source_fb != source_fb)
			g_sample_fb_id_changes++;
		g_last_source_fb = source_fb;
		g_have_source_fb = true;
		if (!g_sample_start_ns)
			g_sample_start_ns = submit_end_ns;
		g_sample_frames++;
		g_sample_transform_ns += transform_ns;
		g_sample_submit_ns += submit_elapsed_ns;
		if (flags & DRM_MODE_ATOMIC_NONBLOCK) {
			g_pending_pair = slot;
			g_pending_user_data = user_data;
			g_pending_submit_ns = submit_end_ns;
		} else {
			g_current_pair = slot;
		}
		maybe_log_performance_sample(submit_end_ns, source_fb,
					     source_pitch, slot);
	}
	pthread_mutex_unlock(&g_lock);
	return ret;
}

static void bridge_page_flip_done(int fd, void *user_data)
{
	pthread_mutex_lock(&g_lock);
	if (fd == g_kms_fd && g_pending_pair != -1 &&
	    user_data == g_pending_user_data) {
		uint64_t now_ns = monotonic_ns();
		g_current_pair = g_pending_pair >= 0 ? g_pending_pair : -1;
		if (g_frame_seq <= 4U)
			bridge_log("E3Q_LINEAR_PADDED_PRIMARY_R12_PAGEFLIP=OBSERVED current_slot=%d seq=%" PRIu64,
				   g_current_pair, g_frame_seq);
		g_sample_pageflips++;
		if (g_pending_submit_ns && now_ns >= g_pending_submit_ns)
			g_sample_pageflip_ns += now_ns - g_pending_submit_ns;
		g_pending_pair = -1;
		g_pending_user_data = NULL;
		g_pending_submit_ns = 0;
	}
	pthread_mutex_unlock(&g_lock);
}

static void bridge_flip_handler(int fd, unsigned int sequence,
				unsigned int tv_sec, unsigned int tv_usec,
				void *user_data)
{
	const drmEventContext *ctx = g_event_context;
	bridge_page_flip_done(fd, user_data);
	if (ctx && ctx->page_flip_handler)
		ctx->page_flip_handler(fd, sequence, tv_sec, tv_usec, user_data);
}

static void bridge_flip_handler2(int fd, unsigned int sequence,
				 unsigned int tv_sec, unsigned int tv_usec,
				 unsigned int crtc_id, void *user_data)
{
	const drmEventContext *ctx = g_event_context;
	bridge_page_flip_done(fd, user_data);
	if (ctx && ctx->page_flip_handler2)
		ctx->page_flip_handler2(fd, sequence, tv_sec, tv_usec, crtc_id,
					user_data);
	else if (ctx && ctx->page_flip_handler)
		ctx->page_flip_handler(fd, sequence, tv_sec, tv_usec, user_data);
}

int drmHandleEvent(int fd, drmEventContextPtr evctx)
{
	drmEventContext wrapped;
	const drmEventContext *previous_ctx = g_event_context;
	int previous_fd = g_event_fd;
	int ret;
	if (!real_handle_event)
		real_handle_event = dlsym(RTLD_NEXT, "drmHandleEvent");
	if (!real_handle_event) {
		errno = ENOSYS;
		return -1;
	}
	if (!g_enabled || fd != g_kms_fd || !evctx)
		return real_handle_event(fd, evctx);
	wrapped = *evctx;
	g_event_context = evctx;
	g_event_fd = fd;
	if (wrapped.version >= 3)
		wrapped.page_flip_handler2 = bridge_flip_handler2;
	if (wrapped.page_flip_handler || wrapped.version < 3)
		wrapped.page_flip_handler = bridge_flip_handler;
	ret = real_handle_event(fd, &wrapped);
	g_event_context = previous_ctx;
	g_event_fd = previous_fd;
	return ret;
}
