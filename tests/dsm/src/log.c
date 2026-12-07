/*
 * The storage manager's log (src/dsm/dashio_dsm_log.c) on its own, on the simulated flash: what
 * a restart finds, another registry's log, a full log, leftovers of an earlier release, a torn
 * record, and skipping sectors the server has. The dashio.dsm.large scenario's partition is
 * divided into sectors of two pages.
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include <zephyr/storage/flash_map.h>
#include <zephyr/ztest.h>

#include <dashio_storage_manager.h>
#include "../../../src/dsm/dashio_dsm_log.h"

#define H1 0x12345678U
#define H2 0x9abcdef0U

#define BIG        200 /* A payload that fills a 4 KB sector in about 19 records */
#define BIG_ENTRY  208 /* Its record in the FCB, about */
#define PAGE       4096
#define MAX_GROUPS 256 /* The log's most sectors */

static uint8_t buf[300];
static uint8_t payload[BIG];

static size_t part_size(void)
{
	const struct flash_area *fa;
	size_t size;

	zassert_ok(flash_area_open(DSM_PARTITION_ID, &fa));
	size = fa->fa_size;
	flash_area_close(fa);
	return size;
}

/* The log's sector: pages enough for the partition to have at most 256 */
static size_t sector_size(void)
{
	return ROUND_UP(DIV_ROUND_UP(part_size(), MAX_GROUPS), PAGE);
}

static void wipe(void)
{
	const struct flash_area *fa;

	zassert_ok(flash_area_open(DSM_PARTITION_ID, &fa));
	zassert_ok(flash_area_erase(fa, 0, fa->fa_size));
	flash_area_close(fa);
}

/* Records from the cursor on: their count, and the first and last times */
static int count_from(struct dsm_log_pos c, uint32_t *first, uint32_t *last)
{
	struct dsm_log_record rec;
	int n = 0;

	while (dsm_log_read(&c, &rec, buf, sizeof(buf)) == 1) {
		if (rec.slot == DSM_LOG_SLOT_ACK) {
			continue;
		}
		if (n == 0 && first != NULL) {
			*first = rec.ts;
		}
		if (last != NULL) {
			*last = rec.ts;
		}
		n++;
	}
	return n;
}

static struct dsm_log_pos nowhere(void)
{
	return (struct dsm_log_pos){.id = 0xFFFF, .off = 0xFFFF}; /* Not in the log: its start */
}

static void append_values(int count, uint32_t ts0, size_t len, uint32_t *first_lost)
{
	for (int i = 0; i < count; i++) {
		uint32_t lost = 0;

		payload[0] = (uint8_t)i;
		zassert_ok(dsm_log_append(i % 3, ts0 + i, payload, len, &lost), "value %d", i);
		if (first_lost != NULL && *first_lost == 0) {
			*first_lost = lost;
		}
	}
}

ZTEST(dsm_log, test_1_append_read_reopen)
{
	struct dsm_log_pos c;
	struct dsm_log_record rec;
	uint32_t first = 0;
	uint32_t last = 0;

	wipe();
	zassert_ok(dsm_log_open(H1));
	zassert_equal(count_from(dsm_log_acked(), NULL, NULL), 0);
	zassert_true(dsm_log_past_data(dsm_log_acked()));

	append_values(100, 1000, 5, NULL);
	zassert_equal(dsm_log_append(0, 999 + 100 - 1, payload, 5, NULL), -ETIME,
		      "an older value is refused");
	zassert_ok(dsm_log_append(1, 0, NULL, 0, NULL), "a clear marker needs no clock");
	zassert_equal(dsm_log_newest_ts(), 1099);

	zassert_equal(count_from(dsm_log_acked(), &first, &last), 101);
	zassert_equal(first, 1000);
	zassert_equal(last, 1099, "the clear marker has the newest time");
	zassert_false(dsm_log_past_data(dsm_log_acked()));

	/* A restart finds the same */
	zassert_ok(dsm_log_open(H1));
	zassert_equal(dsm_log_newest_ts(), 1099);
	zassert_equal(count_from(dsm_log_acked(), NULL, NULL), 101);

	/* Acknowledge 50: a restart starts after them */
	c = dsm_log_acked();
	for (int i = 0; i < 50; i++) {
		zassert_equal(dsm_log_read(&c, &rec, buf, sizeof(buf)), 1);
	}
	zassert_equal(rec.ts, 1049);
	zassert_ok(dsm_log_ack(c, 2000));
	zassert_false(dsm_log_past_data(c));
	zassert_ok(dsm_log_open(H1));
	zassert_equal(dsm_log_acked().id, c.id);
	zassert_equal(dsm_log_acked().off, c.off);
	zassert_equal(count_from(dsm_log_acked(), &first, NULL), 51);
	zassert_equal(first, 1050);
	zassert_equal(dsm_log_newest_ts(), 2000, "an ACK marker counts for the clock's check");

	/* Acknowledge the rest */
	while (dsm_log_read(&c, &rec, buf, sizeof(buf)) == 1) {
	}
	zassert_ok(dsm_log_ack(c, 0));
	zassert_true(dsm_log_past_data(c));
	zassert_ok(dsm_log_open(H1));
	zassert_true(dsm_log_past_data(dsm_log_acked()));
	zassert_equal(count_from(dsm_log_acked(), NULL, NULL), 0);
}

ZTEST(dsm_log, test_2_another_registry)
{
	wipe();
	zassert_ok(dsm_log_open(H1));
	append_values(100, 1000, BIG, NULL);

	/* Other slots: the log starts again, and the old one is gone for good */
	zassert_ok(dsm_log_open(H2));
	zassert_equal(count_from(nowhere(), NULL, NULL), 0);
	append_values(3, 5000, 5, NULL);
	zassert_ok(dsm_log_open(H1));
	zassert_equal(count_from(nowhere(), NULL, NULL), 0);
	zassert_true(dsm_log_past_data(dsm_log_acked()));
}

