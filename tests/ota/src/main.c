/*
 * Copyright (c) 2027 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Firmware updates from the Dash server (src/data_control/ota): the test is the server, and checks
 * where each of the device's messages goes. The server reads the announce topic only, the apps the
 * data topic and their own connections. An update runs to its last chunk, without the restart.
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/drivers/flash.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/base64.h>
#include <zephyr/zbus/zbus.h>
#include <zephyr/ztest.h>

#include <dashio.h>
#include <dashio_conn.h>
#include <dashio_internals.h>

#define IDS "\"devType\":\"OtaTest\",\"manuID\":\"Test-Maker\",\"modelID\":\"Test-Model\""

/* ---- What the device sends ---- */

enum topic {
	ANNOUNCE, /* To the Dash server's announce topic */
	DATA,     /* To the Dash server's data topic, in reply to a message from it */
	TCP,      /* To a TCP client */
	EVERYONE, /* To every connection */
};

struct sent {
	enum topic topic;
	bool reaches_tcp;
	char text[320];
};

K_MSGQ_DEFINE(sent_q, sizeof(struct sent), 32, 4);

static void outbound(const struct zbus_channel *chan)
{
	struct net_buf *buf = *(struct net_buf *const *)zbus_chan_const_msg(chan);
	const struct dashio_tx_meta *meta = dashio_tx_meta(buf);
	struct sent s = {.reaches_tcp = (meta->target_mask & DASHIO_TCP_CONN_BIT) != 0};

	snprintf(s.text, sizeof(s.text), "%.*s", (int)buf->len, (const char *)buf->data);
	if (strstr(s.text, "\tDATA\tOTA\t") == NULL) {
		return;
	}
	if (meta->to.connection == DASHIO_ALL_CONN) {
		s.topic = EVERYONE;
	} else if (meta->to.connection == DASHIO_TCP_CONN) {
		s.topic = TCP;
	} else {
		zassert_true(dashio_conn_is_dash_server(&meta->to));
		zassert_true(meta->target_mask & DASHIO_DASH_SERVER_BITS);
		s.topic = (meta->to.connection_id.dash_msg_type == DASHIO_MQTT_MSG_ANNOUNCE)
				  ? ANNOUNCE
				  : DATA;
	}
	zassert_ok(k_msgq_put(&sent_q, &s, K_NO_WAIT));
}
ZBUS_LISTENER_DEFINE(ota_test_outbound, outbound);
ZBUS_CHAN_ADD_OBS(dashio_outbound_chan, ota_test_outbound, 0);

/* The device's next OTA message is "<kind>\t<rest>" and goes to @p topic */
static void expect(enum topic topic, const char *kind, const char *rest)
{
	char want[96];
	struct sent s;

	snprintf(want, sizeof(want), "\t%s\tDATA\tOTA\t%s\t%s", dashio_device_id(), kind, rest);
	zassert_ok(k_msgq_get(&sent_q, &s, K_SECONDS(2)), "no %s %s", kind, rest);
	zassert_mem_equal(s.text, want, strlen(want), "got %s", s.text);
	zassert_equal(s.topic, topic, "%s to topic %d", s.text, s.topic);
	if (topic == EVERYONE) {
		zassert_true(s.reaches_tcp, "%s reaches no TCP client", s.text);
	}
}

static void expect_json(enum topic topic, const char *kind, const char *field)
{
	struct sent s;
	char want[32];

	snprintf(want, sizeof(want), "\tOTA\t%s\t{", kind);
	zassert_ok(k_msgq_get(&sent_q, &s, K_SECONDS(2)), "no %s", kind);
	zassert_not_null(strstr(s.text, want), "got %s", s.text);
	zassert_not_null(strstr(s.text, field), "no %s in %s", field, s.text);
	zassert_equal(s.topic, topic, "%s to topic %d", s.text, s.topic);
}

static void expect_nothing(void)
{
	struct sent s;

	zassert_equal(k_msgq_get(&sent_q, &s, K_MSEC(300)), -EAGAIN, "got %s", s.text);
}

