// SPDX-License-Identifier: GPL-2.0-only
/* User-stoppable volatile S3916 report-to-Linux-input session; no firmware/NVM path. */
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/spi/spi.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/workqueue.h>
#include "e3q_s3916_report_parser.h"

#define E3Q_HEADER_LEN 4
#define E3Q_IDENTIFY_FRAME_LEN 27
#define E3Q_STATUS_EVENT_PAYLOAD_LEN 16
#define E3Q_STATUS_EVENT_FRAME_LEN 19
#define E3Q_MAX_STATUS_EVENTS 8
#define E3Q_COMMAND_FRAME_LEN 4
#define E3Q_MAX_REPORT_CONFIG_LEN 128
#define E3Q_REPORT_CONFIG_FRAME_MAX (E3Q_MAX_REPORT_CONFIG_LEN + 3)
#define E3Q_MAX_TOUCH_REPORT_LEN 128
#define E3Q_MAX_SEC_COORDINATE_PAYLOAD \
	(E3Q_SEC_COORDINATE_EVENT_BYTES * E3Q_SEC_COORDINATE_MAX_EVENTS)
#define E3Q_TOUCH_REPORT_FRAME_MAX (E3Q_MAX_SEC_COORDINATE_PAYLOAD + 3)
#define E3Q_C1_TRACE_CAPACITY 24
#define E3Q_RESPONSE_TIMEOUT_MS 5000
#define E3Q_RESPONSE_POLL_MS 10
#define E3Q_RECOVERY_INITIAL_DELAY_MS 1000
#define E3Q_RECOVERY_MAX_DELAY_MS 30000
#define E3Q_RECOVERY_SLEEP_SLICE_MS 100
#define E3Q_S3916_SPI_HZ 10000000
#define E3Q_TCM_MARKER 0xa5
#define E3Q_REPORT_IDENTIFY 0x10
#define E3Q_CMD_GET_TOUCH_REPORT_CONFIG 0x25
#define E3Q_CMD_ENABLE_REPORT 0x05
#define E3Q_CMD_DISABLE_REPORT 0x06
#define E3Q_REPORT_TOUCH 0x11
#define E3Q_REPORT_SEC_COORDINATE_EVENT 0xc1
#define E3Q_STATUS_IDLE 0x00
#define E3Q_STATUS_OK 0x01
#define E3Q_STATUS_CONTINUED_READ 0x03
#define E3Q_REPORT_SEC_STATUS_EVENT 0xc2

enum e3q_query_state {
	E3Q_QUERY_IDLE,
	E3Q_QUERY_QUEUED,
	E3Q_QUERY_RUNNING,
	E3Q_QUERY_DONE,
};

enum e3q_phase {
	E3Q_PHASE_IDLE,
	E3Q_PHASE_PREPARING,
	E3Q_PHASE_ARMED,
	E3Q_PHASE_CLEANUP,
	E3Q_PHASE_RECOVERING,
	E3Q_PHASE_DONE,
};

