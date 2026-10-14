/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The storage manager in this library. dashio_storage_manager.c is kept as it is in
 * DashIO's earlier embedded library, so its fixes can be applied as diffs. This file supplies what the earlier library's
 * application and data manager supply there, and the dashio_store_* API:
 *
 * - When MQTT connects, the device announces the controls the Dash server stores (STE) and asks
 *   for the time (CLK). The server's CLK reply sets the clock, then the device sends the SDU
 *   REQUEST, and the server asks for the entries it hasn't got.
 * - Values are only stored once the clock is set, as entries are stamped with UTC time.
 * - SDU messages go to the Dash server on MQTT's announce topic.
 */

#include <string.h>
#include <zephyr/logging/log.h>

#include <dashio_internals.h>
#include <dashio_storage_manager.h>

LOG_MODULE_REGISTER(dashio_dsm_port, CONFIG_DASHIO_LOG_LEVEL);

extern dashio_device_t dashio_device;

/* Read by dashio_storage_manager.c, where an application defines it */
char device_id_str[24];

/* Earlier clock readings mean the clock hasn't been set: 2023-11-14 */
#define DSM_VALID_TIME 1700000000

/* An SDU UPDATE packet is up to 4 KB, sent as one message */
BUILD_ASSERT(CONFIG_DASHIO_TX_POOL_SIZE > 4096 + 256,
	     "CONFIG_DASHIO_TX_POOL_SIZE must hold an SDU UPDATE packet (4 KB)");

/* The controls the Dash server stores, announced with STE when MQTT connects */
struct dash_store {
	const char *control_type; // "TGRPH" or "LOG"
	char control_id[DASHIO_MAX_CONTROL_ID_LEN + 1];
};

static struct dash_store dash_stores[DASHIO_MAX_TGRPH_CONTROLS + DASHIO_MAX_LOG_CONTROLS];
static size_t dash_store_count;

static void add_dash_store(const char *control_type, const char *control_id)
{
	for (size_t i = 0; i < dash_store_count; i++) {
		if (strcmp(dash_stores[i].control_type, control_type) == 0 &&
		    strcmp(dash_stores[i].control_id, control_id) == 0) {
			return;
		}
	}
	if (dash_store_count < ARRAY_SIZE(dash_stores)) {
		dash_stores[dash_store_count].control_type = control_type;
		strncpy(dash_stores[dash_store_count].control_id, control_id,
			sizeof(dash_stores[0].control_id) - 1);
		dash_store_count++;
	}
}

/* Send a message to the Dash server, on MQTT's announce topic */
static void send_announce(const char *message)
{
	dashio_connection_t conn;

	dashio_conn_mqtt_init(&conn, DASHIO_MQTT_MSG_ANNOUNCE);
	(void)dashio_send_message(message, strlen(message), &conn);
}

/* The storage manager's sender: replies go back on the connection the request came from */
static void dsm_send(const char *message, const dashio_connection_t *dash_connection)
{
	dashio_connection_t conn = *dash_connection;

	if (conn.connection == DASHIO_MQTT_CONN) {
		conn.connection_id.dash_msg_type = DASHIO_MQTT_MSG_ANNOUNCE;
	}
	(void)dashio_send_message(message, strlen(message), &conn);
}

bool dashio_dsm_start(void)
{
	snprintk(device_id_str, sizeof(device_id_str), "%s", dashio_device.device_id);
	if (!init_rtc()) {
		LOG_INF("Storing data once the Dash server has set the time");
	}
	if (!dsm_start(dsm_send)) {
		LOG_ERR("Storage manager not started");
		return false;
	}
	return true;
}

void dashio_dsm_mqtt_connected(void)
{
	char msg[64];

	for (size_t i = 0; i < dash_store_count; i++) {
		if (make_ste_msg(dash_stores[i].control_type, dash_stores[i].control_id, msg,
				 sizeof(msg)) > 0) {
			send_announce(msg);
		}
	}
	if (make_clk_request_msg(msg, sizeof(msg)) > 0) {
		send_announce(
			msg); // The reply sets the clock, then dashio_dsm_set_time() asks for SDU
	}
}

void dashio_dsm_set_time(time_t epoch)
{
	static char request[DASHIO_MAX_JSON_DECODE_LEN];

	if (epoch < DSM_VALID_TIME || !set_utc_unix_time(epoch)) {
		LOG_WRN("Time from the Dash server not set: %lld", (long long)epoch);
		return;
	}
	if (dash_store_count == 0) {
		return;
	}
	int len = dsm_build_timestamp_request(request, sizeof(request));

	if (len > 0) {
		send_announce(request);
	} else {
		LOG_ERR("SDU REQUEST not built: %d", len);
	}
}

dashio_data_error_code_t dashio_dsm_sdu_message(dashio_controls_t data_message_type,
						const char *json_str,
						dashio_connection_t *dash_connection)
{
	switch (data_message_type) {
	case DASHIO_DATA_MSG_REQUEST:
		return (json_str != NULL) ? ddm_data_sdu_request_handler(json_str, dash_connection)
					  : DASHIO_DATA_MESSAGE_ERROR;
	case DASHIO_DATA_MSG_ACK:
		return ddm_data_sdu_ack_handler(dash_connection);
	case DASHIO_DATA_MSG_NACK:
		LOG_WRN("SDU NACK");
		return ddm_data_sdu_nack_handler(dash_connection);
	default:
		return DASHIO_DATA_MESSAGE_ERROR;
	}
}

int erase_nvs_partition(int partition_id)
{
	const struct flash_area *fa;
	int rc = flash_area_open(partition_id, &fa);

	if (rc) {
		LOG_ERR("Failed to open flash area: %d", rc);
		return rc;
	}
	LOG_INF("Erasing %zu bytes...", fa->fa_size);
	rc = flash_area_erase(fa, 0, fa->fa_size);
	if (rc) {
		LOG_ERR("Failed to erase flash area: %d", rc);
	}
	flash_area_close(fa);
	return rc;
}

static bool clock_is_set(void)
{
	if (get_time_time_t() < DSM_VALID_TIME) {
		LOG_WRN_ONCE("Not storing data until the Dash server sets the time");
		return false;
	}
	return true;
}

int dashio_store_add_time_graph_line(const char *control_id, const char *line_id, const char *name,
				     const char *line_type, const char *color, char axis)
{
	add_dash_store("TGRPH", control_id);
	return dsm_add_timegraph_line(dashio_device.device_id, control_id, line_id, name, line_type,
				      color, axis);
}

int dashio_store_add_log(const char *control_id)
{
	add_dash_store("LOG", control_id);
	return dsm_add_log_id(dashio_device.device_id, control_id);
}

bool dashio_store_time_graph_float(const char *control_id, const char *line_id, float value)
{
	return clock_is_set() &&
	       dsm_store_time_graph_float_data(dashio_device.device_id, control_id, line_id, value);
}

bool dashio_store_time_graph_bool(const char *control_id, const char *line_id, bool value)
{
	return clock_is_set() &&
	       dsm_store_time_graph_bool_data(dashio_device.device_id, control_id, line_id, value);
}

bool dashio_store_time_graph_array(const char *control_id, const char *line_id, const char *values)
{
	return clock_is_set() &&
	       dsm_store_time_graph_array_data(dashio_device.device_id, control_id, line_id, values,
					       strlen(values));
}

bool dashio_store_event_log(const char *control_id, const char *color, char **lines,
			    size_t num_lines)
{
	return clock_is_set() && dsm_store_event_log_entry(dashio_device.device_id, control_id,
							   color, lines, num_lines);
}
