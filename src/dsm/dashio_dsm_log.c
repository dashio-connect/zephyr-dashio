/*
 * Copyright (c) DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The storage manager's log on the FCB (dashio_dsm_log.h).
 *
 * The FCB writes a sector's header without erasing it first, except when it rotates the oldest
 * sector out; it expects the rest of the partition to be erased. Here the partition can hold
 * anything: the NVS ring of an earlier release, a log of another registry, a sector whose erase
 * a power cut stopped. So:
 * - Before each append, the record's space is checked to be erased. If it isn't, or the record
 *   doesn't fit, the next sector is erased if it needs to be (or, when the log is full, the
 *   oldest is rotated out) and the log moves on to it (fcb_append_to_scratch()).
 * - fcb_init() refuses a partition with another magic in any sector's header (-ENOMSG): a log of
 *   another registry, or what NVS left. Those sectors are erased, and it's opened again. When it
 *   opens empty, its first sector's header may have gone over something: that sector is checked.
 *
 * The log's sectors are groups of the flash's erase pages, so that a large partition (megabytes of
 * external flash) needs few of them: at most MAX_SECTORS, each at most 64 KB. A sector
 * with another magic needs only its first page erased for fcb_init(); the rest of it is erased
 * before the log moves into it.
 *
 * FCB sector IDs are 16 bits and wrap, so positions are compared by their sector's age, counted
 * from the oldest sector. The log's sectors are consecutive (wrapping at the partition's end), with
 * consecutive IDs, so a sector's ID follows from how far it is behind the active one.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/drivers/flash.h>
#include <zephyr/fs/fcb.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <dashio_storage_manager.h>
#include "dashio_dsm_log.h"

LOG_MODULE_REGISTER(dashio_dsm_log, CONFIG_DASHIO_LOG_LEVEL);

#define FORMAT_VERSION 1 /* Raise when the record format changes: it's in the magic */
#define HEADER_LEN     5 /* slot, ts */
#define ACK_LEN        4 /* An ACK marker's payload: the cursor's id and offset */

/*
 * The most sectors the log has: 256, or fewer for a smaller devicetree partition (one for each
 * erase block). A Partition Manager partition (NCS) isn't in the devicetree.
 */
#define PARTITION_NODE DT_NODELABEL(DSM_PARTITION_NODELABEL)
#if DT_NODE_HAS_PROP(PARTITION_NODE, reg)
#define ERASE_BLOCK DT_PROP_OR(PARTITION_MTD(DSM_PARTITION_NODELABEL), erase_block_size, 4096)
#define MAX_SECTORS MIN(DT_REG_SIZE(PARTITION_NODE) / ERASE_BLOCK, 256)
#else
#define MAX_SECTORS 256
#endif
#define MAX_SECTOR_SIZE 0x10000 /* Offsets in a sector are 16 bits */

/* The FCB's sector header, as fcb_sector_hdr_init() writes it (fcb_priv.h) */
struct fcb_header {
	uint32_t magic;
	uint8_t version;
	uint8_t pad;
	uint16_t id;
};

static struct flash_sector sectors[MAX_SECTORS];
static struct fcb fcb;
static bool is_open;
static uint32_t open_hash;

static struct dsm_log_pos ack;      /* The cursor the server has everything up to */
static struct dsm_log_pos data_end; /* The newest data record, if has_data */
static bool has_data;
static uint32_t newest_ts;

/* A record being written, padded to the write block; and flash being checked */
static uint8_t write_buf[ROUND_UP(HEADER_LEN + CONFIG_DASHIO_DSM_MAX_ENTRY_DATA, 16)];
static uint8_t check_buf[256];
static size_t page_size; /* The flash's erase page */

/* ─── Positions ────────────────────────────────────────────────── */

static size_t index_of(const struct flash_sector *s)
{
	return (size_t)(s - sectors);
}

static struct flash_sector *after(const struct flash_sector *s)
{
	return &sectors[(index_of(s) + 1) % fcb.f_sector_cnt];
}

static uint16_t id_of(const struct flash_sector *s)
{
	size_t behind = (index_of(fcb.f_active.fe_sector) + fcb.f_sector_cnt - index_of(s)) %
			fcb.f_sector_cnt;

	return (uint16_t)(fcb.f_active_id - behind);
}

static uint16_t age(uint16_t id)
{
	return (uint16_t)(id - id_of(fcb.f_oldest));
}