/* ---- What it's sent ---- */

static void feed(dashio_connection_type from, const char *kind, const char *rest)
{
	static dashio_rx_message_t parser;
	static char line[1024];

	snprintf(line, sizeof(line), "\t%s\tDATA\tOTA\t%s%s%s\n", dashio_device_id(), kind,
		 (rest[0] != '\0') ? "\t" : "", rest);
	dashio_rx_message_init(&parser);
	parser.dashio_connection = (dashio_connection_t){.connection = from};
	(void)dashio_rx_feed(&parser, line, strlen(line));
	dashio_rx_message_free(&parser);
}

/* A chunk from the server of len bytes, its hash right or not */
static void feed_chunk(int num, size_t len, bool good)
{
	static uint8_t chunk[256];
	static char b64[400];
	static char rest[512];
	size_t b64_len;

	/*
	 * The device asks for a chunk just before it frees the last one's buffer, its only one: no
	 * link is that fast, this is
	 */
	k_msleep(10);
	memset(chunk, num, len);
	zassert_ok(base64_encode(b64, sizeof(b64), &b64_len, chunk, len));
	snprintf(rest, sizeof(rest), "{\"chunkNum\":%d,\"hash\":\"%016llx\"}\t%s", num,
		 (unsigned long long)(fnv1a_hash((const char *)chunk, len) ^ (good ? 0 : 1)), b64);
	feed(DASHIO_MQTT_CONN, "SVR_UPD", rest);
}

/* ---- The end of an update ---- */

static atomic_t upgrade_requests;
static int64_t ended_reason;
static K_SEM_DEFINE(ended_sem, 0, 1);

int __wrap_boot_request_upgrade(int permanent)
{
	ARG_UNUSED(permanent);
	atomic_inc(&upgrade_requests);
	return -EIO;
}

static void events(const struct zbus_channel *chan)
{
	const struct dashio_app_event_msg *evt = zbus_chan_const_msg(chan);

	if (evt->event == DASHIO_APP_EVT_OTA_ENDED) {
		ended_reason = evt->value;
		k_sem_give(&ended_sem);
	}
}
ZBUS_LISTENER_DEFINE(ota_test_events, events);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, ota_test_events, 0);

static void *setup(void)
{
	zassert_true(dashio_init("OtaTest", "OTA test"));
	return NULL;
}

/* Each test starts with no update under way, and nothing unread */
static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	feed(DASHIO_TCP_CONN, "CANCEL", "");
	k_msleep(50);
	k_msgq_purge(&sent_q);
	k_sem_reset(&ended_sem);
}

ZTEST_SUITE(ota, NULL, setup, before, NULL, NULL);

/* ---- REQUEST INFO ---- */

ZTEST(ota, test_info_for_the_server)
{
	feed(DASHIO_MQTT_CONN, "REQUEST", "{\"action\":\"INFO\",\"appID\":\"dash-server\"}");
	expect(ANNOUNCE, "REQUEST",
	       "{\"appID\":\"dash-server\",\"action\":\"INFO\",\"fwVersion\":\"1.2.3+4\"");
	expect_nothing();
}

/* An app's, through the Dash server or not: answered where it came from, as before */
ZTEST(ota, test_info_for_an_app)
{
	feed(DASHIO_MQTT_CONN, "REQUEST", "{\"action\":\"INFO\",\"appID\":\"app-1\"}");
	expect(DATA, "REQUEST", "{\"appID\":\"app-1\",\"action\":\"INFO\"");
	feed(DASHIO_MQTT_CONN, "REQUEST", "{\"action\":\"INFO\"}");
	expect(DATA, "REQUEST", "{\"appID\":\"BRDCST\"");
	feed(DASHIO_TCP_CONN, "REQUEST", "{\"action\":\"INFO\",\"appID\":\"dash-server\"}");
	expect(TCP, "REQUEST", "{\"appID\":\"dash-server\"");
	expect_nothing();
}

