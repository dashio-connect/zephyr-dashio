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
 * and its command running an app task, each with its hop count.
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include <dashio.h>
#include <dashio_conn.h>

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
	zassert_not_null(strstr(msg, "\"types\":[\"REMOTE\"]"), "%s", msg);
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