static bool in_log(uint16_t id)
{
	return age(id) <= age(fcb.f_active_id);
}

/* The sector of an ID in the log */
static struct flash_sector *sector_of(uint16_t id)
{
	uint16_t behind = (uint16_t)(fcb.f_active_id - id);

	return &sectors[(index_of(fcb.f_active.fe_sector) + fcb.f_sector_cnt - behind) %
			fcb.f_sector_cnt];
}

static int pos_cmp(struct dsm_log_pos a, struct dsm_log_pos b)
{
	if (age(a.id) != age(b.id)) {
		return (age(a.id) < age(b.id)) ? -1 : 1;
	}
	return (a.off < b.off) ? -1 : (a.off > b.off);
}

static struct dsm_log_pos log_start(void)
{
	return (struct dsm_log_pos){.id = id_of(fcb.f_oldest), .off = 0};
}

/* ─── Flash ───────────────────────────────────────────────────── */

static size_t aligned(size_t n)
{
	return (fcb.f_align <= 1) ? n : ROUND_UP(n, fcb.f_align);
}

/* An entry's size in flash: its length (1 or 2 bytes), data and CRC, each aligned */
static size_t entry_size(size_t len)
{
	return aligned((len < 0x80) ? 1 : 2) + aligned(len) + aligned(1);
}

/* Whether len bytes at off in a sector are erased; false on a read error too */
static bool is_erased(const struct flash_sector *s, uint32_t off, uint32_t len)
{
	while (len > 0) {
		size_t n = MIN(len, sizeof(check_buf));

		if (flash_area_read(fcb.fap, s->fs_off + off, check_buf, n) != 0) {
			return false;
		}
		for (size_t i = 0; i < n; i++) {
			if (check_buf[i] != fcb.f_erase_value) {
				return false;
			}
		}
		off += n;
		len -= n;
	}
	return true;
}

static int erase_sector(const struct flash_sector *s)
{
	int rc = flash_area_flatten(fcb.fap, s->fs_off, s->fs_size);

	if (rc != 0) {
		LOG_ERR("Erasing the sector at 0x%lx failed: %d", (long)s->fs_off, rc);
	}
	return rc;
}

/* The magic in a sector's header, as fcb_sector_hdr_init() writes it */
static uint32_t flash_magic(void)
{
	return fcb.f_magic ^ ~(fcb.f_erase_value * 0x01010101U);
}

/*
 * Erase the header page of each sector whose header has another magic, as fcb_init() refuses them:
 * a log of another registry or format, or what an earlier release's NVS left
 */
static int erase_foreign(void)
{
	const uint32_t erased = fcb.f_erase_value * 0x01010101U;
	int count = 0;

	for (size_t i = 0; i < fcb.f_sector_cnt; i++) {
		struct flash_sector *s = &sectors[i];
		uint32_t magic;
		int rc = flash_area_read(fcb.fap, s->fs_off, &magic, sizeof(magic));

		if (rc == 0 && magic != erased && magic != flash_magic()) {
			rc = flash_area_flatten(fcb.fap, s->fs_off, page_size);
			count++;
		}
		if (rc != 0) {
			LOG_ERR("Erasing the sector at 0x%lx failed: %d", (long)s->fs_off, rc);
		}
		if (rc != 0) {
			return rc;
		}
	}
	LOG_WRN("Erased the headers of %d sectors of stored data: written for other lines, tracks or "
		"logs, or by an earlier release",
		count);
	return 0;
}

/* An empty log: whether its sector is clean, not a header written over something */
static bool empty_log_ok(void)
{
	const struct flash_sector *s = fcb.f_active.fe_sector;
	uint32_t body = fcb.f_active.fe_elem_off;
	struct fcb_header h;

	if (flash_area_read(fcb.fap, s->fs_off, &h, sizeof(h)) != 0) {
		return false;
	}
	return h.magic == flash_magic() && h.version == FORMAT_VERSION &&
	       h.pad == fcb.f_erase_value && h.id == fcb.f_active_id &&
	       is_erased(s, body, s->fs_size - body);
}

/* ─── Records ─────────────────────────────────────────────────── */