/* ---- ERR ---- */

/* REQUEST DASH refused: the server hears why, and so do the apps */
ZTEST(ota, test_err_for_the_servers_request)
{
	feed(DASHIO_MQTT_CONN, "REQUEST",
	     "{\"action\":\"DASH\",\"devType\":\"Another\",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect(DATA, "ERR", "11\n");
	expect(ANNOUNCE, "ERR", "11\n");
	feed(DASHIO_MQTT_CONN, "REQUEST",
	     "{\"action\":\"DASH\"," IDS ",\"fwVersion\":\"1.2.3+4\",\"size\":300}");
	expect(DATA, "ERR", "12\n");
	expect(ANNOUNCE, "ERR", "12\n");
	/* Asked for by an app over TCP: still an update from the server */
	feed(DASHIO_TCP_CONN, "REQUEST",
	     "{\"action\":\"DASH\"," IDS ",\"fwVersion\":\"2.0.0\",\"size\":30000000}");
	expect(TCP, "ERR", "205\n");
	expect(ANNOUNCE, "ERR", "205\n");
	expect_nothing();
}

/* An update from the app isn't the server's: its ERR goes to the app only */
ZTEST(ota, test_err_for_an_app)
{
	feed(DASHIO_MQTT_CONN, "REQUEST",
	     "{\"action\":\"UPD\",\"devType\":\"Another\",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect(DATA, "ERR", "11\n");
	feed(DASHIO_TCP_CONN, "UPDATE", "{\"chunkNum\":1,\"hash\":\"0\"}\tAAAA");
	expect(TCP, "ERR", "");
	expect_nothing();
}

/* The server's firmware isn't newer */
ZTEST(ota, test_err_for_svr_info)
{
	feed(DASHIO_MQTT_CONN, "SVR_INFO", "{" IDS ",\"fwVersion\":\"1.0.0\",\"size\":300}");
	expect(DATA, "ERR", "12\n");
	expect(ANNOUNCE, "ERR", "12\n");
	expect_nothing();
}

/* The server has no such file or chunk: its code goes on as it is, and ends the update */
ZTEST(ota, test_err_from_the_server)
{
	feed(DASHIO_TCP_CONN, "REQUEST", "{\"action\":\"DASH\"," IDS "}");
	expect_json(ANNOUNCE, "SVR_INFO", "\"modelID\":\"Test-Model\"");
	feed(DASHIO_MQTT_CONN, "ERR", "206");
	expect(DATA, "ERR", "206\n");
	expect(ANNOUNCE, "ERR", "206\n");

	feed(DASHIO_MQTT_CONN, "REQUEST",
	     "{\"action\":\"DASH\"," IDS ",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":1");
	expect(DATA, "STATUS", "0.0\n");
	feed(DASHIO_MQTT_CONN, "ERR", "13");
	expect(DATA, "ERR", "13\n");
	expect(ANNOUNCE, "ERR", "13\n");
	expect_nothing();
	zassert_ok(k_sem_take(&ended_sem, K_NO_WAIT));
	zassert_equal(ended_reason, -EIO);
}

/* A chunk bad three times in a row ends the update */
ZTEST(ota, test_err_for_bad_chunks)
{
	feed(DASHIO_MQTT_CONN, "REQUEST",
	     "{\"action\":\"DASH\"," IDS ",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":1");
	expect(DATA, "STATUS", "0.0\n");
	for (int i = 0; i < 2; i++) {
		feed_chunk(1, 200, false);
		expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":1");
		expect(EVERYONE, "STATUS", "0.0\n");
	}
	feed_chunk(1, 200, false);
	expect(DATA, "ERR", "");
	expect(ANNOUNCE, "ERR", "");
	expect_nothing();
	zassert_ok(k_sem_take(&ended_sem, K_NO_WAIT));
	zassert_equal(ended_reason, -EIO);
}

/* ---- A whole update ---- */

/* The Dash apps name the version but not its size: SVR_INFO has it, and the update ends */
ZTEST(ota, test_update_without_a_size)
{
	atomic_clear(&upgrade_requests);
	feed(DASHIO_MQTT_CONN, "REQUEST", "{\"action\":\"DASH\"," IDS ",\"fwVersion\":\"2.0.0\"}");
	expect_json(ANNOUNCE, "SVR_INFO", "\"modelID\":\"Test-Model\"");
	expect_nothing();
	feed(DASHIO_MQTT_CONN, "SVR_INFO", "{" IDS ",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect_json(ANNOUNCE, "SVR_UPD", "\"fwVersion\":\"2.0.0\"");
	expect(EVERYONE, "STATUS", "0.0\n");
	feed_chunk(1, 200, true);
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":2");
	expect(EVERYONE, "STATUS", "66.7\n");
	feed_chunk(2, 100, true);
	expect(ANNOUNCE, "STATUS", "SUCCESS\n");
	expect(EVERYONE, "STATUS", "SUCCESS\n");
	zassert_ok(k_sem_take(&ended_sem, K_SECONDS(2)), "the image wasn't marked for MCUboot");
	zassert_equal(atomic_get(&upgrade_requests), 1);
	expect_nothing();
}

/* The device says what it runs and the largest chunk it takes; the server's answer is the size */
ZTEST(ota, test_chunk_size)
{
	feed(DASHIO_MQTT_CONN, "REQUEST", "{\"action\":\"DASH\"," IDS "}");
	expect_json(ANNOUNCE, "SVR_INFO", "\"fwVersion\":\"1.2.3+4\",\"chunkSize\":4096}");
	feed(DASHIO_MQTT_CONN, "SVR_INFO",
	     "{" IDS ",\"fwVersion\":\"2.0.0\",\"size\":300,\"numChunks\":2,\"chunkSize\":200,"
	     "\"sha256\":\"00\"}");
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":1,\"chunkSize\":200}");
	expect(EVERYONE, "STATUS", "0.0\n");
	feed_chunk(1, 200, true);
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":2,\"chunkSize\":200}");
	expect(EVERYONE, "STATUS", "66.7\n");

	/* A request with the version and size goes straight to the chunks */
	feed(DASHIO_MQTT_CONN, "REQUEST",
	     "{\"action\":\"DASH\"," IDS ",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":1,\"chunkSize\":4096}");
	expect(DATA, "STATUS", "0.0\n");
	expect_nothing();
}

