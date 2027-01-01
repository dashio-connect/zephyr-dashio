/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The external connection (dashio_conn.h): a connection defined outside the library, here the
 * loopback in loop_conn.c, is started by dashio_init(), gets replies and broadcasts, and hands
 * received messages to the handlers as coming from DASHIO_EXT_CONN. Then tasks between devices,
 * over it: a task's command for another device, another device's state running a remote trigger,
 * and its command running an app task, each with its hop count. Last, tasks loaded by the
 * firmware (dashio_tasks_load()), from a test thread and from a control's handler. And a join's
 * handshake between two devices (dashio_security.h), with the targets' PSA Crypto. And BUS
 * messages reaching the connection's handler from a secure source only, and its reply. Last, where
 * the clock's time came from (dashio_clock_source()), which a bus needs to serve it, and the
 * clock's entries set by the firmware.
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/clock.h>
#include <zephyr/ztest.h>

#include <dashio.h>
#include <dashio_conn.h>
#include <dashio_security.h>
#include <dashio_tasks.h>

#include "loop_conn.h"

static K_SEM_DEFINE(button_sem, 0, 1);
static dashio_connection_type button_from;

static void button_handler(const dashio_rx_msg_t *msg)
{
	button_from = msg->dashio_from_connection.connection;
	k_sem_give(&button_sem);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "B1", button_handler);

static struct loop_meta meta;

/* Wait up to ms for a message that starts with @p prefix, skipping others; false if none comes */
static bool wait_ms(const char *prefix, char *msg, size_t size, int ms)
{
	int64_t end = k_uptime_get() + ms;

	while (k_uptime_get() < end) {
		if (loop_next(msg, size, K_MSEC(50), &meta) &&
		    strncmp(msg, prefix, strlen(prefix)) == 0) {
			return true;
		}
	}
	return false;
}

static bool wait_for(const char *prefix, char *msg, size_t size)
{
	return wait_ms(prefix, msg, size, 2000);
}

static char prefix[96];
static char msg[512];

static void *setup(void)
{
	zassert_true(dashio_init("ExtTest", "Ext conn test"));
	return NULL;
}

ZTEST_SUITE(ext_conn, NULL, setup, NULL, NULL, NULL);

ZTEST(ext_conn, test_01_started)
{
	zassert_true(loop_started(), "dashio_init() didn't start the connection");
	zassert_true(dashio_connected(DASHIO_EXT_CONN), "no connected(): always connected");
	zassert_equal(strlen(dashio_device_id()), 12);
}

/* WHO's reply goes back on the connection it came in on */
ZTEST(ext_conn, test_02_who_reply)
{
	snprintf(prefix, sizeof(prefix), "\t%s\tWHO\tExtTest\tExt conn test\t", dashio_device_id());
	loop_feed("\tWHO\n");
	zassert_true(wait_for(prefix, msg, sizeof(msg)), "no WHO reply");

	/* No layout, no version (no VERSION file) and no security on this connection: only the
	 * device setup, with the product type, CLK, UPD, TSK and the bus handler's BUS */
	unsigned long setup = BIT(8) | BIT(16) | BIT(20) | BIT(21);
	char json[48];

	snprintf(json, sizeof(json), "{\"ds\":\"TEST%lu\"}\n", setup);
	zassert_str_equal(msg + strlen(prefix), json);
}

/* A control's message reaches its handler, from DASHIO_EXT_CONN */
ZTEST(ext_conn, test_03_to_handler)
{
	char cmd[64];

	k_sem_reset(&button_sem);
	snprintf(cmd, sizeof(cmd), "\t%s\tBTTN\tB1\n", dashio_device_id());
	loop_feed(cmd);
	zassert_ok(k_sem_take(&button_sem, K_SECONDS(2)), "the handler didn't run");
	zassert_equal(button_from, DASHIO_EXT_CONN);
}

/* One for another device doesn't */
ZTEST(ext_conn, test_04_other_device)
{
	k_sem_reset(&button_sem);
	loop_feed("\t000000000000\tBTTN\tB1\n");
	zassert_equal(k_sem_take(&button_sem, K_MSEC(300)), -EAGAIN);
}

