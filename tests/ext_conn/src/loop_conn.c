/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A loopback connection, written as a connection in another module would be: it includes only
 * dashio_conn.h, and the test's Kconfig selects CONFIG_DASHIO_EXT_CONN. What the test feeds goes
 * to the parser; what the library sends is copied into a queue for the test to read.
 */

#include <string.h>

#include <dashio_conn.h>

#include "loop_conn.h"

#define LOOP_MSG_SIZE 512

struct loop_msg {
	size_t len;
	struct loop_meta meta;
	char data[LOOP_MSG_SIZE];
};

K_MSGQ_DEFINE(loop_out, sizeof(struct loop_msg), 16, 4);

DASHIO_TX_QUEUE_DEFINE(loop_tx_queue, DASHIO_EXT_CONN_BIT);

static dashio_rx_message_t loop_parser;
static bool started;

K_THREAD_STACK_DEFINE(loop_tx_stack, 2048);
static struct k_thread loop_tx_thread_data;

static void loop_tx_thread(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	dashio_tx_queue_start(&loop_tx_queue);
	while (1) {
		struct net_buf *buf = dashio_tx_queue_get(&loop_tx_queue, K_FOREVER);
		static struct loop_msg msg;

		if (buf == NULL) {
			continue;
		}
		msg.len = MIN(buf->len, sizeof(msg.data) - 1);
		msg.meta.command = dashio_tx_meta(buf)->command;
		msg.meta.hops = dashio_tx_meta(buf)->hops;
		memcpy(msg.data, buf->data, msg.len);
		msg.data[msg.len] = '\0';
		(void)k_msgq_put(&loop_out, &msg, K_NO_WAIT); /* the test reads what it needs */
		net_buf_unref(buf);
	}
}

static bool loop_init(void)
{
	dashio_rx_message_init(&loop_parser);
	dashio_conn_ext_init(&loop_parser.dashio_connection);
	k_thread_create(&loop_tx_thread_data, loop_tx_stack, K_THREAD_STACK_SIZEOF(loop_tx_stack),
			loop_tx_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);
	started = true;
	return true;
}

DASHIO_EXT_CONN_DEFINE("loop", loop_init, NULL);

void loop_feed(const char *data)
{
	dashio_rx_feed(&loop_parser, data, strlen(data));
}

void loop_feed_remote(const char *data, uint8_t hops)
{
	dashio_rx_feed_remote(&loop_parser, data, strlen(data), hops);
}

bool loop_next(char *buf, size_t size, k_timeout_t timeout, struct loop_meta *meta)
{
	static struct loop_msg msg;

	if (k_msgq_get(&loop_out, &msg, timeout) != 0) {
		return false;
	}
	if (meta != NULL) {
		*meta = msg.meta;
	}
	strncpy(buf, msg.data, size - 1);
	buf[size - 1] = '\0';
	return true;
}

bool loop_started(void)
{
	return started;
}
