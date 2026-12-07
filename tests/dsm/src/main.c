/*
 * The storage manager's SDU upload (src/dsm/dashio_storage_manager.c), with an EG800 modem's
 * 1500-byte publish limit (CONFIG_DASHIO_DSM_SDU_PACKET_SIZE): the test is the Dash server,
 * sending the REQUEST and ACKs and checking every UPDATE.
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdlib.h>
#include <string.h>

#include <zephyr/data/json.h>
#include <zephyr/kernel.h>
#include <zephyr/zbus/zbus.h>
#include <zephyr/ztest.h>

#include <dashio.h>
#include <dashio_internals.h>
#include <dashio_storage_manager.h>

#define DEVICE_ID "0a1b2c3d6790"
#define T0        1800000000 // The clock for the first values
#define T1        (T0 + 100) // For the second session's
#define T2        (T0 + 200) // For the third's
#define T3        (T0 + 300) // For the fourth's

#define NUM_LINES     7
#define FIRST_VALUES  20 // Each line's values in the first session
#define SECOND_VALUES 5  // In the second

/* Seven lines on two time graphs, each with a 200-character name: their full info doesn't fit
 * one packet */
static const struct {
	const char *control_id;
	const char *line_id;
} lines[NUM_LINES] = {
	{"TG1", "L1"}, {"TG1", "L2"}, {"TG1", "L3"}, {"TG1", "L4"},
	{"TG2", "L5"}, {"TG2", "L6"}, {"TG2", "L7"},
};
static char names[NUM_LINES][201];

/* ---- The UPDATE as JSON ---- */

struct info {
	char *type;
	char *id;
	char *lineID;
	char *name;
	char *lineType;
	char *color;
	char *axis;
	char *action;
};

struct item {
	int idx;
	int64_t ts;
	char *data;
};

#define MAX_INFO  16
#define MAX_ITEMS 64

struct update {
	struct info controlInfo[MAX_INFO];
	size_t controlInfo_len;
	struct item data[MAX_ITEMS];
	size_t data_len;
};

static const struct json_obj_descr info_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct info, type, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct info, id, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct info, lineID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct info, name, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct info, lineType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct info, color, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct info, axis, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct info, action, JSON_TOK_STRING),
};

static const struct json_obj_descr item_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct item, idx, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct item, ts, JSON_TOK_INT64),
	JSON_OBJ_DESCR_PRIM(struct item, data, JSON_TOK_STRING),
};

static const struct json_obj_descr update_descr[] = {
	JSON_OBJ_DESCR_OBJ_ARRAY(struct update, controlInfo, MAX_INFO, controlInfo_len, info_descr,
				 ARRAY_SIZE(info_descr)),
	JSON_OBJ_DESCR_OBJ_ARRAY(struct update, data, MAX_ITEMS, data_len, item_descr,
				 ARRAY_SIZE(item_descr)),
};

/* ---- The server's side ---- */

static char sent[CONFIG_DASHIO_DSM_SDU_PACKET_SIZE + 64];
static size_t sent_len;
static K_SEM_DEFINE(sent_sem, 0, 1);

/* Whether the sender says it reports the publish, as over LTE (dsm_sdu_published()) */
static bool publish_reported;

/* The storage manager's sender, on its thread: one UPDATE is outstanding at a time */
static bool capture(const char *message, const dashio_connection_t *conn)
{
	ARG_UNUSED(conn);
	sent_len = strlen(message);
	zassert_true(sent_len < sizeof(sent), "UPDATE of %zu bytes", sent_len);
	memcpy(sent, message, sent_len + 1);
	k_sem_give(&sent_sem);
	return publish_reported;
}

/* The hash the last UPDATE ended with */
static const char *sent_hash(void)
{
	static char hash[17];

	memcpy(hash, sent + sent_len - 17, 16);
	hash[16] = '\0';
	return hash;
}

static int64_t upload_result;
static K_SEM_DEFINE(ended_sem, 0, 1);

static void events(const struct zbus_channel *chan)
{
	const struct dashio_app_event_msg *evt = zbus_chan_const_msg(chan);

	if (evt->event == DASHIO_APP_EVT_STORE_UPLOAD_ENDED) {
		upload_result = evt->value;
		k_sem_give(&ended_sem);
	}
}
ZBUS_LISTENER_DEFINE(dsm_test_events, events);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, dsm_test_events, 0);

static dashio_connection_t server;

/* What a session's UPDATEs carried */
struct received {
	int full_info[NUM_LINES];  // Packets with the line's full info
	int values[NUM_LINES][64]; // Times each value (its number) arrived
	int deletes[NUM_LINES];
	int packets;
};