/* A state the device sends reaches every connection, this one included */
ZTEST(ext_conn, test_05_broadcast)
{
	snprintf(prefix, sizeof(prefix), "\t%s\tDIAL\tD1\t21.5\n", dashio_device_id());
	zassert_ok(dashio_send_dial("D1", 21.5f));
	zassert_true(wait_for(prefix, msg, sizeof(msg)), "no DIAL");
}

/* ============================ Tasks between devices ============================ */

/* The switch: its SW button's state commands the relay's R1 */
#define SW_BUTTON                                                                                  \
	"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"SW\"},\"nodes\":["                               \
	"{\"op\":\"input\"},{\"op\":\"match\",\"in\":[0],\"text\":\"ON\"},"                        \
	"{\"op\":\"const\",\"value\":1},"                                                          \
	"{\"op\":\"send\",\"in\":[2,1],\"dev\":\"RELAY1\",\"type\":\"BTTN\",\"id\":\"R1\"}]}"
/* ... and the relay's R1 state sets its LED */
#define SW_LED                                                                                     \
	"{\"trigger\":{\"dev\":\"RELAY1\",\"type\":\"BTTN\",\"id\":\"R1\"},\"nodes\":["            \
	"{\"op\":\"input\"},{\"op\":\"match\",\"in\":[0],\"text\":\"ON\"},"                        \
	"{\"op\":\"const\",\"value\":1},"                                                          \
	"{\"op\":\"set\",\"in\":[2,1],\"type\":\"BTTN\",\"id\":\"LED\"}]}"
/* A relay of its own, R2: another device's command, as from the app, says where it came from */
#define RELAY                                                                                      \
	"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"R2\",\"from\":\"app\"},\"nodes\":["              \
	"{\"op\":\"source\"},{\"op\":\"const\",\"value\":1},"                                      \
	"{\"op\":\"set\",\"in\":[1,0],\"type\":\"TEXT\",\"id\":\"SRC\"},"                          \
	"{\"op\":\"input\"},{\"op\":\"match\",\"in\":[3],\"text\":\"ON\"},"                        \
	"{\"op\":\"set\",\"in\":[1,4],\"type\":\"BTTN\",\"id\":\"R2\"}]}"

static void tsk_send(const char *fields)
{
	char cmd[1024];

	snprintf(cmd, sizeof(cmd), "\t%s\tDATA\tTSK\t%s\n", dashio_device_id(), fields);
	loop_feed(cmd);
}

/* The reply to a DATA TSK message: its kind and what follows */
static bool tsk_reply(const char *kind, char *msg, size_t size)
{
	snprintf(prefix, sizeof(prefix), "\t%s\tDATA\tTSK\t%s", dashio_device_id(), kind);
	return wait_for(prefix, msg, size);
}

ZTEST(ext_conn, test_06_tasks_info)
{
	tsk_send("REQUEST\t{\"action\":\"INFO\"}");
	zassert_true(tsk_reply("REQUEST", msg, sizeof(msg)), "no INFO");
	zassert_not_null(strstr(msg, "\"send\""), "%s", msg);
	zassert_not_null(strstr(msg, "\"types\":[\"REMOTE\",\"CLOCK\"]"), "%s", msg);
	zassert_not_null(strstr(msg, "\"maxClock\":8"), "%s", msg);
}

ZTEST(ext_conn, test_07_tasks_upload)
{
	const char *tasks[] = {SW_BUTTON, SW_LED, RELAY};
	char fields[600];
	struct dashio_remote_ctrl wanted[2];

	snprintf(fields, sizeof(fields), "REQUEST\t{\"action\":\"UPD\",\"numChunks\":%zu}",
		 ARRAY_SIZE(tasks));
	tsk_send(fields);
	zassert_true(tsk_reply("REQUEST", msg, sizeof(msg)), "no REQUEST reply");
	for (size_t i = 0; i < ARRAY_SIZE(tasks); i++) {
		/*
		 * Each after the device asks for it, as the app sends them. It asks before its
		 * handler frees the chunk's payload (one at a time): no link is that fast, this is.
		 */
		k_sleep(K_MSEC(10));
		snprintf(fields, sizeof(fields), "UPDATE\t{\"chunkNum\":%zu}\t%s", i + 1, tasks[i]);
		tsk_send(fields);
		zassert_true(tsk_reply("", msg, sizeof(msg)), "no reply to chunk %zu", i + 1);
		zassert_not_null(
			strstr(msg, (i + 1 < ARRAY_SIZE(tasks)) ? "\tUPDATE\t" : "\tSTATUS\t"),
			"chunk %zu: %s", i + 1, msg);
	}
	zassert_not_null(strstr(msg, "SUCCESS"), "%s", msg);

	zassert_equal(dashio_remote_wanted(wanted, ARRAY_SIZE(wanted)), 1);
	zassert_str_equal(wanted[0].device_id, "RELAY1");
	zassert_equal(wanted[0].control_type, DASHIO_CONTROL_BUTTON);
	zassert_str_equal(wanted[0].control_id, "R1");
}

