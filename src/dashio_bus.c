/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * BUS messages: the Dash app setting up a secure bus of devices through a connection in another
 * module, which defines the handler (DASHIO_BUS_HANDLER_DEFINE). A BUS message carries join
 * passwords and changes who can command the device, so it's taken only in an ENC message (BLE or
 * TCP with security) or from the Dash server.
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/iterable_sections.h>
#include <dashio_conn.h>
#include <dashio_internals.h>

LOG_MODULE_REGISTER(dashio_bus, CONFIG_DASHIO_LOG_LEVEL);

/* Whether a BUS message came from where the app can be trusted with it */
static bool bus_source_secure(const dashio_rx_msg_t *msg)
{
	const dashio_connection_t *from = &msg->dashio_from_connection;

	if (msg->remote || from->connection == DASHIO_EXT_CONN) {
		return false; // The bus itself
	}
	return msg->encrypted || dashio_conn_is_dash_server(from);
}

static enum dashio_msg_result bus_msg(dashio_rx_msg_t *msg)
{
	STRUCT_SECTION_FOREACH(dashio_bus_handler, h) {
		if (!bus_source_secure(msg)) {
			LOG_WRN("BUS from connection %d dropped: not encrypted",
				msg->dashio_from_connection.connection);
			return DASHIO_MSG_DONE;
		}
		h->handle(msg);
		return DASHIO_MSG_DONE; // At most one handler
	}
	LOG_DBG("BUS: no handler");
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(bus, DASHIO_CONTROL_BUS, bus_msg);

int dashio_send_to(const dashio_connection_t *to, const char *message, size_t length)
{
	if (to == NULL || message == NULL || length == 0) {
		return -EINVAL;
	}
	return dashio_send_message(message, length, to);
}