/* Read the header (and payload, if buf) of the entry at loc */
static int read_entry(const struct fcb_entry *loc, struct dsm_log_record *rec, uint8_t *buf,
		      size_t size)
{
	uint8_t hdr[HEADER_LEN];
	size_t len = loc->fe_data_len;

	if (len < HEADER_LEN || (buf != NULL && len > size)) {
		return -EBADMSG;
	}
	if (buf == NULL) {
		buf = hdr;
		len = HEADER_LEN;
	}
	int rc = flash_area_read(fcb.fap, FCB_ENTRY_FA_DATA_OFF((*loc)), buf, len);

	if (rc != 0) {
		return rc;
	}
	rec->pos = (struct dsm_log_pos){.id = id_of(loc->fe_sector), .off = loc->fe_elem_off};
	rec->slot = buf[0];
	rec->ts = sys_get_le32(&buf[1]);
	rec->payload = &buf[HEADER_LEN];
	rec->len = loc->fe_data_len - HEADER_LEN;
	return 0;
}

/* Which of the newest ACK marker, data record and timestamp have been found */
struct newest {
	bool ack, data, ts;
};

/* The last ACK marker, data record and timestamp in a sector, each unless found already */
static void scan_sector(struct flash_sector *s, struct newest *found)
{
	struct fcb_entry loc = {.fe_sector = s};
	uint8_t buf[HEADER_LEN + ACK_LEN];
	struct newest here = {0};
	struct dsm_log_pos here_ack = {0};
	struct dsm_log_pos here_data = {0};
	uint32_t here_ts = 0;

	while (fcb_getnext(&fcb, &loc) == 0 && loc.fe_sector == s) {
		struct dsm_log_record rec;
		bool is_ack = loc.fe_data_len == sizeof(buf);
		int rc = read_entry(&loc, &rec, is_ack ? buf : NULL, sizeof(buf));

		if (rc != 0) {
			continue;
		}
		here.ts = true;
		here_ts = rec.ts;
		if (rec.slot == DSM_LOG_SLOT_ACK && rec.len == ACK_LEN) {
			here.ack = true;
			here_ack.id = sys_get_le16(&rec.payload[0]);
			here_ack.off = sys_get_le16(&rec.payload[2]);
		} else if (rec.slot <= DSM_LOG_SLOT_MAX) {
			here.data = true;
			here_data = rec.pos;
		}
	}
	if (!found->ack && here.ack) {
		found->ack = true;
		ack = in_log(here_ack.id) ? here_ack : log_start();
	}
	if (!found->data && here.data) {
		found->data = true;
		has_data = true;
		data_end = here_data;
	}
	if (!found->ts && here.ts) {
		found->ts = true;
		newest_ts = here_ts;
	}
}

/* Find the newest ACK marker, data record and timestamp, from the newest sector back */
static void find_newest(void)
{
	struct newest found = {0};
	struct flash_sector *s = fcb.f_active.fe_sector;

	ack = log_start();
	has_data = false;
	newest_ts = 0;
	for (;;) {
		scan_sector(s, &found);
		if ((found.ack && found.data) || s == fcb.f_oldest) {
			break;
		}
		s = &sectors[(index_of(s) + fcb.f_sector_cnt - 1) % fcb.f_sector_cnt];
	}
}

/*
 * Divide the partition into at most MAX_SECTORS sectors of whole erase pages (the flash's pages
 * are all one size). The number of sectors, or a negative errno.
 */
static int make_sectors(void)
{
	const struct flash_area *fa;
	struct flash_pages_info page;
	int rc = flash_area_open(DSM_PARTITION_ID, &fa);

	if (rc != 0) {
		LOG_ERR("No storage partition: %d", rc);
		return -ENODEV;
	}
	rc = flash_get_page_info_by_offs(flash_area_get_device(fa), fa->fa_off, &page);
	size_t part_size = fa->fa_size;

	flash_area_close(fa);
	if (rc != 0) {
		LOG_ERR("The storage partition's flash has no page layout: %d", rc);
		return rc;
	}
	page_size = page.size;

	size_t size = ROUND_UP(DIV_ROUND_UP(part_size, MAX_SECTORS), page_size);
	size_t count = part_size / size;

	if (size > MAX_SECTOR_SIZE || count < 2) {
		LOG_ERR("The storage partition (%zu bytes) can't be divided into 2 to %d sectors of "
			"up to 64 KB",
			part_size, MAX_SECTORS);
		return -EINVAL;
	}
	for (size_t i = 0; i < count; i++) {
		sectors[i] = (struct flash_sector){.fs_off = i * size, .fs_size = size};
	}
	return (int)count;
}