/* SW's state goes ON: the relay's R1 gets a command, at hop 1 */
ZTEST(ext_conn, test_08_send)
{
	zassert_ok(dashio_send_button("SW", DASHIO_BUTTON_ON));
	zassert_true(wait_for("\tRELAY1\tBTTN\tR1\tON\n", msg, sizeof(msg)), "no command");
	zassert_true(meta.command);
	zassert_equal(meta.hops, 1);
}

/* The relay's state: the LED shows it at hop 3, once for each change */
ZTEST(ext_conn, test_09_remote_state)
{
	const char *on = "\tRELAY1\tBTTN\tR1\tON\n";

	snprintf(prefix, sizeof(prefix), "\t%s\tBTTN\tLED\tON", dashio_device_id());
	zassert_ok(dashio_remote_state(on, strlen(on), 2));
	zassert_true(wait_for(prefix, msg, sizeof(msg)), "no LED");
	zassert_false(meta.command);
	zassert_equal(meta.hops, 3);

	zassert_ok(dashio_remote_state(on, strlen(on), 2)); /* No change */
	zassert_false(wait_ms(prefix, msg, sizeof(msg), 300), "ran again");

	zassert_equal(dashio_remote_state("\tRELAY2\tBTTN\tR1\tON\n", 20, 2), -ENOENT);
	zassert_equal(dashio_remote_state("RELAY1\tBTTN\tR1\tON\n", 18, 2), -EINVAL);
	zassert_equal(dashio_remote_state("\tRELAY1\tBTTN", 12, 2), -EINVAL);

	/* At hop 4 it's kept, but runs nothing */
	snprintf(prefix, sizeof(prefix), "\t%s\tBTTN\tLED\t", dashio_device_id());
	zassert_ok(dashio_remote_state("\tRELAY1\tBTTN\tR1\tOFF\n", 20, 4));
	zassert_false(wait_ms(prefix, msg, sizeof(msg), 300), "ran at hop 4");
}

/* Another device's command runs the app task, which says "remote", at its hop count + 1 */
ZTEST(ext_conn, test_10_remote_command)
{
	char cmd[64];

	snprintf(cmd, sizeof(cmd), "\t%s\tBTTN\tR2\tON\n", dashio_device_id());
	loop_feed_remote(cmd, 1);
	snprintf(prefix, sizeof(prefix), "\t%s\tTEXT\tSRC\tremote", dashio_device_id());
	zassert_true(wait_for(prefix, msg, sizeof(msg)), "no SRC");
	zassert_equal(meta.hops, 2);
	snprintf(prefix, sizeof(prefix), "\t%s\tBTTN\tR2\tON", dashio_device_id());
	zassert_true(wait_for(prefix, msg, sizeof(msg)), "no R2");
	zassert_equal(meta.hops, 2);

	/* The app's own press: not remote, and the output at hop 1 */
	snprintf(cmd, sizeof(cmd), "\t%s\tBTTN\tR2\n", dashio_device_id());
	loop_feed(cmd);
	snprintf(prefix, sizeof(prefix), "\t%s\tTEXT\tSRC\tapp", dashio_device_id());
	zassert_true(wait_for(prefix, msg, sizeof(msg)), "no SRC");
	zassert_equal(meta.hops, 1);
}

/* Anything but a control's command from another device is dropped */
ZTEST(ext_conn, test_11_remote_not_command)
{
	snprintf(prefix, sizeof(prefix), "\t%s\tWHO\t", dashio_device_id());
	loop_feed_remote("\tWHO\n", 1);
	zassert_false(wait_ms(prefix, msg, sizeof(msg), 300), "WHO from another device answered");
}