/* An older server doesn't cut the file to size: its chunks are asked for by number alone */
ZTEST(ota, test_chunks_as_uploaded)
{
	feed(DASHIO_MQTT_CONN, "SVR_INFO", "{" IDS ",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":1}");
	expect(EVERYONE, "STATUS", "0.0\n");
	expect_nothing();
}

/* A chunk bigger than the device asked for doesn't fit */
ZTEST(ota, test_chunk_size_too_big)
{
	feed(DASHIO_MQTT_CONN, "SVR_INFO",
	     "{" IDS ",\"fwVersion\":\"2.0.0\",\"size\":30000,\"chunkSize\":4097}");
	expect(DATA, "ERR", "10\n");
	expect(ANNOUNCE, "ERR", "10\n");
	zassert_false(dashio_ota_in_progress());
}

/* ---- A download that stops ---- */

#define SVR_INFO_2_0_0(_size, _chunk_size, _sha256)                                                \
	"{" IDS ",\"fwVersion\":\"2.0.0\",\"size\":" #_size ",\"chunkSize\":" #_chunk_size         \
	",\"sha256\":\"" _sha256 "\"}"

/* As feed_chunk(), for one asked for by offset */
static void feed_chunk_at(int offset, int fill, size_t len)
{
	static uint8_t chunk[256];
	static char b64[400];
	static char rest[512];
	size_t b64_len;

	k_msleep(10);
	memset(chunk, fill, len);
	zassert_ok(base64_encode(b64, sizeof(b64), &b64_len, chunk, len));
	snprintf(rest, sizeof(rest), "{\"offset\":%d,\"hash\":\"%016llx\"}\t%s", offset,
		 (unsigned long long)fnv1a_hash((const char *)chunk, len), b64);
	feed(DASHIO_MQTT_CONN, "SVR_UPD", rest);
}

