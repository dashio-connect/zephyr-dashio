/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The external connection (dashio_conn.h): a connection defined outside the library, here the
 * loopback in loop_conn.c, is started by dashio_init(), gets replies and broadcasts, and hands
 * received messages to the handlers as coming from DASHIO_EXT_CONN.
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

/* Wait for a message that starts with @p prefix, skipping others; false if none comes */
static bool wait_for(const char *prefix, char *msg, size_t size)
{
	int64_t end = k_uptime_get() + 2000;

	while (k_uptime_get() < end) {
		if (loop_next(msg, size, K_MSEC(100)) &&
		    strncmp(msg, prefix, strlen(prefix)) == 0) {
			return true;
		}
	}
	return false;
}

static char prefix[64];
static char msg[512];

static void *setup(void)
{
	zassert_true(dashio_init("ExtTest", "Ext conn test"));
	return NULL;
}

ZTEST_SUITE(ext_conn, NULL, setup, NULL, NULL, NULL);

ZTEST(ext_conn, test_1_started)
{
	zassert_true(loop_started(), "dashio_init() didn't start the connection");
	zassert_true(dashio_connected(DASHIO_EXT_CONN), "no connected(): always connected");
	zassert_equal(strlen(dashio_device_id()), 12);
}

/* WHO's reply goes back on the connection it came in on */
ZTEST(ext_conn, test_2_who_reply)
{
	snprintf(prefix, sizeof(prefix), "\t%s\tWHO\tExtTest\tExt conn test\t", dashio_device_id());
	loop_feed("\tWHO\n");
	zassert_true(wait_for(prefix, msg, sizeof(msg)), "no WHO reply");
}

/* A control's message reaches its handler, from DASHIO_EXT_CONN */
ZTEST(ext_conn, test_3_to_handler)
{
	char cmd[64];

	k_sem_reset(&button_sem);
	snprintf(cmd, sizeof(cmd), "\t%s\tBTTN\tB1\n", dashio_device_id());
	loop_feed(cmd);
	zassert_ok(k_sem_take(&button_sem, K_SECONDS(2)), "the handler didn't run");
	zassert_equal(button_from, DASHIO_EXT_CONN);
}

/* One for another device doesn't */
ZTEST(ext_conn, test_4_other_device)
{
	k_sem_reset(&button_sem);
	loop_feed("\t000000000000\tBTTN\tB1\n");
	zassert_equal(k_sem_take(&button_sem, K_MSEC(300)), -EAGAIN);
}

/* A state the device sends reaches every connection, this one included */
ZTEST(ext_conn, test_5_broadcast)
{
	snprintf(prefix, sizeof(prefix), "\t%s\tDIAL\tD1\t21.5\n", dashio_device_id());
	zassert_ok(dashio_send_dial("D1", 21.5f));
	zassert_true(wait_for(prefix, msg, sizeof(msg)), "no DIAL");
}
