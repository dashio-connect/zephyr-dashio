/*
 * Copyright (c) DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The storage manager's log: an append-only log of records on the DSM partition, on Zephyr's flash
 * circular buffer (FCB). Only the storage manager's thread calls it.
 *
 * A record is an FCB entry: slot (1) | ts (4, little-endian UTC seconds) | payload. The slot is
 * the line, track or log's place in the registry, so a log means something only for the registry
 * it was written for: its hash is the FCB's magic, and a log written for another registry is
 * erased when it's opened. A data record's payload is its value (never empty); a clear marker has
 * none; an ACK marker (DSM_LOG_SLOT_ACK) holds the position the server has everything up to.
 *
 * Records are in time order: one older than the newest is refused. When the partition is full, the
 * oldest sector goes; data the server hadn't acknowledged in it is reported lost.
 */

#ifndef DASHIO_DSM_LOG_H
#define DASHIO_DSM_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DSM_LOG_SLOT_ACK 0xFE /* An ACK marker */
#define DSM_LOG_SLOT_MAX 0xFD /* The highest slot a line, track or log can have */

/*
 * A place in the log: a sector's FCB ID and an entry's offset in it. As a cursor it's the last
 * record read; offset 0 is before the sector's first record. Positions compare by the sector's
 * age, as IDs wrap.
 */
struct dsm_log_pos {
	uint16_t id;
	uint16_t off;
};

struct dsm_log_record {
	struct dsm_log_pos pos;
	uint8_t slot;
	uint32_t ts;
	const uint8_t *payload; /* In the caller's buffer */
	size_t len;
};

/*
 * Open the log for a registry (its hash), erasing it if it was written for another. 0, or a
 * negative errno: -ENODEV without the partition, -EINVAL if it can't be divided into 2 to 256
 * sectors of whole erase pages up to 64 KB each, or a flash error.
 */
int dsm_log_open(uint32_t registry_hash);
bool dsm_log_is_open(uint32_t registry_hash);

/*
 * Append a record. -ETIME if ts is older than the newest record's (the clock went back); a clear
 * marker (len 0) or an ACK marker gets the newest record's time instead. *lost_ts, if not NULL,
 * is set to the oldest unacknowledged value's time if making room evicted any, else 0.
 */
int dsm_log_append(uint8_t slot, uint32_t ts, const uint8_t *payload, size_t len,
		   uint32_t *lost_ts);

/* The server has every record up to and including the cursor: an ACK marker. */
int dsm_log_ack(struct dsm_log_pos cursor, uint32_t ts);

/*
 * Read the record after the cursor (a cursor whose sector has gone starts at the oldest), into
 * buf. 1 with *rec filled in and the cursor moved to it; 0 at the end of the log; or a negative
 * errno.
 */
int dsm_log_read(struct dsm_log_pos *cursor, struct dsm_log_record *rec, uint8_t *buf, size_t size);

/* Where the server's acknowledgements reach: the cursor to start an upload from */
struct dsm_log_pos dsm_log_acked(void);

/*
 * The cursor at the start of the next sector after the cursor's, if that sector's first record is
 * at or before ts: everything before it is too. False at the log's newest sector.
 */
bool dsm_log_next_sector_by(struct dsm_log_pos cursor, uint32_t ts, struct dsm_log_pos *next);

/* Whether the cursor is at or past the newest data record (clear markers count as data) */
bool dsm_log_past_data(struct dsm_log_pos cursor);

/* The newest record's time; 0 for an empty log */
uint32_t dsm_log_newest_ts(void);

#endif /* DASHIO_DSM_LOG_H */
