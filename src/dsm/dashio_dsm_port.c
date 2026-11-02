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
 *   dashio_storage_enable()) and asks for the time (CLK, dashio_server.c). Once the server's reply
 *   has set the clock, the device sends the SDU REQUEST, and the server asks for the entries it
 *   hasn't got.
 * - Values are only stored once the clock is valid (dashio_clock_valid()), as entries are stamped
 *   with UTC time: set by the Dash server, the Dash app, the application, or a hardware RTC.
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

	if (dashio_conn_is_dash_server(&conn)) {
		conn.connection_id.dash_msg_type = DASHIO_MQTT_MSG_ANNOUNCE;
	}
	(void)dashio_send_message(message, strlen(message), &conn);
}

bool dashio_dsm_start(void)
{
	snprintk(device_id_str, sizeof(device_id_str), "%s", dashio_device.device_id);
	if (!dsm_start(dsm_send)) {
		LOG_ERR("Storage manager not started");
		return false;
	}
	return true;
}

/* How long the Dash server has to answer the SDU REQUEST before the upload counts as ended */
#define SDU_REQUEST_TIMEOUT K_SECONDS(30)

static dashio_connection_t request_conn;

/* The server didn't answer the SDU REQUEST, so no upload started: say it ended */
static void request_timeout(struct k_work *work)
{
	ARG_UNUSED(work);
	LOG_WRN("No reply to the SDU REQUEST");
	dashio_app_event(DASHIO_APP_EVT_STORE_UPLOAD_ENDED, &request_conn, -ETIMEDOUT);
}
static K_WORK_DELAYABLE_DEFINE(request_timeout_work, request_timeout);

/*
 * The Dash server has set the clock (its reply to the CLK the device sends when MQTT connects): ask
 * it which stored values it wants. A clock set by anything else needs no upload. Every request
 * ends with DASHIO_APP_EVT_STORE_UPLOAD_ENDED, also one that isn't sent or answered.
 */
static void dsm_event(const struct dashio_app_event_msg *evt)
{
	static char request[DASHIO_MAX_JSON_DECODE_LEN];
	int len;

	if (evt->event != DASHIO_APP_EVT_CLOCK_SET || !dashio_conn_is_dash_server(&evt->conn)) {
		return;
	}
	if (!stores_controls) {
		dashio_app_event(DASHIO_APP_EVT_STORE_UPLOAD_ENDED, &evt->conn, 0);
		return;
	}
	len = dsm_build_timestamp_request(request, sizeof(request));
	if (len <= 0) {
		LOG_ERR("SDU REQUEST not built: %d", len);
		dashio_app_event(DASHIO_APP_EVT_STORE_UPLOAD_ENDED, &evt->conn,
				 len < 0 ? len : -EIO);
		return;
	}
	request_conn = evt->conn;
	(void)dashio_send_announce(request);
	k_work_reschedule_for_queue(&dashio_dcm_work_q, &request_timeout_work, SDU_REQUEST_TIMEOUT);
}
DASHIO_EVENT_HANDLER_DEFINE(dsm, 5, dsm_event);

dashio_data_error_code_t dashio_dsm_sdu_message(dashio_controls_t data_message_type,
						const char *json_str,
						dashio_connection_t *dash_connection)
{
	switch (data_message_type) {
	case DASHIO_DATA_MSG_REQUEST:
		(void)k_work_cancel_delayable(&request_timeout_work);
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
	if (!dashio_clock_valid()) {
		LOG_WRN_ONCE("Not storing data until the clock is set");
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
