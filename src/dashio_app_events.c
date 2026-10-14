/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Events for the application, on dashio_app_event_chan (see enum dashio_app_event in dashio.h) */

#include <zephyr/logging/log.h>
#include <zephyr/zbus/zbus.h>

#include <dashio_internals.h>

LOG_MODULE_REGISTER(dashio_app_events, CONFIG_DASHIO_LOG_LEVEL);

ZBUS_CHAN_DEFINE(dashio_app_event_chan, struct dashio_app_event_msg, NULL, NULL,
		 ZBUS_OBSERVERS_EMPTY, ZBUS_MSG_INIT(0));

void dashio_app_event(enum dashio_app_event event, const dashio_connection_t *conn, int64_t value)
{
	struct dashio_app_event_msg msg = {.event = event, .value = value};

	if (conn != NULL) {
		msg.conn = *conn;
	} else {
		dashio_conn_all_init(&msg.conn);
	}
	int err = zbus_chan_pub(&dashio_app_event_chan, &msg, K_MSEC(100));

	if (err) {
		LOG_WRN("Event %d not published: %d", event, err);
	}
}