static void start_and_take_one_chunk(void)
{
	feed(DASHIO_MQTT_CONN, "REQUEST", "{\"action\":\"DASH\"," IDS ",\"fwVersion\":\"2.0.0\"}");
	expect_json(ANNOUNCE, "SVR_INFO", "\"chunkSize\":4096}");
	feed(DASHIO_MQTT_CONN, "SVR_INFO", SVR_INFO_2_0_0(300, 200, "aa"));
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":1,\"chunkSize\":200}");
	expect(EVERYONE, "STATUS", "0.0\n");
	feed_chunk(1, 200, true);
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":2,\"chunkSize\":200}");
	expect(EVERYONE, "STATUS", "66.7\n");
}

/* No chunk: the device asks again, then carries on by offset, at the size the server now gives */
ZTEST(ota, test_resume_after_a_timeout)
{
	atomic_clear(&upgrade_requests);
	start_and_take_one_chunk();
	zassert_true(dashio_ota_holds_broadcasts());
	k_sleep(K_SECONDS(15));
	expect_json(ANNOUNCE, "SVR_INFO", "\"chunkSize\":4096}");
	zassert_true(dashio_ota_in_progress());
	zassert_false(dashio_ota_holds_broadcasts());
	feed(DASHIO_MQTT_CONN, "SVR_INFO", SVR_INFO_2_0_0(300, 64, "aa"));
	expect_json(ANNOUNCE, "SVR_UPD", "\"offset\":200,\"chunkSize\":64}");
	expect(EVERYONE, "STATUS", "66.7\n");
	zassert_true(dashio_ota_holds_broadcasts());
	feed_chunk(2, 100, true); /* Later still */
	feed_chunk_at(136, 2, 64);
	expect_nothing();
	feed_chunk_at(200, 2, 64);
	expect_json(ANNOUNCE, "SVR_UPD", "\"offset\":264,\"chunkSize\":64}");
	expect(EVERYONE, "STATUS", "88.0\n");
	feed_chunk_at(264, 2, 36);
	expect(ANNOUNCE, "STATUS", "SUCCESS\n");
	expect(EVERYONE, "STATUS", "SUCCESS\n");
	zassert_ok(k_sem_take(&ended_sem, K_SECONDS(2)), "the image wasn't marked for MCUboot");
	zassert_equal(atomic_get(&upgrade_requests), 1);

	/* What's in the slot is the image: 200 bytes of the first chunk, 100 of the second */
	const struct flash_area *slot;
	uint8_t image[300];
	off_t start = 0;

	zassert_ok(flash_area_open(PARTITION_ID(slot1_partition), &slot));
#if defined(CONFIG_MCUBOOT_BOOTLOADER_MODE_SWAP_USING_OFFSET)
	struct flash_pages_info first;

	zassert_ok(flash_get_page_info_by_offs(slot->fa_dev, slot->fa_off, &first));
	start = first.size; /* This mode leaves the slot's first sector free */
#endif
	zassert_ok(flash_area_read(slot, start, image, sizeof(image)));
	flash_area_close(slot);
	for (size_t i = 0; i < sizeof(image); i++) {
		zassert_equal(image[i], (i < 200) ? 1 : 2, "byte %zu is %d", i, image[i]);
	}
}