/* ============================ Tasks from the firmware ============================ */

/* A call the device doesn't have: refused with 505 */
#define BAD_CALL                                                                                   \
	"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B2\"},\"nodes\":["                               \
	"{\"op\":\"const\",\"value\":1},{\"op\":\"call\",\"in\":[0],\"name\":\"nobody\"}]}"

/* The stored tasks, as the app reads them back: chunk @p n's reply */
static bool tsk_get(int n, char *msg, size_t size)
{
	char fields[48];

	snprintf(fields, sizeof(fields), "GET\t{\"chunkNum\":%d}", n);
	tsk_send(fields);
	return tsk_reply("GET", msg, size);
}

/* Loaded, stored and read back as the app's are; a refused set leaves the tasks as they were */
ZTEST(ext_conn, test_12_load)
{
	const char *one[] = {SW_BUTTON};
	const char *refused[] = {SW_BUTTON, BAD_CALL};
	const char *empty[] = {""};
	const char *many[CONFIG_DASHIO_TASK_MAX_TASKS + 1];
	int code = -1;

	zassert_ok(dashio_tasks_load(one, ARRAY_SIZE(one), &code));
	zassert_equal(code, 0);
	zassert_equal(dashio_task_count(), 1);
	zassert_equal(dashio_remote_wanted(NULL, 0), 0, "a remote trigger left from the upload");
	zassert_true(tsk_get(1, msg, sizeof(msg)), "no GET reply");
	zassert_not_null(strstr(msg, "\"numChunks\":1"), "%s", msg);
	zassert_not_null(strstr(msg, SW_BUTTON), "%s", msg);

	zassert_equal(dashio_tasks_load(refused, ARRAY_SIZE(refused), &code), -EINVAL);
	zassert_equal(code, 505);
	zassert_equal(dashio_task_count(), 1);
	zassert_true(tsk_get(1, msg, sizeof(msg)), "no GET reply");
	zassert_not_null(strstr(msg, "\"numChunks\":1"), "%s", msg);
	zassert_not_null(strstr(msg, SW_BUTTON), "%s", msg);

	for (size_t i = 0; i < ARRAY_SIZE(many); i++) {
		many[i] = SW_BUTTON;
	}
	zassert_equal(dashio_tasks_load(many, ARRAY_SIZE(many), &code), -E2BIG);
	zassert_equal(code, 503);
	zassert_equal(dashio_tasks_load(empty, 1, &code), -EINVAL);
	zassert_equal(code, 500);
	zassert_equal(dashio_tasks_load(NULL, 1, NULL), -EINVAL);
	zassert_equal(dashio_task_count(), 1);
}

/* Loaded tasks run: the switch's and the relay's again, SW's state commanding R1 */
ZTEST(ext_conn, test_13_load_runs)
{
	const char *tasks[] = {SW_BUTTON, SW_LED, RELAY};

	zassert_ok(dashio_tasks_load(tasks, ARRAY_SIZE(tasks), NULL));
	zassert_equal(dashio_task_count(), 3);
	zassert_equal(dashio_remote_wanted(NULL, 0), 1);
	zassert_ok(dashio_send_button("SW", DASHIO_BUTTON_OFF));
	zassert_true(wait_for("\tRELAY1\tBTTN\tR1\tOFF\n", msg, sizeof(msg)), "no command");
	zassert_equal(meta.hops, 1);
}

/* From a control's handler, which runs on the library's own queue: no tasks left */
static K_SEM_DEFINE(clear_sem, 0, 1);
static int clear_err = 1;

static void clear_handler(const dashio_rx_msg_t *msg)
{
	ARG_UNUSED(msg);
	clear_err = dashio_tasks_load(NULL, 0, NULL);
	k_sem_give(&clear_sem);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "CLEAR", clear_handler);

ZTEST(ext_conn, test_14_load_from_handler)
{
	char cmd[64];

	snprintf(cmd, sizeof(cmd), "\t%s\tBTTN\tCLEAR\n", dashio_device_id());
	loop_feed(cmd);
	zassert_ok(k_sem_take(&clear_sem, K_SECONDS(2)), "the handler didn't run");
	zassert_ok(clear_err);
	zassert_equal(dashio_task_count(), 0);
	zassert_equal(dashio_remote_wanted(NULL, 0), 0);
	zassert_true(tsk_get(1, msg, sizeof(msg)), "no GET reply");
	zassert_not_null(strstr(msg, "\"numChunks\":0"), "%s", msg);
}