struct e3q_c1_trace_state {
	u32 total;
	u32 slot_press_count[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u32 slot_move_count[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u32 slot_release_count[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u32 slot_none_count[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u32 slot_ignored_count[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u32 slot_last_seq[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u32 slot_last_report[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u16 pre_cleanup_slot_mask;
	u16 slot_last_mask_before[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u16 slot_last_mask_after[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u16 slot_last_x[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u16 slot_last_y[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u8 slot_last_action[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u8 slot_last_type[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u8 slot_last_decision[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u8 slot_last_raw[E3Q_SEC_COORDINATE_MAX_EVENTS]
		[E3Q_SEC_COORDINATE_EVENT_BYTES];
	struct {
		u32 seq;
		u32 report;
		u16 mask_before;
		u16 mask_after;
		u16 x;
		u16 y;
		u8 event_index;
		u8 event_id;
		u8 tracking_id;
		u8 action;
		u8 touch_type;
		u8 decision;
		u8 raw[E3Q_SEC_COORDINATE_EVENT_BYTES];
	} records[E3Q_C1_TRACE_CAPACITY];
};

struct e3q_report_config_result {
	int io_enable_rc;
	int avdd_enable_rc;
	int identify_header_spi_rc;
	int identify_frame_spi_rc;
	int command_spi_rc;
	int response_header_spi_rc;
	int report_frame_spi_rc;
	int enable_command_spi_rc;
	int enable_header_spi_rc;
	int touch_frame_spi_rc;
	int disable_command_spi_rc;
	int disable_header_spi_rc;
	int avdd_disable_rc;
	int io_disable_rc;
	u32 poll_count;
	u32 enable_poll_count;
	u32 touch_poll_count;
	u32 empty_status_ok_count;
	u32 disable_poll_count;
	u32 status_event_count;
	u32 status_event_drained_count;
	u32 touch_report_count;
	u32 prearm_touch_report_count;
	u32 armed_touch_report_count;
	u32 sec_coordinate_header_count;
	u32 sec_coordinate_report_count;
	u32 prearm_sec_coordinate_report_count;
	u32 armed_sec_coordinate_report_count;
	u32 sec_coordinate_record_count;
	u32 sec_coordinate_contact_count;
	u32 sec_coordinate_release_count;
	u32 sec_coordinate_ignored_count;
	u32 active_report_count;
	u32 zero_contact_report_count;
	u32 input_frame_count;
	bool status_event_history_truncated;
	bool sec_coordinate_overflow;
	bool identify_header_valid;
	bool identify_header_match;
	bool identify_frame_attempted;
	bool identify_frame_valid;
	bool command_attempted;
	bool response_header_valid;
	bool response_header_match;
	bool report_frame_attempted;
	bool report_frame_valid;
	bool report_config_exact;
	bool enable_command_attempted;
	bool enable_ack;
	bool touch_window_complete;
	bool stop_requested;
	bool touch_report_seen;
	bool touch_frame_valid;
	bool touch_release_seen;
	bool enable_may_have_reached_device;
	bool cleanup_release_sent;
	bool disable_command_attempted;
	bool disable_ack;
	u16 report_payload_len;
	u16 touch_payload_len;
	u16 sec_coordinate_frame_len;
	u16 first_contact_frame_len;
	u16 first_release_frame_len;
	u16 last_x;
	u16 last_y;
	u16 active_slot_mask;
	u16 active_x[E3Q_SEC_COORDINATE_MAX_EVENTS];
	u16 active_y[E3Q_SEC_COORDINATE_MAX_EVENTS];
	int sec_coordinate_parse_rc;
	u8 last_slot;
	u8 last_classification;
	u8 identify_header[E3Q_HEADER_LEN];
	u8 identify_frame[E3Q_IDENTIFY_FRAME_LEN];
	u8 command[3];
	u8 response_header[E3Q_HEADER_LEN];
	u8 report_frame[E3Q_REPORT_CONFIG_FRAME_MAX];
	u8 enable_command[E3Q_COMMAND_FRAME_LEN];
	u8 enable_response_header[E3Q_HEADER_LEN];
	u8 touch_report_header[E3Q_HEADER_LEN];
	u8 touch_frame[E3Q_TOUCH_REPORT_FRAME_MAX];
	u8 sec_coordinate_frame[E3Q_TOUCH_REPORT_FRAME_MAX];
	u8 first_contact_frame[E3Q_TOUCH_REPORT_FRAME_MAX];
	u8 first_release_frame[E3Q_TOUCH_REPORT_FRAME_MAX];
	u8 disable_command[E3Q_COMMAND_FRAME_LEN];
	u8 disable_response_header[E3Q_HEADER_LEN];
	u8 status_event_headers[E3Q_MAX_STATUS_EVENTS][E3Q_HEADER_LEN];
	u8 status_event_frames[E3Q_MAX_STATUS_EVENTS][E3Q_STATUS_EVENT_FRAME_LEN];
};

struct e3q_status_hex {
	char identify_header[2 * E3Q_HEADER_LEN + 1];
	char identify_frame[2 * E3Q_IDENTIFY_FRAME_LEN + 1];
	char response_header[2 * E3Q_HEADER_LEN + 1];
	char report_frame[2 * E3Q_REPORT_CONFIG_FRAME_MAX + 1];
	char touch_frame[2 * E3Q_TOUCH_REPORT_FRAME_MAX + 1];
	char first_contact_frame[2 * E3Q_TOUCH_REPORT_FRAME_MAX + 1];
	char first_release_frame[2 * E3Q_TOUCH_REPORT_FRAME_MAX + 1];
	char enable_command[2 * E3Q_COMMAND_FRAME_LEN + 1];
	char enable_response_header[2 * E3Q_HEADER_LEN + 1];
	char touch_report_header[2 * E3Q_HEADER_LEN + 1];
	char disable_command[2 * E3Q_COMMAND_FRAME_LEN + 1];
	char disable_response_header[2 * E3Q_HEADER_LEN + 1];
	char event_headers[2 * E3Q_MAX_STATUS_EVENTS * E3Q_HEADER_LEN + 1];
	char event_frames[2 * E3Q_MAX_STATUS_EVENTS * E3Q_STATUS_EVENT_FRAME_LEN + 1];
};

enum e3q_c1_trace_decision {
	E3Q_C1_TRACE_NONE = 0,
	E3Q_C1_TRACE_UNSUPPORTED_TYPE = 1,
	E3Q_C1_TRACE_CONTACT_ACCEPTED = 2,
	E3Q_C1_TRACE_RELEASE_ACCEPTED = 3,
	E3Q_C1_TRACE_RELEASE_INACTIVE = 4,
};

struct e3q_s3916_report_config {
	struct spi_device *spi;
	struct regulator *io;
	struct regulator *avdd;
	struct input_dev *input;
	struct mutex lock;
	struct work_struct work;
	bool stop_requested;
	enum e3q_query_state state;
	enum e3q_phase phase;
	u32 recovery_attempts;
	u32 recovery_successes;
	u32 recovery_streak;
	int last_recovery_spi_rc;
	bool recovery_pending;
	struct e3q_report_config_result result;
	struct e3q_c1_trace_state trace;
};

static const char *e3q_state_name(enum e3q_query_state state)
{
	switch (state) {
	case E3Q_QUERY_IDLE:
		return "IDLE";
	case E3Q_QUERY_QUEUED:
		return "QUEUED";
	case E3Q_QUERY_RUNNING:
		return "RUNNING";
	case E3Q_QUERY_DONE:
		return "DONE";
	default:
		return "INVALID";
	}
}

static const char *e3q_phase_name(enum e3q_phase phase)
{
	switch (phase) {
	case E3Q_PHASE_IDLE:
		return "IDLE";
	case E3Q_PHASE_PREPARING:
		return "PREPARING";
	case E3Q_PHASE_ARMED:
		return "ARMED";
	case E3Q_PHASE_CLEANUP:
		return "CLEANUP";
	case E3Q_PHASE_RECOVERING:
		return "RECOVERING";
	case E3Q_PHASE_DONE:
		return "DONE";
	default:
		return "INVALID";
	}
}

static void e3q_set_phase(struct e3q_s3916_report_config *probe,
			  enum e3q_phase phase)
{
	mutex_lock(&probe->lock);
	probe->phase = phase;
	if (phase == E3Q_PHASE_ARMED && probe->recovery_pending) {
		probe->recovery_successes++;
		probe->recovery_streak = 0;
		probe->recovery_pending = false;
	}
	mutex_unlock(&probe->lock);
}

static void e3q_format_hex(const u8 *data, size_t len, char *out)
{
	static const char digits[] = "0123456789abcdef";
	size_t i;

	for (i = 0; i < len; i++) {
		out[i * 2] = digits[data[i] >> 4];
		out[i * 2 + 1] = digits[data[i] & 0x0f];
	}
	out[len * 2] = '\0';
}

static void e3q_trace_c1_event(struct e3q_s3916_report_config *probe,
			       const u8 *raw,
			       const struct e3q_sec_coordinate_event *event,
			       unsigned int event_index, u32 report,
				       u16 mask_before, u16 mask_after,
				       u8 decision)
{
	struct e3q_c1_trace_state *r = &probe->trace;
	u32 seq = r->total + 1;
	unsigned int slot = event->tracking_id;
	unsigned int index = (seq - 1) % E3Q_C1_TRACE_CAPACITY;

	r->records[index].seq = seq;
	r->records[index].report = report;
	r->records[index].event_index = event_index;
	r->records[index].event_id = event->event_id;
	r->records[index].tracking_id = event->tracking_id;
	r->records[index].action = event->action;
	r->records[index].touch_type = event->touch_type;
	r->records[index].x = event->x;
	r->records[index].y = event->y;
	r->records[index].mask_before = mask_before;
	r->records[index].mask_after = mask_after;
	r->records[index].decision = decision;
	memcpy(r->records[index].raw, raw, E3Q_SEC_COORDINATE_EVENT_BYTES);
	r->total = seq;

	switch (event->action) {
	case E3Q_SEC_COORD_ACTION_PRESS:
		r->slot_press_count[slot]++;
		break;
	case E3Q_SEC_COORD_ACTION_MOVE:
		r->slot_move_count[slot]++;
		break;
	case E3Q_SEC_COORD_ACTION_RELEASE:
		r->slot_release_count[slot]++;
		break;
	default:
		r->slot_none_count[slot]++;
		break;
	}
	if (decision == E3Q_C1_TRACE_UNSUPPORTED_TYPE ||
	    decision == E3Q_C1_TRACE_RELEASE_INACTIVE)
		r->slot_ignored_count[slot]++;
	r->slot_last_seq[slot] = seq;
	r->slot_last_report[slot] = report;
	r->slot_last_action[slot] = event->action;
	r->slot_last_type[slot] = event->touch_type;
	r->slot_last_decision[slot] = decision;
	r->slot_last_x[slot] = event->x;
	r->slot_last_y[slot] = event->y;
	r->slot_last_mask_before[slot] = mask_before;
	r->slot_last_mask_after[slot] = mask_after;
	memcpy(r->slot_last_raw[slot], raw, E3Q_SEC_COORDINATE_EVENT_BYTES);
}

static int e3q_exchange(struct spi_device *spi, const u8 *tx, u8 *rx,
			size_t len)
{
	struct spi_transfer xfer = {
		.tx_buf = tx,
		.rx_buf = rx,
		.len = len,
		.speed_hz = E3Q_S3916_SPI_HZ,
		.bits_per_word = 8,
	};

	return spi_sync_transfer(spi, &xfer, 1);
}

static bool e3q_drain_status_event(struct e3q_s3916_report_config *probe,
				   struct e3q_report_config_result *r)
{
	u8 tx[E3Q_STATUS_EVENT_FRAME_LEN];
	u8 discarded_frame[E3Q_STATUS_EVENT_FRAME_LEN];
	u8 *frame;
	unsigned int index = r->status_event_count;
	bool retain = index < E3Q_MAX_STATUS_EVENTS;
	int ret;

	if (!retain)
		r->status_event_history_truncated = true;
	memset(tx, 0xff, sizeof(tx));
	if (retain)
		memcpy(r->status_event_headers[index], r->response_header,
		       E3Q_HEADER_LEN);
	r->status_event_count++;
	if (r->response_header[2] != E3Q_STATUS_EVENT_PAYLOAD_LEN ||
	    r->response_header[3] != 0x00)
		return false;

	/* Keep the first eight diagnostic frames, but always drain later events. */
	frame = retain ? r->status_event_frames[index] : discarded_frame;
	usleep_range(100, 100);
	ret = e3q_exchange(probe->spi, tx, frame, sizeof(tx));
	if (ret)
		return false;
	if (frame[0] != E3Q_TCM_MARKER ||
	    frame[1] != E3Q_STATUS_CONTINUED_READ)
		return false;
	r->status_event_drained_count++;
	return true;
}

static bool e3q_drain_touch_report(struct e3q_s3916_report_config *probe,
				   struct e3q_report_config_result *r,
				   bool publish_input)
{
	u8 tx[E3Q_TOUCH_REPORT_FRAME_MAX];
	u8 scratch[E3Q_TOUCH_REPORT_FRAME_MAX];
	u8 *frame;
	struct e3q_touch_object objects[E3Q_TOUCH_MAX_OBJECTS];
	unsigned int object_count = 0;
	unsigned int i;
	u16 payload_len = r->response_header[2] |
		((u16)r->response_header[3] << 8);
	int ret;

	if (r->response_header[1] != E3Q_REPORT_TOUCH || !payload_len ||
	    payload_len > E3Q_MAX_TOUCH_REPORT_LEN)
		return false;
	memset(tx, 0xff, sizeof(tx));
	frame = r->touch_report_seen ? scratch : r->touch_frame;
	usleep_range(100, 100);
	ret = e3q_exchange(probe->spi, tx, frame, payload_len + 3);
	r->touch_frame_spi_rc = ret;
	if (ret)
		return false;
	if (frame[0] != E3Q_TCM_MARKER ||
		frame[1] != E3Q_STATUS_CONTINUED_READ ||
		frame[payload_len + 2] != 0x5a)
		return false;

	r->touch_report_count++;
	if (!publish_input) {
		r->prearm_touch_report_count++;
		return true;
	}
	r->armed_touch_report_count++;
	if (!r->touch_report_seen) {
		r->touch_payload_len = payload_len;
		memcpy(r->touch_report_header, r->response_header,
		       E3Q_HEADER_LEN);
		r->touch_frame_valid = true;
		r->touch_report_seen = true;
	}
	ret = e3q_parse_touch_payload(&frame[2], payload_len, objects,
				      E3Q_TOUCH_MAX_OBJECTS, &object_count);
	if (ret)
		return false;

	for (i = 0; i < object_count; i++) {
		struct e3q_touch_object *object = &objects[i];

		input_mt_slot(probe->input, object->index);
		input_mt_report_slot_state(probe->input, MT_TOOL_FINGER, true);
		input_report_abs(probe->input, ABS_MT_POSITION_X, object->x);
		input_report_abs(probe->input, ABS_MT_POSITION_Y, object->y);
		r->last_slot = object->index;
		r->last_classification = object->classification;
		r->last_x = object->x;
		r->last_y = object->y;
	}
	input_mt_sync_frame(probe->input);
	input_sync(probe->input);
	r->input_frame_count++;

	if (object_count) {
		r->active_report_count++;
		if (!r->first_contact_frame_len) {
			r->first_contact_frame_len = payload_len + 3;
			memcpy(r->first_contact_frame, frame, payload_len + 3);
		}
	} else {
		r->zero_contact_report_count++;
		if (r->active_report_count) {
			r->touch_release_seen = true;
			if (!r->first_release_frame_len) {
				r->first_release_frame_len = payload_len + 3;
				memcpy(r->first_release_frame, frame, payload_len + 3);
			}
		}
	}
	return true;
}

static bool e3q_sec_touch_type_supported(u8 touch_type)
{
	return touch_type == E3Q_SEC_TOUCHTYPE_NORMAL ||
		touch_type == E3Q_SEC_TOUCHTYPE_GLOVE ||
		touch_type == E3Q_SEC_TOUCHTYPE_PALM ||
		touch_type == E3Q_SEC_TOUCHTYPE_WET;
}

static bool e3q_drain_sec_coordinate_report(
				struct e3q_s3916_report_config *probe,
				struct e3q_report_config_result *r,
				bool publish_input)
{
	u8 tx[E3Q_TOUCH_REPORT_FRAME_MAX];
	u8 scratch[E3Q_TOUCH_REPORT_FRAME_MAX];
	u8 *frame;
	struct e3q_sec_coordinate_event events[E3Q_SEC_COORDINATE_MAX_EVENTS];
	unsigned int event_count = 0;
	unsigned int i;
	u16 payload_len = r->response_header[2] |
		((u16)r->response_header[3] << 8);
	bool input_changed = false;
	bool contact_transition = false;
	bool released_active_contact = false;
	u16 released_slot_mask = 0;
	unsigned int slot;

	r->sec_coordinate_header_count++;
	if (r->response_header[1] != E3Q_REPORT_SEC_COORDINATE_EVENT ||
	    !payload_len || payload_len > E3Q_MAX_SEC_COORDINATE_PAYLOAD ||
	    payload_len % E3Q_SEC_COORDINATE_EVENT_BYTES) {
		r->sec_coordinate_overflow = true;
		return false;
	}
	memset(tx, 0xff, sizeof(tx));
	frame = r->touch_report_seen ? scratch : r->touch_frame;
	usleep_range(100, 100);
	r->touch_frame_spi_rc = e3q_exchange(probe->spi, tx, frame,
					     payload_len + 3);
	if (r->touch_frame_spi_rc)
		return false;
	if (frame[0] != E3Q_TCM_MARKER ||
	    frame[1] != E3Q_STATUS_CONTINUED_READ ||
	    frame[payload_len + 2] != 0x5a)
		return false;

	r->touch_report_count++;
	r->sec_coordinate_report_count++;
	if (!r->sec_coordinate_frame_len) {
		r->sec_coordinate_frame_len = payload_len + 3;
		memcpy(r->sec_coordinate_frame, frame, payload_len + 3);
	}
	r->touch_report_seen = true;
	r->touch_payload_len = payload_len;
	memcpy(r->touch_report_header, r->response_header, E3Q_HEADER_LEN);
	r->touch_frame_valid = true;
	r->sec_coordinate_parse_rc = e3q_parse_sec_coordinate_payload(
						&frame[2], payload_len, events,
						ARRAY_SIZE(events), &event_count);
	if (r->sec_coordinate_parse_rc)
		return false;
	r->sec_coordinate_record_count += event_count;

	if (!publish_input) {
		r->prearm_touch_report_count++;
		r->prearm_sec_coordinate_report_count++;
		return true;
	}
	r->armed_touch_report_count++;
	r->armed_sec_coordinate_report_count++;

	for (i = 0; i < event_count; i++) {
		struct e3q_sec_coordinate_event *event = &events[i];
		const u8 *raw = &frame[2 + i * E3Q_SEC_COORDINATE_EVENT_BYTES];
		u16 slot_bit = (u16)(1U << event->tracking_id);
		u16 mask_before = r->active_slot_mask;
		bool was_active = r->active_slot_mask & slot_bit;
		u8 decision = E3Q_C1_TRACE_NONE;

		r->last_slot = event->tracking_id;
		r->last_classification = event->touch_type;
		r->last_x = event->x;
		r->last_y = event->y;
		if (event->action == E3Q_SEC_COORD_ACTION_NONE) {
			r->sec_coordinate_ignored_count++;
			e3q_trace_c1_event(probe, raw, event, i,
					   r->armed_sec_coordinate_report_count,
					   mask_before, r->active_slot_mask, decision);
			continue;
		}
		if (!e3q_sec_touch_type_supported(event->touch_type)) {
			r->sec_coordinate_ignored_count++;
			decision = E3Q_C1_TRACE_UNSUPPORTED_TYPE;
			e3q_trace_c1_event(probe, raw, event, i,
					   r->armed_sec_coordinate_report_count,
					   mask_before, r->active_slot_mask, decision);
			continue;
		}

		input_mt_slot(probe->input, event->tracking_id);
		if (event->action == E3Q_SEC_COORD_ACTION_PRESS ||
		    event->action == E3Q_SEC_COORD_ACTION_MOVE) {
			if (!was_active) {
				r->active_slot_mask |= slot_bit;
				r->sec_coordinate_contact_count++;
				contact_transition = true;
			}
			r->active_x[event->tracking_id] = event->x;
			r->active_y[event->tracking_id] = event->y;
			input_changed = true;
			decision = E3Q_C1_TRACE_CONTACT_ACCEPTED;
		} else if (event->action == E3Q_SEC_COORD_ACTION_RELEASE) {
			if (!was_active) {
				r->sec_coordinate_ignored_count++;
				decision = E3Q_C1_TRACE_RELEASE_INACTIVE;
				e3q_trace_c1_event(probe, raw, event, i,
						   r->armed_sec_coordinate_report_count,
						   mask_before, r->active_slot_mask, decision);
				continue;
			}
			r->active_slot_mask &= ~slot_bit;
			released_slot_mask |= slot_bit;
			r->sec_coordinate_release_count++;
			released_active_contact = true;
			input_changed = true;
			decision = E3Q_C1_TRACE_RELEASE_ACCEPTED;
		}
			e3q_trace_c1_event(probe, raw, event, i,
				   r->armed_sec_coordinate_report_count,
				   mask_before, r->active_slot_mask, decision);
	}

	if (input_changed) {
		/* C1 records are deltas, unlike generic 0x11 object snapshots.
		 * Re-emit retained active slots before sync_frame so DROP_UNUSED
		 * preserves contacts that were not updated in this C1 packet.
		 */
		for (slot = 0; slot < E3Q_SEC_COORDINATE_MAX_EVENTS; slot++) {
			u16 slot_bit = (u16)(1U << slot);

			if (r->active_slot_mask & slot_bit) {
				input_mt_slot(probe->input, slot);
				input_mt_report_slot_state(probe->input,
							   MT_TOOL_FINGER, true);
				input_report_abs(probe->input,
						 ABS_MT_POSITION_X, r->active_x[slot]);
				input_report_abs(probe->input,
						 ABS_MT_POSITION_Y, r->active_y[slot]);
			} else if (released_slot_mask & slot_bit) {
				input_mt_slot(probe->input, slot);
				input_mt_report_slot_state(probe->input,
							   MT_TOOL_FINGER, false);
			}
		}
		input_mt_sync_frame(probe->input);
		input_sync(probe->input);
		r->input_frame_count++;
	}
	if (contact_transition)
		r->active_report_count++;
	if (contact_transition && !r->first_contact_frame_len) {
		r->first_contact_frame_len = payload_len + 3;
		memcpy(r->first_contact_frame, frame, payload_len + 3);
	}
	if (released_active_contact && !r->active_slot_mask) {
		r->zero_contact_report_count++;
		r->touch_release_seen = true;
		if (!r->first_release_frame_len) {
			r->first_release_frame_len = payload_len + 3;
			memcpy(r->first_release_frame, frame, payload_len + 3);
		}
	}
	return true;
}

static bool e3q_wait_report_ack(struct e3q_s3916_report_config *probe,
			       struct e3q_report_config_result *r,
			       bool enable)
{
	u8 tx[E3Q_HEADER_LEN];
	u8 *last_header = enable ? r->enable_response_header :
		r->disable_response_header;
	int *spi_rc = enable ? &r->enable_header_spi_rc :
		&r->disable_header_spi_rc;
	u32 *poll_count = enable ? &r->enable_poll_count :
		&r->disable_poll_count;
	unsigned long deadline = jiffies +
		msecs_to_jiffies(E3Q_RESPONSE_TIMEOUT_MS);

	memset(tx, 0xff, sizeof(tx));
	*spi_rc = -EINPROGRESS;
	while (time_before(jiffies, deadline)) {
		msleep(E3Q_RESPONSE_POLL_MS);
		if (enable && READ_ONCE(probe->stop_requested))
			return false;
		(*poll_count)++;
		*spi_rc = e3q_exchange(probe->spi, tx, last_header,
				      E3Q_HEADER_LEN);
		if (*spi_rc)
			return false;
		memcpy(r->response_header, last_header, E3Q_HEADER_LEN);
		if (last_header[0] != E3Q_TCM_MARKER)
			return false;
		if (last_header[1] == E3Q_STATUS_IDLE &&
		    last_header[2] == 0 && last_header[3] == 0)
			continue;
		if (last_header[1] == E3Q_REPORT_SEC_STATUS_EVENT) {
			if (!e3q_drain_status_event(probe, r))
				return false;
			continue;
		}
		if (last_header[1] == E3Q_REPORT_SEC_COORDINATE_EVENT) {
			if (!e3q_drain_sec_coordinate_report(probe, r, false))
				return false;
			continue;
		}
		if (last_header[1] == E3Q_REPORT_TOUCH) {
			if (!e3q_drain_touch_report(probe, r, false))
				return false;
			continue;
		}
		if (last_header[1] == E3Q_STATUS_OK &&
		    last_header[2] == 0 && last_header[3] == 0)
			return true;
		return false;
	}
	return false;
}

static bool e3q_listen_for_touch(struct e3q_s3916_report_config *probe,
				struct e3q_report_config_result *r)
{
	u8 tx[E3Q_HEADER_LEN];

	memset(tx, 0xff, sizeof(tx));
	r->response_header_spi_rc = -EINPROGRESS;
	while (!READ_ONCE(probe->stop_requested)) {
		usleep_range(1000, 1500);
		if (READ_ONCE(probe->stop_requested))
			break;
		r->touch_poll_count++;
		r->response_header_spi_rc = e3q_exchange(probe->spi, tx,
							 r->response_header,
							 E3Q_HEADER_LEN);
		if (r->response_header_spi_rc)
			return false;
		if (r->response_header[0] != E3Q_TCM_MARKER)
			return false;
		if (r->response_header[1] == E3Q_STATUS_IDLE &&
		    r->response_header[2] == 0 && r->response_header[3] == 0)
			continue;
		if (r->response_header[1] == E3Q_REPORT_SEC_STATUS_EVENT) {
			if (!e3q_drain_status_event(probe, r))
				return false;
			continue;
		}
		if (r->response_header[1] == E3Q_REPORT_SEC_COORDINATE_EVENT) {
			if (!e3q_drain_sec_coordinate_report(probe, r, true))
				return false;
			continue;
		}
		if (r->response_header[1] == E3Q_REPORT_TOUCH) {
			/* R7F5 qualifies the Samsung C1 path specifically; keep the
			 * generic 0x11 frame drained but do not map it to input.
			 */
			if (!e3q_drain_touch_report(probe, r, false))
				return false;
			continue;
		}
		/* A zero-length STATUS_OK is a valid empty response, not a report. */
		if (r->response_header[1] == E3Q_STATUS_OK &&
		    r->response_header[2] == 0 && r->response_header[3] == 0) {
			r->empty_status_ok_count++;
			continue;
		}
		return false;
	}
	r->touch_window_complete = true;
	r->stop_requested = READ_ONCE(probe->stop_requested);
	return true;
}

static bool e3q_report_config_matches(const struct e3q_report_config_result *r)
{
	static const u8 expected_prefix[] = {
		0x0f, 0x01, 0x04, 0x01, 0x06, 0x04, 0x07, 0x04,
		0x08, 0x0c, 0x09, 0x0c, 0x0a, 0x08, 0x0b, 0x08,
		0x0c, 0x08, 0x0d, 0x10, 0x0e, 0x10, 0x03, 0x00,
	};
	unsigned int i;

	if (!r->report_frame_valid ||
	    r->report_payload_len != E3Q_MAX_REPORT_CONFIG_LEN ||
	    r->report_frame[0] != E3Q_TCM_MARKER ||
	    r->report_frame[1] != E3Q_STATUS_CONTINUED_READ ||
	    r->report_frame[E3Q_REPORT_CONFIG_FRAME_MAX - 1] != 0x5a ||
	    memcmp(&r->report_frame[2], expected_prefix,
		   sizeof(expected_prefix)))
		return false;
	for (i = sizeof(expected_prefix); i < E3Q_MAX_REPORT_CONFIG_LEN; i++) {
		if (r->report_frame[i + 2] != 0)
			return false;
	}
	return true;
}

static void e3q_run_query(struct e3q_s3916_report_config *probe,
			  struct e3q_report_config_result *r)
{
	static const u8 expected_identify_header[E3Q_HEADER_LEN] = {
		E3Q_TCM_MARKER, E3Q_REPORT_IDENTIFY, 0x18, 0x00,
	};
	static const u8 expected_identify_frame[E3Q_IDENTIFY_FRAME_LEN - 1] = {
		0xa5, 0x03, 0x01, 0x01,
		0x53, 0x33, 0x39, 0x31, 0x36, 0x54, 0x41, 0x31,
		0x41, 0x30, 0x3a, 0x10, 0x1e, 0x00, 0x00, 0x00,
		0x5b, 0xb9, 0x46, 0x00, 0x00, 0x04,
	};
	u8 header_tx[E3Q_HEADER_LEN];
	u8 identify_tx[E3Q_IDENTIFY_FRAME_LEN];
	u8 command_rx[3];
	u8 response_tx[E3Q_HEADER_LEN];
	u8 report_tx[E3Q_REPORT_CONFIG_FRAME_MAX];
	unsigned long deadline;
	bool io_enabled = false;
	bool avdd_enabled = false;
	unsigned int i;

	e3q_set_phase(probe, E3Q_PHASE_PREPARING);
	memset(r, 0, sizeof(*r));
	r->io_enable_rc = -EINPROGRESS;
	r->avdd_enable_rc = -EINPROGRESS;
	r->identify_header_spi_rc = -EINPROGRESS;
	r->identify_frame_spi_rc = -EINPROGRESS;
	r->command_spi_rc = -EINPROGRESS;
	r->response_header_spi_rc = -EINPROGRESS;
	r->report_frame_spi_rc = -EINPROGRESS;
	r->enable_command_spi_rc = -EINPROGRESS;
	r->enable_header_spi_rc = -EINPROGRESS;
	r->touch_frame_spi_rc = -EINPROGRESS;
	r->disable_command_spi_rc = -EINPROGRESS;
	r->disable_header_spi_rc = -EINPROGRESS;
	r->avdd_disable_rc = -EINPROGRESS;
	r->io_disable_rc = -EINPROGRESS;
	if (READ_ONCE(probe->stop_requested))
		goto power_down;
	memset(header_tx, 0xff, sizeof(header_tx));
	memset(identify_tx, 0xff, sizeof(identify_tx));
	memset(response_tx, 0xff, sizeof(response_tx));
	memset(report_tx, 0xff, sizeof(report_tx));
	r->command[0] = E3Q_CMD_GET_TOUCH_REPORT_CONFIG;
	r->command[1] = 0;
	r->command[2] = 0;
	r->enable_command[0] = E3Q_CMD_ENABLE_REPORT;
	r->enable_command[1] = 1;
	r->enable_command[2] = 0;
	r->enable_command[3] = E3Q_REPORT_TOUCH;
	r->disable_command[0] = E3Q_CMD_DISABLE_REPORT;
	r->disable_command[1] = 1;
	r->disable_command[2] = 0;
	r->disable_command[3] = E3Q_REPORT_TOUCH;

	r->io_enable_rc = regulator_enable(probe->io);
	if (r->io_enable_rc)
		goto power_down;
	io_enabled = true;
	msleep(1);
	if (READ_ONCE(probe->stop_requested))
		goto power_down;

	r->avdd_enable_rc = regulator_enable(probe->avdd);
	if (r->avdd_enable_rc)
		goto power_down;
	avdd_enabled = true;
	msleep(100);
	if (READ_ONCE(probe->stop_requested))
		goto power_down;

	r->identify_header_spi_rc = e3q_exchange(probe->spi, header_tx,
						 r->identify_header,
						 sizeof(r->identify_header));
	if (r->identify_header_spi_rc)
		goto power_down;
	r->identify_header_valid = r->identify_header[0] == E3Q_TCM_MARKER;
	r->identify_header_match = r->identify_header_valid &&
		!memcmp(r->identify_header, expected_identify_header,
			sizeof(expected_identify_header));
	if (!r->identify_header_match)
		goto power_down;

	/* TouchCom-v1 continued-read turnaround, as in the qualified R7E path. */
	usleep_range(100, 100);
	r->identify_frame_attempted = true;
	r->identify_frame_spi_rc = e3q_exchange(probe->spi, identify_tx,
						 r->identify_frame,
						 sizeof(r->identify_frame));
	if (r->identify_frame_spi_rc)
		goto power_down;
	r->identify_frame_valid =
		!memcmp(r->identify_frame, expected_identify_frame,
			sizeof(expected_identify_frame));
	if (!r->identify_frame_valid)
		goto power_down;

	/* Read the exact current format before touching report state. */
	r->command_attempted = true;
	r->command_spi_rc = e3q_exchange(probe->spi, r->command, command_rx,
					 sizeof(r->command));
	if (r->command_spi_rc)
		goto power_down;

	deadline = jiffies + msecs_to_jiffies(E3Q_RESPONSE_TIMEOUT_MS);
	for (i = 0; time_before(jiffies, deadline); i++) {
		u16 response_len;

		if (READ_ONCE(probe->stop_requested))
			goto power_down;
		msleep(E3Q_RESPONSE_POLL_MS);
		r->poll_count++;
		r->response_header_spi_rc = e3q_exchange(probe->spi, response_tx,
							 r->response_header,
							 sizeof(r->response_header));
		if (r->response_header_spi_rc)
			goto power_down;
		r->response_header_valid =
			r->response_header[0] == E3Q_TCM_MARKER;
		if (!r->response_header_valid)
			goto power_down;

		if (r->response_header[1] == E3Q_STATUS_IDLE &&
		    r->response_header[2] == 0x00 &&
		    r->response_header[3] == 0x00)
			continue;

		if (r->response_header[1] == E3Q_REPORT_SEC_STATUS_EVENT) {
			if (!e3q_drain_status_event(probe, r))
				goto power_down;
			continue;
		}

		response_len = r->response_header[2] |
			((u16)r->response_header[3] << 8);
		r->report_payload_len = response_len;
		r->response_header_match =
			r->response_header[1] == E3Q_STATUS_OK &&
			response_len > 0 &&
			response_len <= E3Q_MAX_REPORT_CONFIG_LEN;
		if (!r->response_header_match)
			goto power_down;

		usleep_range(100, 100);
		r->report_frame_attempted = true;
		r->report_frame_spi_rc = e3q_exchange(probe->spi, report_tx,
						      r->report_frame,
						      response_len + 3);
		if (r->report_frame_spi_rc)
			goto power_down;
		r->report_frame_valid =
			r->report_frame[0] == E3Q_TCM_MARKER &&
			r->report_frame[1] == E3Q_STATUS_CONTINUED_READ;
		if (!r->report_frame_valid)
			goto power_down;
		r->report_config_exact = e3q_report_config_matches(r);
		if (!r->report_config_exact)
			goto power_down;
		break;
	}
	if (!r->report_config_exact)
		goto power_down;
	if (READ_ONCE(probe->stop_requested))
		goto power_down;

	/* Volatile only: enable the source-defined generic touch report 0x11. */
	r->enable_command_attempted = true;
	r->enable_may_have_reached_device = true;
	r->enable_command_spi_rc = e3q_exchange(probe->spi,
						 r->enable_command, command_rx,
						 sizeof(r->enable_command));
	if (r->enable_command_spi_rc)
		goto power_down;
	if (!e3q_wait_report_ack(probe, r, true))
		goto power_down;
	r->enable_ack = true;
	e3q_set_phase(probe, E3Q_PHASE_ARMED);
	if (!e3q_listen_for_touch(probe, r))
		goto power_down;
	r->touch_window_complete = true;

power_down:
	e3q_set_phase(probe, E3Q_PHASE_CLEANUP);
	r->stop_requested = READ_ONCE(probe->stop_requested);
	probe->trace.pre_cleanup_slot_mask = r->active_slot_mask;
	if (r->active_slot_mask) {
		/* Release every live slot at the requested stop/error boundary. */
		for (i = 0; i < E3Q_SEC_COORDINATE_MAX_EVENTS; i++) {
			u16 slot_bit = (u16)(1U << i);

			if (!(r->active_slot_mask & slot_bit))
				continue;
			input_mt_slot(probe->input, i);
			input_mt_report_slot_state(probe->input,
						   MT_TOOL_FINGER, false);
		}
		input_mt_sync_frame(probe->input);
		input_sync(probe->input);
		r->cleanup_release_sent = true;
		r->input_frame_count++;
		r->active_slot_mask = 0;
	}
	if (r->enable_may_have_reached_device) {
		/* Attempt one bounded disable even after an ambiguous ENABLE result. */
		r->disable_command_attempted = true;
		r->disable_command_spi_rc = e3q_exchange(probe->spi,
						  r->disable_command, command_rx,
						  sizeof(r->disable_command));
		if (!r->disable_command_spi_rc &&
		    e3q_wait_report_ack(probe, r, false))
			r->disable_ack = true;
	}
	if (avdd_enabled) {
		r->avdd_disable_rc = regulator_disable(probe->avdd);
		msleep(4);
	}
	if (io_enabled)
		r->io_disable_rc = regulator_disable(probe->io);
}

static int e3q_retryable_spi_error(const struct e3q_report_config_result *r)
{
	const int spi_rc[] = {
		r->identify_header_spi_rc,
		r->identify_frame_spi_rc,
		r->command_spi_rc,
		r->response_header_spi_rc,
		r->report_frame_spi_rc,
		r->enable_command_spi_rc,
		r->enable_header_spi_rc,
		r->touch_frame_spi_rc,
		r->disable_command_spi_rc,
		r->disable_header_spi_rc,
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(spi_rc); i++)
		if (spi_rc[i] == -ETIMEDOUT || spi_rc[i] == -EIO)
			return spi_rc[i];

	return 0;
}

static unsigned int e3q_recovery_delay_ms(u32 attempt)
{
	unsigned int delay = E3Q_RECOVERY_INITIAL_DELAY_MS;

	while (attempt > 1 && delay < E3Q_RECOVERY_MAX_DELAY_MS) {
		if (delay > E3Q_RECOVERY_MAX_DELAY_MS / 2)
			return E3Q_RECOVERY_MAX_DELAY_MS;
		delay *= 2;
		attempt--;
	}

	return min_t(unsigned int, delay, E3Q_RECOVERY_MAX_DELAY_MS);
}

static bool e3q_wait_recovery_delay(struct e3q_s3916_report_config *probe,
				    unsigned int delay_ms)
{
	while (delay_ms && !READ_ONCE(probe->stop_requested)) {
		unsigned int slice = min_t(unsigned int, delay_ms,
					   E3Q_RECOVERY_SLEEP_SLICE_MS);

		msleep(slice);
		delay_ms -= slice;
	}

	return READ_ONCE(probe->stop_requested);
}

static void e3q_query_work(struct work_struct *work)
{
	struct e3q_s3916_report_config *probe =
		container_of(work, struct e3q_s3916_report_config, work);
	struct e3q_report_config_result result;
	unsigned int recovery_delay;
	u32 recovery_streak;
	int retry_rc;

	mutex_lock(&probe->lock);
	probe->state = E3Q_QUERY_RUNNING;
	mutex_unlock(&probe->lock);

	for (;;) {
		e3q_run_query(probe, &result);
		if (result.touch_window_complete || result.stop_requested ||
		    READ_ONCE(probe->stop_requested))
			break;

		retry_rc = e3q_retryable_spi_error(&result);
		if (!retry_rc)
			break;

		/* Cleanup has already attempted report-disable and turned both
		 * panel rails off. Re-identify and reconfigure after a cool-down;
		 * never spin against a stuck GENI/GPI DMA channel.
		 */
		mutex_lock(&probe->lock);
		probe->result = result;
		probe->recovery_attempts++;
		probe->recovery_streak++;
		probe->last_recovery_spi_rc = retry_rc;
		probe->recovery_pending = true;
		probe->phase = E3Q_PHASE_RECOVERING;
		recovery_streak = probe->recovery_streak;
		mutex_unlock(&probe->lock);

		recovery_delay = e3q_recovery_delay_ms(recovery_streak);
		dev_warn_ratelimited(&probe->spi->dev,
			"SPI transport error %d; power-cycling S3916 before retry %u in %u ms\n",
			retry_rc, recovery_streak, recovery_delay);
		if (e3q_wait_recovery_delay(probe, recovery_delay))
			break;
	}

	mutex_lock(&probe->lock);
	probe->result = result;
	probe->state = E3Q_QUERY_DONE;
	probe->phase = E3Q_PHASE_DONE;
	mutex_unlock(&probe->lock);
}

static ssize_t e3q_status_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct e3q_s3916_report_config *probe = dev_get_drvdata(dev);
	struct e3q_report_config_result *r = &probe->result;
	struct e3q_status_hex *hex;
	ssize_t len;
	unsigned int report_wire_len;
	unsigned int touch_wire_len;

	hex = kzalloc_obj(*hex, GFP_KERNEL);
	if (!hex)
		return -ENOMEM;

	mutex_lock(&probe->lock);
	report_wire_len = r->report_frame_attempted ?
		r->report_payload_len + 3 : 0;
	touch_wire_len = r->touch_report_seen ? r->touch_payload_len + 3 : 0;
	e3q_format_hex(r->first_contact_frame, r->first_contact_frame_len,
		       hex->first_contact_frame);
	e3q_format_hex(r->first_release_frame, r->first_release_frame_len,
		       hex->first_release_frame);
	e3q_format_hex(r->identify_header, sizeof(r->identify_header),
		       hex->identify_header);
	e3q_format_hex(r->identify_frame, sizeof(r->identify_frame),
		       hex->identify_frame);
	e3q_format_hex(r->response_header, sizeof(r->response_header),
		       hex->response_header);
	e3q_format_hex(r->report_frame, report_wire_len, hex->report_frame);
	if (r->sec_coordinate_frame_len)
		e3q_format_hex(r->sec_coordinate_frame,
			       r->sec_coordinate_frame_len, hex->touch_frame);
	else
		e3q_format_hex(r->touch_frame, touch_wire_len, hex->touch_frame);
	e3q_format_hex(r->enable_command, sizeof(r->enable_command),
		       hex->enable_command);
	e3q_format_hex(r->enable_response_header,
		       sizeof(r->enable_response_header),
		       hex->enable_response_header);
	e3q_format_hex(r->touch_report_header,
		       sizeof(r->touch_report_header), hex->touch_report_header);
	e3q_format_hex(r->disable_command, sizeof(r->disable_command),
		       hex->disable_command);
	e3q_format_hex(r->disable_response_header,
		       sizeof(r->disable_response_header),
		       hex->disable_response_header);
	e3q_format_hex(&r->status_event_headers[0][0],
		       sizeof(r->status_event_headers), hex->event_headers);
	e3q_format_hex(&r->status_event_frames[0][0],
		       sizeof(r->status_event_frames), hex->event_frames);

	len = sysfs_emit(buf,
		"state=%s phase=%s stop_requested=%u recovery_attempts=%u "
		"recovery_successes=%u recovery_streak=%u last_recovery_spi_rc=%d "
		"io_enable_rc=%d avdd_enable_rc=%d "
		"identify_header_spi_rc=%d identify_header_valid=%u "
		"identify_header_match=%u identify_header=%s "
		"identify_frame_attempted=%u identify_frame_spi_rc=%d "
		"identify_frame_valid=%u identify_frame=%s "
		"command_attempted=%u command_spi_rc=%d command=%02x%02x%02x "
		"response_header_spi_rc=%d response_header_valid=%u "
		"response_header_match=%u response_header=%s poll_count=%u "
		"report_payload_len=%u report_frame_attempted=%u "
		"report_frame_spi_rc=%d report_frame_valid=%u report_frame=%s "
		"report_config_exact=%u enable_command_attempted=%u "
		"enable_command_spi_rc=%d enable_poll_count=%u enable_ack=%u "
		"enable_response_header_spi_rc=%d enable_response_header=%s "
		"touch_report_header=%s "
		"touch_window_limit_ms=NONE max_touch_reports=NONE "
		"touch_window_complete=%u touch_stop_requested=%u touch_poll_count=%u "
		"empty_status_ok_count=%u "
		"sec_coordinate_header_count=%u sec_coordinate_report_count=%u "
		"prearm_sec_coordinate_report_count=%u "
		"armed_sec_coordinate_report_count=%u "
		"sec_coordinate_record_count=%u sec_coordinate_contact_count=%u "
		"sec_coordinate_release_count=%u sec_coordinate_ignored_count=%u "
		"sec_coordinate_overflow=%u sec_coordinate_parse_rc=%d "
		"sec_coordinate_frame_len=%u "
		"active_slot_mask=%x "
		"touch_report_count=%u prearm_touch_report_count=%u "
		"armed_touch_report_count=%u active_report_count=%u "
		"zero_contact_report_count=%u input_frame_count=%u "
		"touch_release_seen=%u cleanup_release_sent=%u "
		"touch_report_seen=%u touch_payload_len=%u touch_frame_spi_rc=%d "
		"touch_frame_valid=%u touch_frame=%s "
		"first_contact_frame_len=%u first_contact_frame=%s "
		"first_release_frame_len=%u first_release_frame=%s "
		"last_slot=%u last_classification=%u last_x=%u last_y=%u "
		"enable_may_have_reached_device=%u "
		"disable_command_attempted=%u disable_command_spi_rc=%d "
		"disable_poll_count=%u disable_ack=%u "
		"disable_response_header_spi_rc=%d disable_response_header=%s "
		"status_event_count=%u status_event_drained_count=%u "
		"status_event_history_truncated=%u status_event_history_capacity=8 status_event_headers=%s "
		"status_event_frames=%s avdd_disable_rc=%d io_disable_rc=%d\n",
		e3q_state_name(probe->state), e3q_phase_name(probe->phase),
		READ_ONCE(probe->stop_requested),
		probe->recovery_attempts, probe->recovery_successes,
		probe->recovery_streak, probe->last_recovery_spi_rc,
		r->io_enable_rc, r->avdd_enable_rc,
		r->identify_header_spi_rc, r->identify_header_valid,
		r->identify_header_match, hex->identify_header,
		r->identify_frame_attempted, r->identify_frame_spi_rc,
		r->identify_frame_valid, hex->identify_frame,
		r->command_attempted, r->command_spi_rc,
		r->command[0], r->command[1], r->command[2],
		r->response_header_spi_rc, r->response_header_valid,
		r->response_header_match, hex->response_header, r->poll_count,
		r->report_payload_len, r->report_frame_attempted,
		r->report_frame_spi_rc, r->report_frame_valid, hex->report_frame,
		r->report_config_exact, r->enable_command_attempted,
		r->enable_command_spi_rc, r->enable_poll_count, r->enable_ack,
		r->enable_header_spi_rc, hex->enable_response_header,
		hex->touch_report_header,
		r->touch_window_complete, r->stop_requested, r->touch_poll_count,
		r->empty_status_ok_count,
		r->sec_coordinate_header_count, r->sec_coordinate_report_count,
		r->prearm_sec_coordinate_report_count,
		r->armed_sec_coordinate_report_count,
		r->sec_coordinate_record_count,
		r->sec_coordinate_contact_count,
		r->sec_coordinate_release_count,
		r->sec_coordinate_ignored_count,
		r->sec_coordinate_overflow, r->sec_coordinate_parse_rc,
		r->sec_coordinate_frame_len,
		r->active_slot_mask,
		r->touch_report_count, r->prearm_touch_report_count,
		r->armed_touch_report_count, r->active_report_count,
		r->zero_contact_report_count, r->input_frame_count,
		r->touch_release_seen, r->cleanup_release_sent,
		r->touch_report_seen, r->touch_payload_len,
		r->touch_frame_spi_rc, r->touch_frame_valid, hex->touch_frame,
		r->first_contact_frame_len, hex->first_contact_frame,
		r->first_release_frame_len, hex->first_release_frame,
		r->last_slot, r->last_classification, r->last_x, r->last_y,
		r->enable_may_have_reached_device,
		r->disable_command_attempted, r->disable_command_spi_rc,
		r->disable_poll_count, r->disable_ack,
		r->disable_header_spi_rc, hex->disable_response_header,
		r->status_event_count, r->status_event_drained_count,
		r->status_event_history_truncated, hex->event_headers, hex->event_frames,
		r->avdd_disable_rc, r->io_disable_rc);
	mutex_unlock(&probe->lock);
	kfree(hex);

	return len;
}

static ssize_t e3q_c1_trace_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct e3q_s3916_report_config *probe = dev_get_drvdata(dev);
	struct e3q_c1_trace_state *r = &probe->trace;
	unsigned int count;
	unsigned int first;
	unsigned int i;
	ssize_t len;

	mutex_lock(&probe->lock);
	if (probe->state != E3Q_QUERY_DONE) {
		mutex_unlock(&probe->lock);
		return -EAGAIN;
	}
	count = r->total;
	if (count > E3Q_C1_TRACE_CAPACITY)
		count = E3Q_C1_TRACE_CAPACITY;
	first = r->total > E3Q_C1_TRACE_CAPACITY ?
		r->total % E3Q_C1_TRACE_CAPACITY : 0;
	len = sysfs_emit(buf,
		"records=%u retained=%u capacity=%u pre_cleanup_slot_mask=%03x "
		"decision:0=none,1=unsupported_type,2=contact,3=release,4=inactive_release\n",
		r->total, count, E3Q_C1_TRACE_CAPACITY,
		r->pre_cleanup_slot_mask);
	for (i = 0; i < count && len < PAGE_SIZE; i++) {
		unsigned int index = (first + i) % E3Q_C1_TRACE_CAPACITY;
		char raw_hex[2 * E3Q_SEC_COORDINATE_EVENT_BYTES + 1];

		e3q_format_hex(r->records[index].raw,
			       E3Q_SEC_COORDINATE_EVENT_BYTES, raw_hex);
		len += sysfs_emit_at(buf, len,
			"seq=%u report=%u idx=%u tid=%u event=%u action=%u type=%u "
			"xy=%u,%u mask=%03x>%03x decision=%u raw=%s\n",
			r->records[index].seq, r->records[index].report,
			r->records[index].event_index,
			r->records[index].tracking_id,
			r->records[index].event_id,
			r->records[index].action,
			r->records[index].touch_type,
			r->records[index].x, r->records[index].y,
			r->records[index].mask_before,
			r->records[index].mask_after,
			r->records[index].decision, raw_hex);
	}
	mutex_unlock(&probe->lock);
	return len;
}

static ssize_t e3q_c1_slots_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct e3q_s3916_report_config *probe = dev_get_drvdata(dev);
	struct e3q_c1_trace_state *r = &probe->trace;
	ssize_t len;
	unsigned int slot;

	mutex_lock(&probe->lock);
	if (probe->state != E3Q_QUERY_DONE) {
		mutex_unlock(&probe->lock);
		return -EAGAIN;
	}
	len = sysfs_emit(buf,
		"pre_cleanup_slot_mask=%03x cleanup_release_sent=%u "
		"decision:0=none,1=unsupported_type,2=contact,3=release,4=inactive_release\n",
		r->pre_cleanup_slot_mask, probe->result.cleanup_release_sent);
	for (slot = 0; slot < E3Q_SEC_COORDINATE_MAX_EVENTS &&
	     len < PAGE_SIZE; slot++) {
		char raw_hex[2 * E3Q_SEC_COORDINATE_EVENT_BYTES + 1];

		e3q_format_hex(r->slot_last_raw[slot],
			       E3Q_SEC_COORDINATE_EVENT_BYTES, raw_hex);
		len += sysfs_emit_at(buf, len,
			"slot=%u active_before_cleanup=%u press=%u move=%u release=%u none=%u ignored=%u "
			"last_seq=%u report=%u action=%u type=%u decision=%u xy=%u,%u "
			"mask=%03x>%03x raw=%s\n",
			slot, !!(r->pre_cleanup_slot_mask & (1U << slot)),
			r->slot_press_count[slot], r->slot_move_count[slot],
			r->slot_release_count[slot], r->slot_none_count[slot],
			r->slot_ignored_count[slot], r->slot_last_seq[slot],
			r->slot_last_report[slot], r->slot_last_action[slot],
			r->slot_last_type[slot], r->slot_last_decision[slot],
			r->slot_last_x[slot], r->slot_last_y[slot],
			r->slot_last_mask_before[slot],
			r->slot_last_mask_after[slot], raw_hex);
	}
	mutex_unlock(&probe->lock);
	return len;
}

static ssize_t e3q_trigger_store(struct device *dev,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct e3q_s3916_report_config *probe = dev_get_drvdata(dev);

	if (!sysfs_streq(buf, "1"))
		return -EINVAL;

	mutex_lock(&probe->lock);
	if (probe->state != E3Q_QUERY_IDLE) {
		mutex_unlock(&probe->lock);
		return -EALREADY;
	}
	probe->state = E3Q_QUERY_QUEUED;
	WRITE_ONCE(probe->stop_requested, false);
	mutex_unlock(&probe->lock);

	if (!schedule_work(&probe->work)) {
		mutex_lock(&probe->lock);
		probe->state = E3Q_QUERY_DONE;
		probe->phase = E3Q_PHASE_DONE;
		probe->result.command_spi_rc = -EBUSY;
		mutex_unlock(&probe->lock);
		return -EBUSY;
	}

	return count;
}

static ssize_t e3q_stop_store(struct device *dev,
			      struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct e3q_s3916_report_config *probe = dev_get_drvdata(dev);

	if (!sysfs_streq(buf, "1"))
		return -EINVAL;

	mutex_lock(&probe->lock);
	if (probe->state != E3Q_QUERY_QUEUED &&
	    probe->state != E3Q_QUERY_RUNNING) {
		mutex_unlock(&probe->lock);
		return -EALREADY;
	}
	WRITE_ONCE(probe->stop_requested, true);
	mutex_unlock(&probe->lock);

	/* The worker performs slot release, report disable, and rail shutdown. */
	return count;
}

static DEVICE_ATTR(e3q_status, 0444, e3q_status_show, NULL);
static DEVICE_ATTR(e3q_trigger, 0200, NULL, e3q_trigger_store);
static DEVICE_ATTR(e3q_stop, 0200, NULL, e3q_stop_store);
static DEVICE_ATTR(e3q_c1_trace, 0444, e3q_c1_trace_show, NULL);
static DEVICE_ATTR(e3q_c1_slots, 0444, e3q_c1_slots_show, NULL);

static struct attribute *e3q_attrs[] = {
	&dev_attr_e3q_status.attr,
	&dev_attr_e3q_trigger.attr,
	&dev_attr_e3q_stop.attr,
	&dev_attr_e3q_c1_trace.attr,
	&dev_attr_e3q_c1_slots.attr,
	NULL,
};

static const struct attribute_group e3q_attr_group = {
	.attrs = e3q_attrs,
};

static void e3q_cancel_work(void *data)
{
	struct e3q_s3916_report_config *probe = data;

	WRITE_ONCE(probe->stop_requested, true);
	cancel_work_sync(&probe->work);
}

static int e3q_s3916_report_config_probe(struct spi_device *spi)
{
	struct e3q_s3916_report_config *probe;
	int ret;

	if (spi->mode != SPI_MODE_0 || spi->bits_per_word != 8 ||
	    spi->max_speed_hz != E3Q_S3916_SPI_HZ)
		return dev_err_probe(&spi->dev, -EINVAL,
				     "unexpected mode/speed/word size\n");

	probe = devm_kzalloc(&spi->dev, sizeof(*probe), GFP_KERNEL);
	if (!probe)
		return -ENOMEM;
	probe->spi = spi;
	probe->io = devm_regulator_get(&spi->dev, "tsp_io_ldo");
	if (IS_ERR(probe->io))
		return dev_err_probe(&spi->dev, PTR_ERR(probe->io),
				     "failed to get tsp_io_ldo\n");
	probe->avdd = devm_regulator_get(&spi->dev, "tsp_avdd_ldo");
	if (IS_ERR(probe->avdd))
		return dev_err_probe(&spi->dev, PTR_ERR(probe->avdd),
				     "failed to get tsp_avdd_ldo\n");

	probe->input = devm_input_allocate_device(&spi->dev);
	if (!probe->input)
		return -ENOMEM;
	probe->input->name = "e3q-s3916-r7f1";
	probe->input->phys = dev_name(&spi->dev);
	probe->input->id.bustype = BUS_SPI;
	probe->input->id.version = 1;
	input_set_abs_params(probe->input, ABS_X, 0, 4095, 0, 0);
	input_set_abs_params(probe->input, ABS_Y, 0, 4095, 0, 0);
	input_set_abs_params(probe->input, ABS_MT_POSITION_X, 0, 4095, 0, 0);
	input_set_abs_params(probe->input, ABS_MT_POSITION_Y, 0, 4095, 0, 0);
	ret = input_mt_init_slots(probe->input, E3Q_TOUCH_MAX_OBJECTS,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return dev_err_probe(&spi->dev, ret,
				     "failed to initialize multitouch slots\n");
	ret = input_register_device(probe->input);
	if (ret)
		return dev_err_probe(&spi->dev, ret,
				     "failed to register Linux input device\n");

	probe->state = E3Q_QUERY_IDLE;
	probe->phase = E3Q_PHASE_IDLE;
	probe->result.io_enable_rc = -EINPROGRESS;
	probe->result.avdd_enable_rc = -EINPROGRESS;
	probe->result.sec_coordinate_parse_rc = -EINPROGRESS;
	probe->result.identify_header_spi_rc = -EINPROGRESS;
	probe->result.identify_frame_spi_rc = -EINPROGRESS;
	probe->result.command_spi_rc = -EINPROGRESS;
	probe->result.response_header_spi_rc = -EINPROGRESS;
	probe->result.report_frame_spi_rc = -EINPROGRESS;
	probe->result.avdd_disable_rc = -EINPROGRESS;
	probe->result.io_disable_rc = -EINPROGRESS;
	probe->last_recovery_spi_rc = -EINPROGRESS;
	mutex_init(&probe->lock);
	INIT_WORK(&probe->work, e3q_query_work);
	spi_set_drvdata(spi, probe);

	ret = devm_add_action_or_reset(&spi->dev, e3q_cancel_work, probe);
	if (ret)
		return dev_err_probe(&spi->dev, ret,
				     "failed to register work cleanup\n");
	/* Remove sysfs entry points before waiting for work during devres teardown. */
	ret = devm_device_add_group(&spi->dev, &e3q_attr_group);
	if (ret)
		return dev_err_probe(&spi->dev, ret,
		 "failed to create continuous-session controls\n");

	dev_info(&spi->dev,
		 "Linux direct MT input registered; user-stoppable report session armed, not run\n");
	return 0;
}

static const struct of_device_id e3q_s3916_report_config_of_match[] = {
	{ .compatible = "samsung,e3q-s3916-readonly-header-v1" },
	{}
};
MODULE_DEVICE_TABLE(of, e3q_s3916_report_config_of_match);

static struct spi_driver e3q_s3916_report_config_driver = {
	.driver = {
		.name = "e3q-s3916-report-input",
		.of_match_table = e3q_s3916_report_config_of_match,
	},
	.probe = e3q_s3916_report_config_probe,
};
module_spi_driver(e3q_s3916_report_config_driver);

MODULE_DESCRIPTION("Bounded S3916 TouchCom report-to-Linux-input proof");
MODULE_LICENSE("GPL");
