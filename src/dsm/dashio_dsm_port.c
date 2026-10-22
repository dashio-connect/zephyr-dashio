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
 * - When MQTT connects, the device announces the controls the Dash server stores (STE, through
 *   dashio_storage_enable()) and asks for the time (CLK). The server's CLK reply sets the clock,
 *   then the device sends the SDU REQUEST, and the server asks for the entries it hasn't got.
 * - Values are only stored once the clock is set, as entries are stamped with UTC time.
 * - SDU messages go to the Dash server on MQTT's announce topic.
 */

#include <string.h>
#include <zephyr/logging/log.h>

#include <dashio_internals.h>
#include <dashio_storage_manager.h>

LOG_MODULE_REGISTER(dashio_dsm_port, CONFIG_DASHIO_LOG_LEVEL);

/* Read by dashio_storage_manager.c, where an application defines it */
char device_id_str[24];

BUILD_ASSERT(CONFIG_DASHIO_SERVER_STORE_COUNT >=
		     DASHIO_MAX_TGRPH_CONTROLS + DASHIO_MAX_LOG_CONTROLS + DASHIO_MAX_MAP_CONTROLS,
	     "CONFIG_DASHIO_SERVER_STORE_COUNT must cover the storage manager's controls");

static bool stores_controls; // A time graph line or log has been added

/* An SDU UPDATE packet is up to 4 KB, sent as one message */
BUILD_ASSERT(CONFIG_DASHIO_TX_POOL_SIZE > 4096 + 256,
	     "CONFIG_DASHIO_TX_POOL_SIZE must hold an SDU UPDATE packet (4 KB)");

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

/* Connected to the Dash server: ask it for the time */
static void dsm_event(const struct dashio_app_event_msg *evt)
{
	char msg[64];

	if (evt->event != DASHIO_APP_EVT_MQTT_CONNECTED) {
		return;
	}
	/* The server event handler has sent STE for the controls the server stores */
	if (make_clk_request_msg(msg, sizeof(msg)) > 0) {
		(void)dashio_send_announce(msg); // The reply sets the clock, then asks for SDU
	}
}
DASHIO_EVENT_HANDLER_DEFINE(dsm, 5, dsm_event);

/* CLK from the Dash server: set the clock, then ask the server which stored values it wants */
static enum dashio_msg_result dsm_clock_msg(dashio_rx_msg_t *msg)
{
	static char request[DASHIO_MAX_JSON_DECODE_LEN];
	time_t epoch = msg->control_data.dsm_request.from_time;

	if (epoch < DASHIO_VALID_TIME || !set_utc_unix_time(epoch)) {
		LOG_WRN("Time from the Dash server not set: %lld", (long long)epoch);
		return DASHIO_MSG_DONE;
	}
	dashio_app_event(DASHIO_APP_EVT_CLOCK_SET, NULL, epoch);
	if (!stores_controls) {
		return DASHIO_MSG_DONE; // Nothing to upload
	}
	int len = dsm_build_timestamp_request(request, sizeof(request));

	if (len > 0) {
		(void)dashio_send_announce(request);
	} else {
		LOG_ERR("SDU REQUEST not built: %d", len);
	}
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(dsm_clock, DASHIO_CONTROL_CLOCK, dsm_clock_msg);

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

static bool clock_is_set(void)
{
	if (get_time_time_t() < DASHIO_VALID_TIME) {
		LOG_WRN_ONCE("Not storing data until the Dash server sets the time");
		return false;
	}
	return true;
}

int dashio_store_add_time_graph_line(const char *control_id, const char *line_id, const char *name,
				     const char *line_type, const char *color, char axis)
{
	(void)dashio_storage_enable(DASHIO_CONTROL_TIME_GRAPH, control_id); // The server keeps it
	stores_controls = true;
	return dsm_add_timegraph_line(dashio_device.device_id, control_id, line_id, name, line_type,
				      color, axis);
}

int dashio_store_add_log(const char *control_id)
{
	(void)dashio_storage_enable(DASHIO_CONTROL_LOG, control_id);
	stores_controls = true;
	return dsm_add_log_id(dashio_device.device_id, control_id);
}

int dashio_store_add_map_track(const char *control_id, const char *track_id, const char *name,
			       const char *color)
{
	(void)dashio_storage_enable(DASHIO_CONTROL_MAP, control_id);
	stores_controls = true;
	return dsm_add_map_track(dashio_device.device_id, control_id, track_id, name, color);
}

bool dashio_store_map_point(const char *control_id, const char *track_id, double latitude,
			    double longitude)
{
	return clock_is_set() && dsm_store_map_point(dashio_device.device_id, control_id, track_id,
						     latitude, longitude);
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