/* ============================ A join's handshake ============================ */

/*
 * A member admitting a new device, as a secure bus does it: the handshake in bytes, the new
 * device's install code its password (no S2 key here), the bus key sent over the session
 */
ZTEST(ext_conn, test_15_join_handshake)
{
	static struct dash_sec_session admitter, joiner;
	const char *code = "K7Q2-M9XD-44TR";
	struct dash_sec_password pw = {(const uint8_t *)code, strlen(code)};
	uint8_t nonce_i[DASH_SEC_NONCE_LEN], pub_i[DASH_SEC_PUB_KEY_LEN];
	uint8_t nonce_r[DASH_SEC_NONCE_LEN], pub_r[DASH_SEC_PUB_KEY_LEN], tag[DASH_SEC_TAG_LEN];
	uint8_t aad[48], bus_key[33], cipher[33], back[33], gcm[DASH_SEC_GCM_TAG_LEN];
	uint64_t counter;
	int matched;
	int aad_len = dash_sec_aad("NEWDEV", aad, sizeof(aad));

	zassert_false(dashio_sec_s2_active());
	zassert_ok(dash_sec_initiator_start(&admitter, nonce_i, pub_i));
	zassert_ok(dashio_sec_join_respond(&joiner, nonce_i, pub_i, &pw, 1, nonce_r, pub_r));
	zassert_ok(dash_sec_initiator_finish(&admitter, nonce_r, pub_r, pw.password, pw.len, tag));
	zassert_true(dashio_sec_join_verify(&joiner, tag, &pw, 1, &matched));
	zassert_equal(matched, 0);

	for (size_t i = 0; i < sizeof(bus_key); i++) {
		bus_key[i] = (uint8_t)(i + 1);
	}
	zassert_ok(dash_sec_encrypt_bytes(&admitter, aad, aad_len, bus_key, sizeof(bus_key), cipher,
					  gcm, &counter));
	zassert_equal(dash_sec_decrypt_bytes(&joiner, aad, aad_len, counter, gcm, cipher,
					     sizeof(cipher), back),
		      sizeof(back));
	zassert_mem_equal(back, bus_key, sizeof(bus_key));
	zassert_equal(dash_sec_decrypt_bytes(&joiner, aad, aad_len, counter, gcm, cipher,
					     sizeof(cipher), back),
		      -EALREADY);

	/* The joiner's reply authenticates the admitter's session */
	zassert_false(dash_sec_is_authenticated(&admitter));
	zassert_ok(
		dash_sec_encrypt_bytes(&joiner, aad, aad_len, bus_key, 1, cipher, gcm, &counter));
	zassert_equal(
		dash_sec_decrypt_bytes(&admitter, aad, aad_len, counter, gcm, cipher, 1, back), 1);
	zassert_true(dash_sec_is_authenticated(&admitter));

	/* S1's built-in key never joins */
	zassert_ok(dash_sec_initiator_start(&admitter, nonce_i, pub_i));
	zassert_ok(dashio_sec_join_respond(&joiner, nonce_i, pub_i, &pw, 1, nonce_r, pub_r));
	zassert_ok(dash_sec_initiator_finish(&admitter, nonce_r, pub_r,
					     (const uint8_t *)DASH_SEC_DEFAULT_KEY,
					     DASH_SEC_DEFAULT_KEY_LEN, tag));
	zassert_false(dashio_sec_join_verify(&joiner, tag, &pw, 1, NULL));
}

/* BUS messages: the connection's handler, which only a secure source reaches */
static K_SEM_DEFINE(bus_sem, 0, 1);
static char bus_sub[16];
static char bus_args[DASHIO_BUS_MAX_ARGS][24];
static uint8_t bus_argc;
static dashio_connection_type bus_from;

static void bus_handler(const dashio_rx_msg_t *msg)
{
	snprintf(bus_sub, sizeof(bus_sub), "%s", msg->control_id ? msg->control_id : "");
	bus_argc = msg->control_data.bus.argc;
	for (size_t i = 0; i < bus_argc; i++) {
		snprintf(bus_args[i], sizeof(bus_args[i]), "%s", msg->control_data.bus.args[i]);
	}
	bus_from = msg->dashio_from_connection.connection;
	k_sem_give(&bus_sem);
}
DASHIO_BUS_HANDLER_DEFINE(test, bus_handler);

