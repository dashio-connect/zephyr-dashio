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

#include <zephyr/drivers/display.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <lvgl.h>

#include <dashio_display_conn.h>
#include <dashio_internals.h>

#include "dashio_display_layout.h"
#include "dashio_display_msg.h"
#include "dashio_display_view.h"

LOG_MODULE_REGISTER(dashio_display, CONFIG_DASHIO_DISPLAY_LOG_LEVEL);

BUILD_ASSERT(CONFIG_DASHIO_DISPLAY_ROTATION % 90 == 0,
	     "CONFIG_DASHIO_DISPLAY_ROTATION is 0, 90, 180 or 270");

#if CONFIG_DASHIO_DISPLAY_ROTATION != 0
BUILD_ASSERT(CONFIG_LV_Z_INIT_PRIORITY > 0, "The screen is turned before LVGL starts");

/*
 * The screen as mounted: the display turned before LVGL starts, which takes its size, and the
 * orientation its pointer input turns touches by, from the display then
 */
static int display_rotation_init(void)
{
	const struct device *display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
	enum display_orientation turned =
		(enum display_orientation)(CONFIG_DASHIO_DISPLAY_ROTATION / 90);
	int ret;

	if (!device_is_ready(display)) {
		return 0; // The display connection logs it
	}
	ret = display_set_orientation(display, turned);
	if (ret < 0) {
		LOG_ERR("%s can't be turned %d degrees (%d)", display->name,
			CONFIG_DASHIO_DISPLAY_ROTATION, ret);
	}
	return 0;
}

SYS_INIT(display_rotation_init, APPLICATION, UTIL_DEC(CONFIG_LV_Z_INIT_PRIORITY));
#endif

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

static void display_on_msg(const struct dashio_display_msg *msg, void *ctx)
{
	ARG_UNUSED(ctx);

	dashio_display_view_msg(msg);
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

#define VIEW_MS (CONFIG_DASHIO_DISPLAY_VIEW_SECONDS * MSEC_PER_SEC)
#define OFF_MS  (CONFIG_DASHIO_DISPLAY_OFF_SECONDS * MSEC_PER_SEC)

static __maybe_unused bool asleep;

/*
 * With CONFIG_DASHIO_DISPLAY_OFF_SECONDS, the screen goes off once nobody has touched it for as
 * long, and on again at a touch. Returns the milliseconds until it next needs looking at.
 */
static uint32_t screen_power(void)
{
#if CONFIG_DASHIO_DISPLAY_OFF_SECONDS > 0
	uint32_t idle = lv_display_get_inactive_time(NULL);

	if (asleep != (idle >= OFF_MS)) {
		asleep = !asleep;
		dashio_display_view_sleep(asleep);
		dashio_app_event(asleep ? DASHIO_APP_EVT_SCREEN_OFF : DASHIO_APP_EVT_SCREEN_ON,
				 dashio_display_conn(), 0);
	}
	return asleep ? LV_NO_TIMER_READY : OFF_MS - idle;
#else
	return LV_NO_TIMER_READY;
#endif
}

/*
 * With CONFIG_DASHIO_DISPLAY_VIEW_SECONDS, the views turn once nobody has touched the screen for
 * as long. Returns the milliseconds until the next turn.
 */
static uint32_t turn_views(void)
{
#if CONFIG_DASHIO_DISPLAY_VIEW_SECONDS > 0
	static int64_t turn_at = VIEW_MS;
	int64_t now = k_uptime_get();

	if (now >= turn_at) {
		int64_t idle = lv_display_get_inactive_time(NULL);

		if (idle >= VIEW_MS && !asleep) {
			dashio_display_view_next(1);
			idle = 0;
		}
		turn_at = now + VIEW_MS - idle;
	}
	return (uint32_t)(turn_at - now);
#else
	return LV_NO_TIMER_READY;
#endif
}

static void display_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	/* dashio_init_*() sends the screen its states; the view asks for STATUS too */
	bool shown = (dashio_display_view_init() == 0);

	while (!shown) {
		/* No screen: the queue is started, so keep giving its buffers back */
		struct net_buf *buf = dashio_tx_queue_get(&display_tx_queue, K_FOREVER);

		if (buf != NULL) {
			net_buf_unref(buf);
		}
	}
	while (1) {
		uint32_t lvgl_next = dashio_display_view_run();
		uint32_t turn_next = turn_views();
		uint32_t power_next = screen_power();
		uint32_t next = MIN(lvgl_next, MIN(turn_next, power_next));
		k_timeout_t wait = (next == LV_NO_TIMER_READY) ? K_FOREVER : K_MSEC(next);
		struct net_buf *buf = dashio_tx_queue_get(&display_tx_queue, wait);

		if (buf != NULL) {
			display_take(buf);
			net_buf_unref(buf);
		}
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