int dsm_log_open(uint32_t registry_hash)
{
	int64_t start = k_uptime_get();
	int rc = make_sectors();

	is_open = false;
	if (rc < 0) {
		return rc;
	}

	uint32_t count = (uint32_t)rc;
	/* The format version in the magic too: FCB checks only the magic */
	uint32_t magic = registry_hash ^ (FORMAT_VERSION * 0x9E3779B9U);

	for (int tries = 0;; tries++) {
		fcb = (struct fcb){
			/* Never all ones: FCB writes that as erased flash */
			.f_magic = (magic == UINT32_MAX) ? 0 : magic,
			.f_version = FORMAT_VERSION,
			.f_sector_cnt = (uint16_t)count,
			.f_sectors = sectors,
		};
		rc = fcb_init(DSM_PARTITION_ID, &fcb);
		if (rc == -ENOMSG && tries < 2) {
			rc = erase_foreign();
			if (rc != 0) {
				return rc;
			}
			continue;
		}
		if (rc != 0) {
			LOG_ERR("Opening the storage log failed: %d", rc);
			return rc;
		}
		if (!fcb_is_empty(&fcb) || empty_log_ok()) {
			break;
		}
		if (tries >= 2) {
			LOG_ERR("The storage partition can't be erased");
			return -EIO;
		}
		rc = erase_sector(fcb.f_active.fe_sector); /* Then initialise it again */
		if (rc != 0) {
			return rc;
		}
	}
	find_newest();
	is_open = true;
	open_hash = registry_hash;
	LOG_INF("Storage log opened in %lld ms: %u sectors of %u bytes, %s", k_uptime_get() - start,
		(unsigned int)count, (unsigned int)sectors[0].fs_size,
		fcb_is_empty(&fcb)                   ? "empty"
		: dsm_log_past_data(dsm_log_acked()) ? "all uploaded"
						     : "data to upload");
	return 0;
}

bool dsm_log_is_open(uint32_t registry_hash)
{
	return is_open && open_hash == registry_hash;
}

/*
 * Rotate the oldest sector out. If the server hadn't acknowledged all its data, the first value
 * it hadn't is lost: *lost_ts.
 */
static int evict_oldest(uint32_t *lost_ts)
{
	uint16_t oldest = id_of(fcb.f_oldest);

	if (ack.id == oldest) {
		struct dsm_log_pos c = ack;
		struct dsm_log_record rec;

		while (*lost_ts == 0 && dsm_log_read(&c, &rec, NULL, 0) == 1 && c.id == oldest) {
			if (rec.slot <= DSM_LOG_SLOT_MAX) {
				*lost_ts = rec.ts;
			}
		}
		ack = (struct dsm_log_pos){.id = oldest + 1, .off = 0};
	}
	if (has_data && data_end.id == oldest) {
		has_data = false; /* The newest data was in it: there's none left */
	}
	LOG_DBG("Rotating out sector %u", oldest);
	return fcb_rotate(&fcb);
}

/* Move on to the next sector, erased */
static int next_sector(uint32_t *lost_ts)
{
	struct flash_sector *next = after(fcb.f_active.fe_sector);
	int rc;

	if (next == fcb.f_oldest) {
		rc = evict_oldest(lost_ts);
	} else {
		rc = is_erased(next, 0, next->fs_size) ? 0 : erase_sector(next);
	}
	return (rc != 0) ? rc : fcb_append_to_scratch(&fcb);
}