ZTEST(dsm_log, test_3_full_log)
{
	uint32_t lost = 0;
	uint32_t first = 0;
	uint32_t last = 0;
	struct dsm_log_pos c;
	struct dsm_log_record rec;
	int fits = (int)(part_size() / BIG_ENTRY); /* About what the partition holds */
	int n = fits * 4 / 3;

	/* Nothing acknowledged: the oldest values go, and are reported */
	wipe();
	zassert_ok(dsm_log_open(H1));
	append_values(n, 1000, BIG, &lost);
	zassert_equal(lost, 1000, "the first value lost is reported");
	int kept = count_from(dsm_log_acked(), &first, &last);

	zassert_true(kept > fits * 2 / 3 && kept < fits, "%d kept of %d", kept, fits);
	zassert_equal(last, 1000 + n - 1);
	zassert_equal(first, 1000 + n - kept, "the newest are kept, in order");

	/* The same after a restart */
	zassert_ok(dsm_log_open(H1));
	zassert_equal(count_from(dsm_log_acked(), NULL, NULL), kept);

	/* Acknowledged values make room without a loss */
	c = dsm_log_acked();
	while (dsm_log_read(&c, &rec, buf, sizeof(buf)) == 1) {
	}
	zassert_ok(dsm_log_ack(c, 0));
	lost = 0;
	append_values(kept / 2, 1000 + n, BIG, &lost);
	zassert_equal(lost, 0);
	zassert_equal(count_from(dsm_log_acked(), &first, NULL), kept / 2);
	zassert_equal(first, 1000 + n);
}

ZTEST(dsm_log, test_4_leftovers)
{
	const struct flash_area *fa;
	uint8_t junk[256];
	uint32_t first = 0;

	/*
	 * What an earlier release's NVS left: data at the start of pages, entries at the end. In
	 * sectors of two pages, some have it in their second page only.
	 */
	wipe();
	memset(junk, 0x5A, sizeof(junk));
	zassert_ok(flash_area_open(DSM_PARTITION_ID, &fa));
	for (off_t off = 0; off < (off_t)fa->fa_size; off += 4096 * 3) {
		zassert_ok(flash_area_write(fa, off, junk, sizeof(junk)));
		zassert_ok(flash_area_write(fa, off + 4096 - sizeof(junk), junk, sizeof(junk)));
	}
	flash_area_close(fa);

	zassert_ok(dsm_log_open(H1));
	zassert_equal(count_from(nowhere(), NULL, NULL), 0);
	append_values(300, 1000, BIG, NULL);
	zassert_ok(dsm_log_open(H1));
	zassert_equal(count_from(dsm_log_acked(), &first, NULL), 300);
	zassert_equal(first, 1000);
}

ZTEST(dsm_log, test_5_torn_record)
{
	const struct flash_area *fa;
	uint8_t torn[24];
	off_t head = 4095;
	uint8_t b = 0xFF;
	uint32_t last = 0;

	wipe();
	zassert_ok(dsm_log_open(H1));
	append_values(10, 1000, 20, NULL);

	/* A power cut while writing the next record: a length, and part of its data. The log is in
	 * the first sector, after the wipe.
	 */
	zassert_ok(flash_area_open(DSM_PARTITION_ID, &fa));
	for (; head > 0 && b == 0xFF; head--) {
		zassert_ok(flash_area_read(fa, head, &b, 1));
	}
	head = ROUND_UP(head + 2, 16); /* Past the last byte written */
	memset(torn, 0x33, sizeof(torn));
	torn[0] = 40;
	zassert_ok(flash_area_write(fa, head, torn, sizeof(torn)));
	flash_area_close(fa);

	zassert_ok(dsm_log_open(H1));
	zassert_equal(count_from(dsm_log_acked(), NULL, NULL), 10);
	append_values(10, 2000, 20, NULL);
	zassert_equal(count_from(dsm_log_acked(), NULL, &last), 20);
	zassert_equal(last, 2009);
	zassert_ok(dsm_log_open(H1));
	zassert_equal(count_from(dsm_log_acked(), NULL, NULL), 20);
}

ZTEST(dsm_log, test_6_skip_sectors)
{
	struct dsm_log_pos c;
	struct dsm_log_pos next;
	struct dsm_log_record rec;
	int skipped = 0;
	int per_sector = (int)(sector_size() / BIG_ENTRY);
	int count = 6 * per_sector; /* About 6 sectors */
	uint32_t by = 1000 + count * 6 / 10;

	wipe();
	zassert_ok(dsm_log_open(H1));
	append_values(count, 1000, BIG, NULL);

	c = dsm_log_acked();
	zassert_false(dsm_log_next_sector_by(c, 1000, &next), "the next sector has newer values");
	while (dsm_log_next_sector_by(c, by, &next)) {
		c = next;
		skipped++;
	}
	zassert_true(skipped >= 2, "%d skipped", skipped);
	zassert_equal(dsm_log_read(&c, &rec, buf, sizeof(buf)), 1);
	zassert_true(rec.ts <= by && rec.ts > by - per_sector - 6, "starts at %u", rec.ts);

	/* Not past the newest sector */
	c = dsm_log_acked();
	skipped = 0;
	while (dsm_log_next_sector_by(c, UINT32_MAX, &next)) {
		c = next;
		skipped++;
	}
	zassert_true(count_from(c, NULL, NULL) > 0);
}

ZTEST_SUITE(dsm_log, NULL, NULL, NULL, NULL, NULL);