static int line_of(const struct info *info)
{
	for (int i = 0; i < NUM_LINES; i++) {
		if (info->id != NULL && info->lineID != NULL &&
		    strcmp(info->id, lines[i].control_id) == 0 &&
		    strcmp(info->lineID, lines[i].line_id) == 0) {
			return i;
		}
	}
	return -1;
}

/* Wait for the next UPDATE and check it whole; NULL when the session ended instead */
static struct update *next_update(struct received *rx, char *copy)
{
	static struct update u;
	static const char header[] = "\t" DEVICE_ID "\tDATA\tSDU\tUPDATE\t";

	if (k_sem_take(&sent_sem, K_SECONDS(5)) != 0) {
		return NULL;
	}
	rx->packets++;
	zassert_true(sent_len <= CONFIG_DASHIO_DSM_SDU_PACKET_SIZE, "UPDATE of %zu bytes over %d",
		     sent_len, CONFIG_DASHIO_DSM_SDU_PACKET_SIZE);
	zassert_mem_equal(sent, header, strlen(header));
	zassert_equal(sent[sent_len - 1], '\n');

	/* The JSON, then a tab and its hash */
	char *json = sent + strlen(header);
	char *tab = strrchr(json, '\t');

	zassert_not_null(tab);
	zassert_equal(sent + sent_len - 1 - (tab + 1), 16, "hash isn't 16 hex digits");

	char hash[17];

	snprintf(hash, sizeof(hash), "%016llx", (unsigned long long)fnv1a_hash(json, tab - json));
	zassert_mem_equal(tab + 1, hash, 16, "hash doesn't match the JSON");

	size_t json_len = tab - json;

	memcpy(copy, json, json_len);
	copy[json_len] = '\0';
	memset(&u, 0, sizeof(u));
	int ret = json_obj_parse(copy, json_len, update_descr, ARRAY_SIZE(update_descr), &u);

	zassert_equal(ret, 0x3, "UPDATE's JSON doesn't parse (%d): %s", ret, json);

	/* Each data item's idx is a controlInfo entry, and each entry has data, or deletes */
	int items_per_entry[MAX_INFO] = {0};
	bool line_listed[NUM_LINES] = {false};

	for (size_t i = 0; i < u.data_len; i++) {
		zassert_true(u.data[i].idx >= 0 && u.data[i].idx < (int)u.controlInfo_len,
			     "idx %d with %zu controlInfo entries", u.data[i].idx, u.controlInfo_len);
		items_per_entry[u.data[i].idx]++;
	}
	for (size_t i = 0; i < u.controlInfo_len; i++) {
		struct info *info = &u.controlInfo[i];
		int line = line_of(info);

		zassert_true(line >= 0, "controlInfo entry %zu isn't a registered line", i);
		zassert_str_equal(info->type, "TGRPH");
		if (info->action != NULL && strcmp(info->action, "delete") == 0) {
			zassert_equal(items_per_entry[i], 0, "a delete entry has data");
			rx->deletes[line]++;
			continue;
		}
		zassert_true(items_per_entry[i] > 0, "controlInfo entry %zu (%s) has no data", i,
			     info->lineID);
		zassert_false(line_listed[line], "%s listed twice", info->lineID);
		line_listed[line] = true;
		if (info->name != NULL) {
			zassert_str_equal(info->name, names[line]);
			zassert_not_null(info->lineType);
			zassert_not_null(info->color);
			zassert_not_null(info->axis);
			rx->full_info[line]++;
		} else {
			zassert_is_null(info->lineType, "short info with a lineType");
		}
	}

	/* The values: line * 1000 + its number */
	for (size_t i = 0; i < u.data_len; i++) {
		int line = line_of(&u.controlInfo[u.data[i].idx]);
		int value = (int)strtol(u.data[i].data, NULL, 10);

		zassert_equal(value / 1000, line, "value %d in %s's item", value,
			      lines[line].line_id);
		zassert_true(value % 1000 < 64);
		rx->values[line][value % 1000]++;
	}
	return &u;
}

static void ack_with(const char *hash)
{
	zassert_equal(ddm_data_sdu_ack_handler(&server, hash), DASHIO_DATA_CONTINUE);
}

static void ack(void)
{
	ack_with(NULL); /* A server that doesn't echo the hash */
}

static void nack(void)
{
	zassert_equal(ddm_data_sdu_nack_handler(&server, NULL), DASHIO_DATA_CONTINUE);
}

