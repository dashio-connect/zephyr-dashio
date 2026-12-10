/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The screen's connection. The screen is a small Dash app inside the device: it gets the messages
 * every connection gets (and the states dashio_init_*() keep, which no other connection is sent),
 * from its tx queue, and sends the library the messages the app would, through its own receive
 * parser. One thread does both, and owns the screen.
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <dashio_display_conn.h>
#include <dashio_internals.h>

#include "dashio_display_layout.h"
#include "dashio_display_msg.h"

LOG_MODULE_REGISTER(dashio_display, CONFIG_DASHIO_DISPLAY_LOG_LEVEL);

#define DISPLAY_PRIORITY 7 // Below the connections: the screen is the least urgent

DASHIO_TX_QUEUE_DEFINE(display_tx_queue, DASHIO_DISPLAY_CONN_BIT);

static dashio_rx_message_t display_parser;
static K_MUTEX_DEFINE(display_send_lock); // display_parser, from the screen's thread and others

/* A message from the tx queue, copied to be split in place: other connections read the original */
static char display_msg[CONFIG_DASHIO_DISPLAY_MSG_SIZE + 1];

K_THREAD_STACK_DEFINE(display_stack_area, CONFIG_DASHIO_DISPLAY_STACK_SIZE);
static struct k_thread display_thread_data;

const dashio_connection_t *dashio_display_conn(void)
{
	return &display_parser.dashio_connection;
}

int dashio_display_send(const char *body)
{
	char msg[DASHIO_MAX_DEVICE_ID_LEN + 64];
	int len = snprintf(msg, sizeof(msg), "\t%s\t%s\n", dashio_device.device_id, body);

	if (len < 0 || (size_t)len >= sizeof(msg)) {
		return -EMSGSIZE;
	}
	k_mutex_lock(&display_send_lock, K_FOREVER);
	int handed_on = dashio_rx_feed(&display_parser, msg, len);

	k_mutex_unlock(&display_send_lock);
	return (handed_on == 1) ? 0 : -EBADMSG;
}

/* For now each message for a control in the layout is logged, with its view; the view comes next */
static void display_on_msg(const struct dashio_display_msg *msg, void *ctx)
{
	ARG_UNUSED(ctx);

	if (msg->num_fields < 2) {
		return; // A control's message has its ID and a value
	}
	const struct dashio_display_control *c =
		dashio_display_layout_find(&dashio_display_layout, msg->type, msg->fields[0]);

	if (c == NULL) {
		LOG_DBG("%s %s not shown", msg->type_name, msg->fields[0]);
		return;
	}
	LOG_INF("%s %s %s (view %s)", msg->type_name, msg->fields[0], msg->fields[1],
		dashio_display_layout.views[c->view].id);
}

static void display_take(struct net_buf *buf)
{
	if (buf->len > CONFIG_DASHIO_DISPLAY_MSG_SIZE) {
		LOG_DBG("%u-byte message not shown", buf->len); // A table or a data transfer
		return;
	}
	memcpy(display_msg, buf->data, buf->len);
	(void)dashio_display_decode(display_msg, buf->len, display_on_msg, NULL);
}

static void display_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	/* dashio_init_*() sends the screen its states; STATUS gets any kept before it started */
	if (dashio_display_send("STATUS") != 0) {
		LOG_ERR("STATUS not sent");
	}
	while (1) {
		struct net_buf *buf = dashio_tx_queue_get(&display_tx_queue, K_FOREVER);

		if (buf == NULL) {
			continue;
		}
		display_take(buf);
		net_buf_unref(buf);
	}
}

bool dashio_display_conn_init(void)
{
	dashio_rx_message_init(&display_parser);
	dashio_conn_display_init(&display_parser.dashio_connection);

	/* Now, not in the thread: the application's dashio_init_*() calls come next */
	dashio_tx_queue_start(&display_tx_queue);

	k_tid_t tid = k_thread_create(
		&display_thread_data, display_stack_area, K_THREAD_STACK_SIZEOF(display_stack_area),
		display_thread_function, NULL, NULL, NULL, DISPLAY_PRIORITY, 0, K_NO_WAIT);
	k_thread_name_set(tid, "DashIO Display");
	LOG_INF("Display connection started: %s, %u views, %u controls",
		dashio_display_layout.source, dashio_display_layout.num_views,
		dashio_display_layout.num_controls);
	return true;
}