/* Feed a message as if it came from @p type, decrypted or not */
static void feed_from(dashio_connection_type type, bool encrypted, const char *data)
{
	static dashio_rx_message_t parser;

	dashio_rx_message_init(&parser);
	parser.dashio_connection = (dashio_connection_t){.connection = type};
	parser.encrypted = encrypted;
	(void)dashio_rx_feed(&parser, data, strlen(data));
	dashio_rx_message_free(&parser);
}

ZTEST(ext_conn, test_16_bus_from_secure_source)
{
	char cmd[96];

	snprintf(cmd, sizeof(cmd), "\t%s\tBUS\tADMIT\tA1B2C3D4E5F6\tpass word\n",
		 dashio_device_id());
	k_sem_reset(&bus_sem);
	feed_from(DASHIO_BLE_PERIPHERAL_CONN, true, cmd); // Decrypted, from an ENC message
	zassert_ok(k_sem_take(&bus_sem, K_SECONDS(2)), "BUS from an ENC message not handled");
	zassert_str_equal(bus_sub, "ADMIT");
	zassert_equal(bus_argc, 2);
	zassert_str_equal(bus_args[0], "A1B2C3D4E5F6");
	zassert_str_equal(bus_args[1], "pass word");
	zassert_equal(bus_from, DASHIO_BLE_PERIPHERAL_CONN);

	snprintf(cmd, sizeof(cmd), "\t%s\tBUS\n", dashio_device_id());
	feed_from(DASHIO_MQTT_CONN, false, cmd); // The Dash server
	zassert_ok(k_sem_take(&bus_sem, K_SECONDS(2)), "BUS from the Dash server not handled");
	zassert_str_equal(bus_sub, "");
	zassert_equal(bus_argc, 0);
	zassert_equal(bus_from, DASHIO_MQTT_CONN);
}

ZTEST(ext_conn, test_17_bus_plain_dropped)
{
	char cmd[64];

	snprintf(cmd, sizeof(cmd), "\t%s\tBUS\tLEAVE\n", dashio_device_id());
	k_sem_reset(&bus_sem);
	feed_from(DASHIO_BLE_PERIPHERAL_CONN, false, cmd); // Plain text, even when authenticated
	feed_from(DASHIO_TCP_CONN, false, cmd);
	feed_from(DASHIO_SERIAL_CONN, false, cmd);
	loop_feed(cmd); // The bus itself
	loop_feed_remote(cmd, 0);
	zassert_equal(k_sem_take(&bus_sem, K_MSEC(500)), -EAGAIN, "plain BUS reached the handler");
}

/* dashio_send_to(): to that connection only, never a broadcast */
ZTEST(ext_conn, test_18_send_to)
{
	char reply[64];
	int len = snprintf(reply, sizeof(reply), "\t%s\tBUS\tNONE\t0\n", dashio_device_id());
	dashio_connection_t other = {.connection = DASHIO_BLE_PERIPHERAL_CONN};
	dashio_connection_t ext;

	dashio_conn_ext_init(&ext);
	zassert_equal(dashio_send_to(NULL, reply, len), -EINVAL);
	zassert_equal(dashio_send_to(&ext, reply, 0), -EINVAL);

	zassert_ok(dashio_send_to(&other, reply, len));
	zassert_false(wait_ms(reply, msg, sizeof(msg), 300),
		      "sent to another connection reached ext");

	zassert_ok(dashio_send_to(&ext, reply, len));
	zassert_true(wait_for(reply, msg, sizeof(msg)), "dashio_send_to() didn't reach ext");
}