/* The chunk was only slow: it's taken, and the answer to the device's question changes nothing */
ZTEST(ota, test_late_chunk)
{
	start_and_take_one_chunk();
	k_sleep(K_SECONDS(15));
	expect_json(ANNOUNCE, "SVR_INFO", "\"chunkSize\":4096}");
	feed_chunk(2, 64, true);
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":3,\"chunkSize\":200}");
	expect(EVERYONE, "STATUS", "88.0\n");
	zassert_true(dashio_ota_holds_broadcasts());
	feed(DASHIO_MQTT_CONN, "SVR_INFO", SVR_INFO_2_0_0(300, 200, "aa"));
	expect_nothing();
	zassert_true(dashio_ota_in_progress());
}

/* Connected again just before the limit: there's time to carry on, and a slow chunk is waited for
 */
ZTEST(ota, test_reconnected_near_the_limit)
{
	const dashio_connection_t mqtt = {.connection = DASHIO_MQTT_CONN};

	start_and_take_one_chunk();
	k_sleep(K_SECONDS(285));
	k_msgq_purge(&sent_q);
	dashio_app_event(DASHIO_APP_EVT_MQTT_CONNECTED, &mqtt, 0);
	expect_json(ANNOUNCE, "SVR_INFO", "\"chunkSize\":4096}");
	feed(DASHIO_MQTT_CONN, "SVR_INFO", SVR_INFO_2_0_0(300, 200, "aa"));
	expect_json(ANNOUNCE, "SVR_UPD", "\"offset\":200,\"chunkSize\":200}");
	expect(EVERYONE, "STATUS", "66.7\n");
	k_sleep(K_SECONDS(38));
	zassert_true(dashio_ota_in_progress());
	k_msgq_purge(&sent_q);
	feed_chunk_at(200, 2, 64);
	expect_json(ANNOUNCE, "SVR_UPD", "\"offset\":264,\"chunkSize\":200}");
	expect(EVERYONE, "STATUS", "88.0\n");
}

/* Connected again: the device doesn't wait out the timeout */
ZTEST(ota, test_resume_on_connecting)
{
	const dashio_connection_t mqtt = {.connection = DASHIO_MQTT_CONN};

	start_and_take_one_chunk();
	dashio_app_event(DASHIO_APP_EVT_MQTT_CONNECTED, &mqtt, 0);
	expect_json(ANNOUNCE, "SVR_INFO", "\"chunkSize\":4096}");
	feed(DASHIO_MQTT_CONN, "SVR_INFO", SVR_INFO_2_0_0(300, 200, "aa"));
	expect_json(ANNOUNCE, "SVR_UPD", "\"offset\":200,\"chunkSize\":200}");
	expect(EVERYONE, "STATUS", "66.7\n");
	expect_nothing();
}

/* Connecting with no update under way asks for nothing */
ZTEST(ota, test_no_resume_without_an_update)
{
	const dashio_connection_t mqtt = {.connection = DASHIO_MQTT_CONN};

	dashio_app_event(DASHIO_APP_EVT_MQTT_CONNECTED, &mqtt, 0);
	expect_nothing();
}

/* An older server sends the chunks as uploaded: by number, as before */
ZTEST(ota, test_resume_from_an_older_server)
{
	feed(DASHIO_MQTT_CONN, "SVR_INFO", "{" IDS ",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":1}");
	expect(EVERYONE, "STATUS", "0.0\n");
	feed_chunk(1, 200, true);
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":2}");
	expect(EVERYONE, "STATUS", "66.7\n");
	k_sleep(K_SECONDS(15));
	expect_json(ANNOUNCE, "SVR_INFO", "\"chunkSize\":4096}");
	feed(DASHIO_MQTT_CONN, "SVR_INFO", "{" IDS ",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":2}");
	expect(EVERYONE, "STATUS", "66.7\n");
	feed_chunk(1, 200, true); /* Sent twice */
	expect_nothing();
}

/* The file was replaced by another of the same version and size: from the start */
ZTEST(ota, test_no_resume_with_another_file)
{
	start_and_take_one_chunk();
	k_sleep(K_SECONDS(15));
	expect_json(ANNOUNCE, "SVR_INFO", "\"chunkSize\":4096}");
	feed(DASHIO_MQTT_CONN, "SVR_INFO", SVR_INFO_2_0_0(300, 200, "bb"));
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":1,\"chunkSize\":200}");
	expect(EVERYONE, "STATUS", "0.0\n");
	expect_nothing();
}