int dsm_log_append(uint8_t slot, uint32_t ts, const uint8_t *payload, size_t len, uint32_t *lost_ts)
{
	uint32_t lost = 0;
	size_t n = HEADER_LEN + len;
	int rc = -ENOSPC;

	if (lost_ts != NULL) {
		*lost_ts = 0;
	}
	if (!is_open) {
		return -ENODEV;
	}
	if (len == 0 || slot == DSM_LOG_SLOT_ACK) {
		ts = MAX(ts, newest_ts);
	} else if (ts < newest_ts) {
		return -ETIME;
	}
	if (aligned(n) > sizeof(write_buf)) {
		return -EMSGSIZE;
	}
	memset(write_buf, fcb.f_erase_value, aligned(n));
	write_buf[0] = slot;
	sys_put_le32(ts, &write_buf[1]);
	if (len > 0) {
		memcpy(&write_buf[HEADER_LEN], payload, len);
	}

	/* At most: the rest of a sector that isn't erased, then a sector to move on to */
	for (int tries = 0; tries < 3; tries++) {
		struct fcb_entry *active = &fcb.f_active;
		struct fcb_entry loc;

		if (active->fe_elem_off + entry_size(n) > active->fe_sector->fs_size ||
		    !is_erased(active->fe_sector, active->fe_elem_off, entry_size(n))) {
			rc = next_sector(&lost);
			if (rc != 0) {
				break;
			}
			continue;
		}
		rc = fcb_append(&fcb, n, &loc);
		if (rc == 0) {
			rc = flash_area_write(fcb.fap, FCB_ENTRY_FA_DATA_OFF(loc), write_buf,
					      aligned(n));
		}
		if (rc == 0) {
			rc = fcb_append_finish(&fcb, &loc);
		}
		if (rc != 0) {
			break; /* A record that's there is skipped: its CRC fails */
		}
		newest_ts = ts;
		if (slot <= DSM_LOG_SLOT_MAX) {
			has_data = true;
			data_end = (struct dsm_log_pos){.id = id_of(loc.fe_sector),
							.off = loc.fe_elem_off};
		}
		break;
	}
	if (rc != 0) {
		LOG_ERR("Storing failed: %d", rc);
	}
	if (lost_ts != NULL) {
		*lost_ts = lost;
	}
	return rc;
}

int dsm_log_ack(struct dsm_log_pos cursor, uint32_t ts)
{
	uint8_t payload[ACK_LEN];

	if (!is_open) {
		return -ENODEV;
	}
	if (!in_log(cursor.id) || pos_cmp(cursor, ack) <= 0) {
		return 0;
	}
	sys_put_le16(cursor.id, &payload[0]);
	sys_put_le16(cursor.off, &payload[2]);

	int rc = dsm_log_append(DSM_LOG_SLOT_ACK, ts, payload, sizeof(payload), NULL);

	if (rc == 0) {
		ack = in_log(cursor.id) ? cursor : log_start(); /* Unless the marker evicted it */
	}
	return rc;
}

int dsm_log_read(struct dsm_log_pos *cursor, struct dsm_log_record *rec, uint8_t *buf, size_t size)
{
	struct fcb_entry loc = {0};

	if (!is_open) {
		return -ENODEV;
	}
	if (in_log(cursor->id)) {
		loc.fe_sector = sector_of(cursor->id);
		loc.fe_elem_off = cursor->off;
	} else {
		loc.fe_sector = fcb.f_oldest;
	}
	for (;;) {
		int rc = fcb_getnext(&fcb, &loc);

		if (rc == -ENOTSUP) {
			return 0; /* The end */
		}
		if (rc != 0) {
			return rc;
		}
		*cursor = (struct dsm_log_pos){.id = id_of(loc.fe_sector), .off = loc.fe_elem_off};
		rc = read_entry(&loc, rec, buf, size);
		if (rc == 0) {
			return 1;
		}
		LOG_WRN("Skipping the record at %u:%u: %d", cursor->id, cursor->off, rc);
	}
}

struct dsm_log_pos dsm_log_acked(void)
{
	return in_log(ack.id) ? ack : log_start();
}

bool dsm_log_next_sector_by(struct dsm_log_pos cursor, uint32_t ts, struct dsm_log_pos *next)
{
	uint16_t id = in_log(cursor.id) ? cursor.id : id_of(fcb.f_oldest);
	struct fcb_entry loc = {0};
	struct dsm_log_record rec;

	if (!is_open || id == fcb.f_active_id) {
		return false;
	}
	id++;
	loc.fe_sector = sector_of(id);
	if (fcb_getnext(&fcb, &loc) != 0 || loc.fe_sector != sector_of(id) ||
	    read_entry(&loc, &rec, NULL, 0) != 0 || rec.ts > ts) {
		return false;
	}
	*next = (struct dsm_log_pos){.id = id, .off = 0};
	return true;
}

bool dsm_log_past_data(struct dsm_log_pos cursor)
{
	return !has_data || (in_log(cursor.id) && pos_cmp(cursor, data_end) >= 0);
}

uint32_t dsm_log_newest_ts(void)
{
	return newest_ts;
}
