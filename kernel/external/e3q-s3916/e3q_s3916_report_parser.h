/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The SEC coordinate-field layout and bit/chunk extraction ordering below
 * are adaptations of Samsung's Synaptics e3q parser. See
 * docs/evidence/s3916-source-provenance-20261127.md for the pinned sources,
 * hashes, and the boundary between Samsung-derived parsing and project code.
 * Samsung's copyright below applies to the identified derived portions;
 * strict validation and the remaining driver integration are project work.
 *
 * Copyright (C) 2022 Samsung Electronics Co., Ltd.
 */
#ifndef E3Q_S3916_REPORT_PARSER_H
#define E3Q_S3916_REPORT_PARSER_H

#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/types.h>
#else
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#endif

#define E3Q_TOUCH_MAX_OBJECTS 10
#define E3Q_TOUCH_MAX_PAYLOAD 128
#define E3Q_TOUCH_OBJECT_BITS 88
#define E3Q_TOUCH_OBJECT_BYTES 11
#define E3Q_SEC_COORDINATE_EVENT_BYTES 16
#define E3Q_SEC_COORDINATE_MAX_EVENTS 10

#define E3Q_SEC_COORD_ACTION_NONE 0
#define E3Q_SEC_COORD_ACTION_PRESS 1
#define E3Q_SEC_COORD_ACTION_MOVE 2
#define E3Q_SEC_COORD_ACTION_RELEASE 3

#define E3Q_SEC_TOUCHTYPE_NORMAL 0
#define E3Q_SEC_TOUCHTYPE_GLOVE 3
#define E3Q_SEC_TOUCHTYPE_PALM 5
#define E3Q_SEC_TOUCHTYPE_WET 6

struct e3q_touch_object {
	u8 index;
	u8 classification;
	u16 x;
	u16 y;
	u8 z;
	u8 x_width;
	u8 y_width;
	u16 tx;
	u16 rx;
};

struct e3q_sec_coordinate_event {
	u8 event_id;
	u8 tracking_id;
	u8 action;
	u16 x;
	u16 y;
	u8 major;
	u8 minor;
	u8 z;
	u8 touch_type;
};

/* Decode Samsung's pinned sec_touch_event_data byte layout explicitly,
 * avoiding compiler-dependent C bitfield interpretation in the kernel
 * module. The field packing matches synaptics_ts_coord_parsing().
 */
static inline int e3q_parse_sec_coordinate_payload(
					const u8 *payload, unsigned int len,
					struct e3q_sec_coordinate_event *events,
					unsigned int event_capacity,
					unsigned int *event_count)
{
	bool seen[E3Q_SEC_COORDINATE_MAX_EVENTS] = { false };
	unsigned int count;
	unsigned int i;

	if (!payload || !events || !event_count || !len ||
	    len % E3Q_SEC_COORDINATE_EVENT_BYTES)
		return -EINVAL;
	count = len / E3Q_SEC_COORDINATE_EVENT_BYTES;
	if (count > E3Q_SEC_COORDINATE_MAX_EVENTS || count > event_capacity)
		return -E2BIG;

	for (i = 0; i < count; i++) {
		const u8 *record = payload + i * E3Q_SEC_COORDINATE_EVENT_BYTES;
		struct e3q_sec_coordinate_event *event = &events[i];

		event->event_id = record[0] & 0x03;
		event->tracking_id = (record[0] >> 2) & 0x0f;
		event->action = (record[0] >> 6) & 0x03;
		event->x = ((u16)record[1] << 4) | (record[3] >> 4);
		event->y = ((u16)record[2] << 4) | (record[3] & 0x0f);
		event->major = record[4];
		event->minor = record[5];
		event->z = record[6] & 0x3f;
		event->touch_type = ((record[6] >> 6) << 2) |
				    (record[7] >> 6);
		if (event->tracking_id >= E3Q_SEC_COORDINATE_MAX_EVENTS ||
		    event->action > E3Q_SEC_COORD_ACTION_RELEASE ||
		    event->x > 4095 || event->y > 4095 ||
		    seen[event->tracking_id])
			return -EINVAL;
		seen[event->tracking_id] = true;
	}

	*event_count = count;
	return 0;
}

/* Match Samsung synaptics_ts_get_touch_data() bit/chunk ordering exactly,
 * but reject truncated fields instead of substituting zero for missing bits.
 */
static inline int e3q_report_get_bits(const u8 *payload, unsigned int len,
				      unsigned int offset, unsigned int bits,
				      u32 *value)
{
	u32 output = 0;
	unsigned int bit_offset;
	unsigned int byte_offset;
	unsigned int remaining;
	unsigned int available;
	unsigned int take;
	u32 mask;

	if (!payload || !value || !bits || bits > 32)
		return -EINVAL;
	if (len > E3Q_TOUCH_MAX_PAYLOAD || offset > len * 8 ||
	    bits > len * 8 - offset)
		return -EMSGSIZE;

	remaining = bits;
	bit_offset = offset % 8;
	byte_offset = offset / 8;
	while (remaining) {
		available = 8 - bit_offset;
		take = available < remaining ? available : remaining;
		mask = 0xffU >> (8 - take);
		output |= ((payload[byte_offset] >> bit_offset) & mask)
			  << (bits - remaining);
		bit_offset = 0;
		byte_offset++;
		remaining -= take;
	}
	*value = output;
	return 0;
}

/* The already-guarded current report configuration is one button bit,
 * padding to the next byte, then active-object records in the exact order
 * documented by the pinned Samsung parser. */
static inline int e3q_parse_touch_payload(const u8 *payload,
					  unsigned int len,
					  struct e3q_touch_object *objects,
					  unsigned int object_capacity,
					  unsigned int *object_count)
{
	bool seen[E3Q_TOUCH_MAX_OBJECTS] = { false };
	unsigned int count;
	unsigned int offset = 8;
	unsigned int i;
	u32 value;
	int ret;

	if (!payload || !object_count || (len > 1 && !objects) || len < 1 ||
	    len > E3Q_TOUCH_MAX_PAYLOAD)
		return -EINVAL;
	if (payload[0] & 0x01)
		return -EOPNOTSUPP; /* AppInfo reports zero physical buttons. */
	if ((len - 1) % E3Q_TOUCH_OBJECT_BYTES)
		return -EMSGSIZE;
	count = (len - 1) / E3Q_TOUCH_OBJECT_BYTES;
	if (count > E3Q_TOUCH_MAX_OBJECTS || count > object_capacity)
		return -E2BIG;

	for (i = 0; i < count; i++) {
		struct e3q_touch_object *object = &objects[i];

#define E3Q_READ_FIELD(field, width) do { \
	ret = e3q_report_get_bits(payload, len, offset, width, &value); \
	if (ret) return ret; \
	object->field = value; \
	offset += width; \
} while (0)

		E3Q_READ_FIELD(index, 4);
		E3Q_READ_FIELD(classification, 4);
		E3Q_READ_FIELD(x, 12);
		E3Q_READ_FIELD(y, 12);
		E3Q_READ_FIELD(z, 8);
		E3Q_READ_FIELD(x_width, 8);
		E3Q_READ_FIELD(y_width, 8);
		E3Q_READ_FIELD(tx, 16);
		E3Q_READ_FIELD(rx, 16);
#undef E3Q_READ_FIELD

		if (object->index >= E3Q_TOUCH_MAX_OBJECTS || seen[object->index])
			return -EINVAL;
		seen[object->index] = true;
	}

	if (offset != len * 8)
		return -EMSGSIZE;
	*object_count = count;
	return 0;
}

#endif /* E3Q_S3916_REPORT_PARSER_H */