/* Where the clock's time came from: the application, its precise setter, and the Dash app's CLK */
ZTEST(ext_conn, test_19_clock_source)
{
	const struct timespec gnss = {.tv_sec = 1798479000, .tv_nsec = 500000000};
	struct timespec bad = {.tv_sec = 1798479000, .tv_nsec = 1000000000};
	struct timespec now;
	char cmd[64];

	if (!dashio_clock_valid()) {
		zassert_equal(dashio_clock_source(), DASHIO_CLOCK_SOURCE_NONE);
	}
	zassert_equal(dashio_clock_set_from(NULL, DASHIO_CLOCK_SOURCE_GNSS), -EINVAL);
	zassert_equal(dashio_clock_set_from(&bad, DASHIO_CLOCK_SOURCE_GNSS), -EINVAL);
	bad.tv_nsec = -1;
	zassert_equal(dashio_clock_set_from(&bad, DASHIO_CLOCK_SOURCE_GNSS), -EINVAL);
	bad = (struct timespec){.tv_sec = 1000};
	zassert_equal(dashio_clock_set_from(&bad, DASHIO_CLOCK_SOURCE_GNSS), -EINVAL);
	zassert_equal(dashio_clock_set_from(&gnss, DASHIO_CLOCK_SOURCE_NONE), -EINVAL);

	zassert_ok(dashio_clock_set_from(&gnss, DASHIO_CLOCK_SOURCE_GNSS));
	zassert_equal(dashio_clock_source(), DASHIO_CLOCK_SOURCE_GNSS);
	zassert_ok(sys_clock_gettime(SYS_CLOCK_REALTIME, &now));
	zassert_true(now.tv_sec == gnss.tv_sec ||
			     (now.tv_sec == gnss.tv_sec + 1 && now.tv_nsec < gnss.tv_nsec),
		     "the clock has %lld.%09ld", (long long)now.tv_sec, now.tv_nsec);

	zassert_ok(dashio_clock_set(1798479100));
	zassert_equal(dashio_clock_source(), DASHIO_CLOCK_SOURCE_FIRMWARE);

	snprintf(cmd, sizeof(cmd), "\t%s\tCLK\t1798479200\n", dashio_device_id());
	snprintf(prefix, sizeof(prefix), "\t%s\tCLK\n", dashio_device_id());
	loop_feed(cmd);
	zassert_true(wait_for(prefix, msg, sizeof(msg)), "no CLK back to the app");
	zassert_equal(dashio_clock_source(), DASHIO_CLOCK_SOURCE_APP);
}

/* The TMR listing as the app reads it, one entry per line, the fields after TMR */
static void tmr_list(char *out, size_t size)
{
	char cmd[64];
	size_t used = 0;

	snprintf(cmd, sizeof(cmd), "\t%s\tTMR\n", dashio_device_id());
	snprintf(prefix, sizeof(prefix), "\t%s\tTMR\t", dashio_device_id());
	loop_feed(cmd);
	out[0] = '\0';
	while (wait_for(prefix, msg, sizeof(msg))) {
		const char *fields = msg + strlen(prefix);

		used += snprintf(out + used, size - used, "%s", fields);
		if (strncmp(fields, "END", 3) == 0 || used >= size) {
			return;
		}
	}
	zassert_unreachable("no END in the TMR listing: %s", out);
}

static K_SEM_DEFINE(clock_sem, 0, 1);
static int clock_count_in_handler;

static void clock_handler(const dashio_rx_msg_t *msg)
{
	ARG_UNUSED(msg);
	clock_count_in_handler = dashio_tasks_clock_count(); /* On the DCM's queue: straight away */
	k_sem_give(&clock_sem);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "B2", clock_handler);