/* The server never answers: the update ends after 5 minutes, having asked all along */
ZTEST(ota, test_stalled_for_good)
{
	struct sent s;
	int asked = 0;

	start_and_take_one_chunk();
	k_sleep(K_SECONDS(290));
	zassert_true(dashio_ota_in_progress());
	zassert_equal(k_sem_take(&ended_sem, K_SECONDS(30)), 0);
	zassert_equal(ended_reason, -ETIMEDOUT);
	zassert_false(dashio_ota_in_progress());
	while (k_msgq_get(&sent_q, &s, K_NO_WAIT) == 0) {
		zassert_not_null(strstr(s.text, "\tSVR_INFO\t"), "got %s", s.text);
		asked++;
	}
	zassert_true(asked >= 9 && asked < 15, "asked %d times", asked);
}

/* An update from the app: the app sends the chunks again itself, so it ends at the timeout */
ZTEST(ota, test_app_update_times_out)
{
	feed(DASHIO_TCP_CONN, "REQUEST",
	     "{\"action\":\"UPD\"," IDS ",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect(TCP, "REQUEST", "");
	zassert_ok(k_sem_take(&ended_sem, K_SECONDS(15)));
	zassert_equal(ended_reason, -ETIMEDOUT);
	expect_nothing();
}

/* The server offers another version than the one asked for: refused, and then forgotten */
ZTEST(ota, test_another_version_offered)
{
	feed(DASHIO_MQTT_CONN, "REQUEST",
	     "{\"action\":\"DASH\"," IDS ",\"fwVersion\":\"2.0.0\",\"size\":0}");
	expect_json(ANNOUNCE, "SVR_INFO", "\"modelID\":\"Test-Model\"");
	feed(DASHIO_MQTT_CONN, "SVR_INFO", "{" IDS ",\"fwVersion\":\"2.1.0\",\"size\":300}");
	expect(DATA, "ERR", "12\n");
	expect(ANNOUNCE, "ERR", "12\n");
	zassert_false(dashio_ota_in_progress());

	/* Without a version: whatever the server offers */
	feed(DASHIO_MQTT_CONN, "REQUEST", "{\"action\":\"DASH\"," IDS "}");
	expect_json(ANNOUNCE, "SVR_INFO", "\"modelID\":\"Test-Model\"");
	feed(DASHIO_MQTT_CONN, "SVR_INFO", "{" IDS ",\"fwVersion\":\"2.1.0\",\"size\":300}");
	expect_json(ANNOUNCE, "SVR_UPD", "\"fwVersion\":\"2.1.0\"");
	expect(EVERYONE, "STATUS", "0.0\n");
	expect_nothing();
}

/* Each chunk's progress goes to the apps only; SUCCESS to the server too */
ZTEST(ota, test_update_from_the_server)
{
	atomic_clear(&upgrade_requests);
	feed(DASHIO_MQTT_CONN, "SVR_INFO", "{" IDS ",\"fwVersion\":\"2.0.0\",\"size\":300}");
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":1");
	expect(EVERYONE, "STATUS", "0.0\n");
	zassert_true(dashio_ota_in_progress());

	feed_chunk(1, 200, true);
	expect_json(ANNOUNCE, "SVR_UPD", "\"chunkNum\":2");
	expect(EVERYONE, "STATUS", "66.7\n");

	feed_chunk(2, 100, true);
	expect(ANNOUNCE, "STATUS", "SUCCESS\n");
	expect(EVERYONE, "STATUS", "SUCCESS\n");
	zassert_ok(k_sem_take(&ended_sem, K_SECONDS(2)), "the image wasn't marked for MCUboot");
	zassert_equal(atomic_get(&upgrade_requests), 1);
	expect_nothing();
}