/* Nothing more sent within @ms */
static void nothing_sent(int ms)
{
	zassert_not_equal(k_sem_take(&sent_sem, K_MSEC(ms)), 0, "an UPDATE went");
}

/* Each line's values number from..to-1, from the clock at @t */
static void store_values(time_t t, int from, int to)
{
	zassert_ok(dashio_clock_set(t));
	for (int n = from; n < to; n++) {
		for (int i = 0; i < NUM_LINES; i++) {
			zassert_true(dashio_store_time_graph_float(lines[i].control_id,
								   lines[i].line_id,
								   (float)(i * 1000 + n)));
			k_msleep(2); // The save queue holds 10
		}
	}
	k_msleep(200); // Written to flash
}

/* The server's REQUEST: every line, with the newest time it has, or asking for its info */
static void request(int64_t ts, bool send_info_line[NUM_LINES])
{
	static char json[1024];
	char *p = json;
	char *end = json + sizeof(json);
	const char *graph = NULL;

	p += snprintf(p, end - p, "{\"tgrphList\":[");
	for (int i = 0; i < NUM_LINES; i++) {
		if (graph == NULL || strcmp(graph, lines[i].control_id) != 0) {
			p += snprintf(p, end - p, "%s{\"controlID\":\"%s\",\"lineList\":[",
				      graph == NULL ? "" : "]},", lines[i].control_id);
			graph = lines[i].control_id;
		} else {
			*p++ = ',';
		}
		if (send_info_line[i]) {
			p += snprintf(p, end - p, "{\"id\":\"%s\",\"sendInfo\":true}",
				      lines[i].line_id);
		} else {
			p += snprintf(p, end - p, "{\"id\":\"%s\",\"ts\":%lld}", lines[i].line_id,
				      (long long)ts);
		}
	}
	p += snprintf(p, end - p, "]}]}");
	zassert_true(p < end);
	k_sem_reset(&ended_sem);
	zassert_equal(ddm_data_sdu_request_handler(json, &server), DASHIO_DATA_CONTINUE);
}

static void wait_ended_ok(void)
{
	zassert_ok(k_sem_take(&ended_sem, K_SECONDS(5)), "the upload didn't end");
	zassert_equal(upload_result, 0, "upload ended %lld", upload_result);
}

static char json_copy[CONFIG_DASHIO_DSM_SDU_PACKET_SIZE + 64];

/* The first upload: the server has nothing and asks every line's info */
ZTEST(dsm, test_1_first_upload)
{
	static struct received rx;
	bool all[NUM_LINES];

	for (int i = 0; i < NUM_LINES; i++) {
		all[i] = true;
	}
	store_values(T0, 0, FIRST_VALUES);
	request(0, all);
	while (next_update(&rx, json_copy) != NULL) {
		ack();
	}
	wait_ended_ok();

	zassert_true(rx.packets > 2, "%d packets", rx.packets);
	for (int i = 0; i < NUM_LINES; i++) {
		zassert_equal(rx.full_info[i], 1, "%s's full info went %d times",
			      lines[i].line_id, rx.full_info[i]);
		for (int n = 0; n < FIRST_VALUES; n++) {
			zassert_equal(rx.values[i][n], 1, "%s value %d arrived %d times",
				      lines[i].line_id, n, rx.values[i][n]);
		}
	}
	TC_PRINT("first upload: %d packets\n", rx.packets);
}

/* A NACK: the same UPDATE again; the full info it carried isn't repeated once it's ACKed */
ZTEST(dsm, test_2_nack_then_ack)
{
	static struct received rx;
	static char first[sizeof(sent)];
	bool info[NUM_LINES] = {false};

	info[4] = true; // L5, on TG2: its full info goes in the first packet with its data
	store_values(T1, FIRST_VALUES, FIRST_VALUES + SECOND_VALUES);
	request(T0, info);

	zassert_not_null(next_update(&rx, json_copy));
	memcpy(first, sent, sent_len + 1);
	nack();
	zassert_not_null(next_update(&rx, json_copy));
	zassert_str_equal(sent, first, "the retry isn't the same UPDATE");
	ack();
	while (next_update(&rx, json_copy) != NULL) {
		ack();
	}
	wait_ended_ok();

	/* The retried packet counts twice */
	for (int i = 0; i < NUM_LINES; i++) {
		int expect_info = (i == 4) ? 1 : 0;

		if (i == 4 && rx.values[4][FIRST_VALUES] == 2) {
			expect_info = 2; // L5's first value, so its info, was in the retried packet
		}
		zassert_equal(rx.full_info[i], expect_info, "%s's full info went %d times",
			      lines[i].line_id, rx.full_info[i]);
		for (int n = 0; n < FIRST_VALUES; n++) {
			zassert_equal(rx.values[i][n], 0, "%s's old value %d sent again",
				      lines[i].line_id, n);
		}
		for (int n = FIRST_VALUES; n < FIRST_VALUES + SECOND_VALUES; n++) {
			zassert_true(rx.values[i][n] >= 1, "%s value %d missing", lines[i].line_id,
				     n);
		}
	}
}