/* The clock's entries set by the firmware (dashio_tasks.h), as the app's TMR messages list them */
ZTEST(ext_conn, test_20_clock_entries)
{
	char listed[256];
	char cmd[64];

	zassert_equal(dashio_tasks_clock_count(), 0);
	zassert_ok(dashio_tasks_clock_set_alert("WAKE", "06:30", "40123"));
	zassert_ok(dashio_tasks_clock_set_interval("OFF", 120, false));
	zassert_ok(dashio_tasks_clock_set_interval("BEAT", 600, true));
	zassert_ok(dashio_tasks_clock_set_zone("NZST-12NZDT,M9.5.0,M4.1.0/3"));
	zassert_equal(dashio_tasks_clock_count(), 3);
	tmr_list(listed, sizeof(listed));
	zassert_true(strncmp(listed, "BEAT\tINT\t600\tREPEAT\tRUN\t", 24) == 0, "%s", listed);
	zassert_not_null(strstr(listed, "\nOFF\tINT\t120\tONCE\tSTOP\t0\n"), "%s", listed);
	zassert_not_null(strstr(listed,
				"\nWAKE\tAT\t06:30\t01234\nTZ\tNZST-12NZDT,M9.5.0,M4.1.0/3\n"
				"END\n"),
			 "%s", listed);

	/* Refused, and nothing changed */
	zassert_equal(dashio_tasks_clock_set_alert("X", "6:30", "0"), -EINVAL);
	zassert_equal(dashio_tasks_clock_set_alert("X", "06:30", "7"), -EINVAL);
	zassert_equal(dashio_tasks_clock_set_alert(NULL, "06:30", "0"), -EINVAL);
	zassert_equal(dashio_tasks_clock_set_alert("X", "06:30", NULL), -EINVAL);
	zassert_equal(dashio_tasks_clock_set_interval("X", 0, true), -EINVAL);
	zassert_equal(dashio_tasks_clock_set_interval("X", 86401, true), -EINVAL);
	zassert_equal(dashio_tasks_clock_set_interval("END", 5, true), -EINVAL);
	zassert_equal(dashio_tasks_clock_set_interval("A\tB", 5, true), -EINVAL);
	zassert_equal(dashio_tasks_clock_set_interval("TOOLONGID", 5, true), -EINVAL);
	zassert_equal(dashio_tasks_clock_set_zone("Pacific/Auckland"), -EINVAL);
	zassert_equal(dashio_tasks_clock_set_zone(NULL), -EINVAL);
	zassert_equal(dashio_tasks_clock_start("WAKE", 0), -EINVAL, "an alert doesn't start");
	zassert_equal(dashio_tasks_clock_start("NONE", 0), -ENOENT);
	zassert_equal(dashio_tasks_clock_stop("NONE"), -ENOENT);
	zassert_equal(dashio_tasks_clock_delete("NONE"), -ENOENT);
	zassert_equal(dashio_tasks_clock_count(), 3);

	/* Started for its own time, or for another this time; stopped */
	zassert_ok(dashio_tasks_clock_start("OFF", 0));
	tmr_list(listed, sizeof(listed));
	zassert_not_null(strstr(listed, "\nOFF\tINT\t120\tONCE\tRUN\t"), "%s", listed);
	zassert_ok(dashio_tasks_clock_stop("OFF"));
	zassert_ok(dashio_tasks_clock_start("OFF", 30));
	zassert_ok(dashio_tasks_clock_stop("OFF"));
	tmr_list(listed, sizeof(listed));
	zassert_not_null(strstr(listed, "\nOFF\tINT\t120\tONCE\tSTOP\t0\n"), "%s", listed);

	/* From a control's handler, on the DCM's queue */
	snprintf(cmd, sizeof(cmd), "\t%s\tBTTN\tB2\n", dashio_device_id());
	loop_feed(cmd);
	zassert_ok(k_sem_take(&clock_sem, K_SECONDS(2)), "no B2");
	zassert_equal(clock_count_in_handler, 3);

	/* Full: a new one is refused, a change still fits */
	for (int n = 0; dashio_tasks_clock_count() < CONFIG_DASHIO_TASK_CLOCK_ENTRIES; n++) {
		char id[8];

		snprintf(id, sizeof(id), "E%d", n);
		zassert_ok(dashio_tasks_clock_set_interval(id, 60, false));
	}
	zassert_equal(dashio_tasks_clock_set_interval("MORE", 60, false), -ENOSPC);
	zassert_ok(dashio_tasks_clock_set_alert("WAKE", "07:15:30", "56"));

	/* Deleted, and the zone back to UTC */
	tmr_list(listed, sizeof(listed));
	for (char *line = listed; *line != '\0';) {
		char *tab = strchr(line, '\t');
		char *end = strchr(line, '\n');

		if (tab != NULL && end != NULL && strncmp(line, "TZ\t", 3) != 0) {
			*tab = '\0';
			zassert_ok(dashio_tasks_clock_delete(line), "%s", line);
		}
		line = (end != NULL) ? end + 1 : line + strlen(line);
	}
	zassert_ok(dashio_tasks_clock_set_zone(""));
	zassert_equal(dashio_tasks_clock_count(), 0);
	tmr_list(listed, sizeof(listed));
	zassert_str_equal(listed, "END\n");
}
