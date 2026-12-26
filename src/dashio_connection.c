/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Addressing a message: a connection type, and which one of that type */

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <dashio_internals.h>
#if IS_ENABLED(CONFIG_DASHIO_LTE)
#include <dashio_modem.h>
#endif

void dashio_conn_tcp_init(dashio_connection_t *conn, int socket_fd)
{
	*conn = (dashio_connection_t){
		.connection = DASHIO_TCP_CONN,
		.connection_id.tcp_socket_fd = socket_fd,
	};
}

void dashio_conn_ble_peripheral_init(dashio_connection_t *conn, uint16_t handle)
{
	*conn = (dashio_connection_t){
		.connection = DASHIO_BLE_PERIPHERAL_CONN,
		.connection_id.ble_connection_handle = handle,
	};
}

void dashio_conn_mqtt_init(dashio_connection_t *conn, dashio_dash_msg_type dash_msg_type)
{
	*conn = (dashio_connection_t){
		.connection = DASHIO_MQTT_CONN,
		.connection_id.dash_msg_type = dash_msg_type,
	};
}

void dashio_conn_lte_init(dashio_connection_t *conn, dashio_dash_msg_type dash_msg_type)
{
	*conn = (dashio_connection_t){
		.connection = DASHIO_LTE_CONN,
		.connection_id.dash_msg_type = dash_msg_type,
	};
}

void dashio_conn_dash_server_init(dashio_connection_t *conn, dashio_dash_msg_type dash_msg_type)
{
	*conn = (dashio_connection_t){
		.connection = dashio_server_transport(),
		.connection_id.dash_msg_type = dash_msg_type,
	};
}

void dashio_conn_serial_init(dashio_connection_t *conn, uint8_t port)
{
	*conn = (dashio_connection_t){
		.connection = DASHIO_SERIAL_CONN,
		.connection_id.serial_port = port,
	};
}

void dashio_conn_display_init(dashio_connection_t *conn)
{
	*conn = (dashio_connection_t){.connection = DASHIO_DISPLAY_CONN};
}

void dashio_conn_ext_init(dashio_connection_t *conn)
{
	*conn = (dashio_connection_t){.connection = DASHIO_EXT_CONN};
}

void dashio_conn_all_init(dashio_connection_t *conn)
{
	*conn = (dashio_connection_t){.connection = DASHIO_ALL_CONN};
}

bool dashio_conn_is_secure(const dashio_connection_t *conn)
{
	if (conn == NULL) {
		return false;
	}
	return (IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY) &&
		conn->connection == DASHIO_BLE_PERIPHERAL_CONN) ||
	       (IS_ENABLED(CONFIG_DASHIO_TCP_SECURITY) && conn->connection == DASHIO_TCP_CONN);
}

bool dashio_conn_is_dash_server(const dashio_connection_t *conn)
{
	return (conn != NULL) &&
	       (conn->connection == DASHIO_MQTT_CONN || conn->connection == DASHIO_LTE_CONN);
}

size_t dashio_conn_max_message_len(const dashio_connection_t *conn)
{
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	if (conn != NULL && conn->connection == DASHIO_LTE_CONN) {
		return dashio_modem_max_publish_len();
	}
#else
	ARG_UNUSED(conn);
#endif
	return 0;
}