/* A clear after values: the UPDATE ends before it, and the next leads with it */
ZTEST(dsm, test_3_clear_line)
{
	static struct received rx;
	bool none[NUM_LINES] = {false};
	const int base = FIRST_VALUES + SECOND_VALUES;
	struct update *u;

	zassert_ok(dashio_clock_set(T2));
	for (int n = 0; n < 3; n++) {
		zassert_true(dashio_store_time_graph_float("TG1", "L2", 1000 + base + n));
		k_msleep(2);
	}
	zassert_true(dashio_store_clear_time_graph_line("TG1", "L2"));
	k_msleep(2);
	for (int n = 3; n < 5; n++) {
		zassert_true(dashio_store_time_graph_float("TG1", "L2", 1000 + base + n));
		k_msleep(2);
	}
	k_msleep(200);
	request(T1, none);

	/* The values before the clear */
	u = next_update(&rx, json_copy);
	zassert_not_null(u);
	zassert_equal(u->controlInfo_len, 1);
	zassert_equal(u->data_len, 3);
	ack();

	/* The clear, then the values after it */
	u = next_update(&rx, json_copy);
	zassert_not_null(u);
	zassert_equal(u->controlInfo_len, 2);
	zassert_str_equal(u->controlInfo[0].action, "delete");
	zassert_equal(u->data_len, 2);
	ack();

	zassert_is_null(next_update(&rx, json_copy));
	wait_ended_ok();
	zassert_equal(rx.deletes[1], 1);
	for (int n = base; n < base + 5; n++) {
		zassert_equal(rx.values[1][n], 1, "L2 value %d arrived %d times", n,
			      rx.values[1][n]);
	}
}

/*
 * The server's ACK echoes the UPDATE's hash (dash#191): one for another copy is ignored. Over LTE
 * (dash#187) an ACK before the UPDATE is published is an earlier copy's, and the ACK timer only
 * starts at the publish, so a slow publish isn't resent.
 */
ZTEST(dsm, test_4_ack_hash_and_publish)
{
	static struct received rx;
	static char first_hash[17];
	bool none[NUM_LINES] = {false};
	const int base = FIRST_VALUES + SECOND_VALUES + 5; /* After test_3's */

	store_values(T3, base, base + 30); /* Four packets or more */

	/* An ACK for another hash is ignored; the UPDATE's own moves on */
	request(T2, none);
	zassert_not_null(next_update(&rx, json_copy));
	strcpy(first_hash, sent_hash());
	ack_with("0123456789abcdef");
	nothing_sent(500);
	ack_with(first_hash);
	zassert_not_null(next_update(&rx, json_copy));

	/* A duplicate's ACK, with the first UPDATE's hash, doesn't count for the second */
	ack_with(first_hash);
	nothing_sent(500);

	/* Over LTE: ACKs before the publish are ignored, and the ACK timer waits for it */
	publish_reported = true;
	ack_with(sent_hash());
	zassert_not_null(next_update(&rx, json_copy));
	ack();
	nothing_sent(500);
	k_msleep(11 * MSEC_PER_SEC); /* Past the ACK timeout: not resent, as it isn't published */
	nothing_sent(10);
	dsm_sdu_published(0);
	ack();
	while (next_update(&rx, json_copy) != NULL) {
		dsm_sdu_published(0);
		ack_with(sent_hash());
	}
	publish_reported = false;
	wait_ended_ok();
}

static void *setup(void)
{
	strcpy(dashio_device.device_id, DEVICE_ID);
	dashio_conn_mqtt_init(&server, DASHIO_MQTT_MSG_ANNOUNCE);

	/* An empty store: the simulated flash can keep a previous run's */
	zassert_ok(erase_nvs_partition(NVS_DSM_PARTITION_ID));
	zassert_true(dsm_start(capture));

	for (int i = 0; i < NUM_LINES; i++) {
		memset(names[i], 'a' + i, 200);
		names[i][200] = '\0';
		zassert_ok(dashio_store_add_time_graph_line(lines[i].control_id, lines[i].line_id,
							    names[i], "LINE", "red", 'L'));
	}
	return NULL;
}

ZTEST_SUITE(dsm, NULL, setup, NULL, NULL, NULL);
