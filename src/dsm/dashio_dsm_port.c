/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The storage manager's connection to the rest of the library (dashio_storage_manager.c keeps
 * the entries in flash and runs the SDU sessions), and the dashio_store_* API:
 *
 * - When the Dash server connects (MQTT or LTE), the device announces the controls the server
 *   stores (STE, through dashio_storage_enable()) and asks for the time (CLK, dashio_server.c).
 *   Once the server's reply has set the clock, the device sends the SDU REQUEST, and the server
 *   asks for the entries it hasn't got.
 * - Values are only stored once the clock is valid (dashio_clock_valid()), as entries are stamped
 *   with UTC time: set by the Dash server, the Dash app, the application, or a hardware RTC.
 * - SDU messages go to the Dash server on its announce topic.
 * - The server answers the SDU REQUEST with the newest value it has of each line, track and log,
 *   and is sent the stored values after it. A live point it got first, ahead of stored values it
 *   hadn't, would leave those out for good: so a stored control's live points don't go to the
 *   server from its connecting until an upload has completed (dashio_dsm_hold_from_server()).
 * - The server also keeps the live values (STE). While the device stays connected, it uploads
 *   again every CONFIG_DASHIO_DSM_UPLOAD_INTERVAL seconds when something new was stored, to fill
 *   in any live values the server didn't get.
 */

#include <string.h>
#include <zephyr/logging/log.h>

#include <dashio_internals.h>
#include <dashio_storage_manager.h>

LOG_MODULE_REGISTER(dashio_dsm_port, CONFIG_DASHIO_LOG_LEVEL);

BUILD_ASSERT(CONFIG_DASHIO_SERVER_STORE_COUNT >=
		     DASHIO_MAX_TGRPH_CONTROLS + DASHIO_MAX_LOG_CONTROLS + DASHIO_MAX_MAP_CONTROLS,
	     "CONFIG_DASHIO_SERVER_STORE_COUNT must cover the storage manager's controls");

static bool stores_controls; // A time graph line, log or map track has been added

/* The server's SDU REQUEST reaches the storage manager as a received message's string */
BUILD_ASSERT(CONFIG_DASHIO_RX_STRINGS_SIZE >= DASHIO_MAX_JSON_DECODE_LEN,
	     "CONFIG_DASHIO_RX_STRINGS_SIZE must hold the Dash server's SDU REQUEST");

/* An SDU UPDATE packet is sent as one message */
BUILD_ASSERT(CONFIG_DASHIO_TX_POOL_SIZE > CONFIG_DASHIO_DSM_SDU_PACKET_SIZE + 256,
	     "CONFIG_DASHIO_TX_POOL_SIZE must hold an SDU UPDATE packet "
	     "(CONFIG_DASHIO_DSM_SDU_PACKET_SIZE)");

/*
 * The storage manager's sender: replies go back on the connection the request came from. Over LTE
 * the modem says when the UPDATE is published (dashio_dsm_published()).
 */
static bool dsm_send(const char *message, const dashio_connection_t *dash_connection)
{
	dashio_connection_t conn = *dash_connection;

	if (dashio_conn_is_dash_server(&conn)) {
		conn.connection_id.dash_msg_type = DASHIO_MQTT_MSG_ANNOUNCE;
	}
	return (dashio_send_message(message, strlen(message), &conn) == 0) &&
	       (conn.connection == DASHIO_LTE_CONN);
}

void dashio_dsm_published(int err)
{
	dsm_sdu_published(err);
}

bool dashio_dsm_start(void)
{
	if (!dsm_start(dsm_send)) {
		LOG_ERR("Storage manager not started");
		return false;
	}
	return true;
}

/*
 * An upload runs from the Dash server connecting, or the upload interval passing, until
 * DASHIO_APP_EVT_STORE_UPLOAD_ENDED: the server has this long for each step (CLK on connecting,
 * then the SDU REQUEST's reply) before it counts as ended.
 */
#define UPLOAD_STEP_TIMEOUT K_SECONDS(30)

static atomic_t uploading;
static atomic_t server_behind = ATOMIC_INIT(1); // No upload completed since the server connected
static atomic_t stored_new;                     // Stored since the last SDU REQUEST
static dashio_connection_t upload_conn;
static bool server_connected; // DCM work queue only, as are the next two
static bool waiting_clock;    // Else waiting for the reply to the SDU REQUEST

static void upload_again(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(upload_again_work, upload_again);

bool dashio_store_uploading(void)
{
	return atomic_get(&uploading);
}

void dashio_dsm_upload_ended(const dashio_connection_t *conn, int err)
{
	LOG_INF("Upload to the Dash server ended: %d", err);
	if (err == 0) {
		atomic_clear(&server_behind);
	}
	atomic_clear(&uploading); // Before the event, so a listener already sees it
	if (CONFIG_DASHIO_DSM_UPLOAD_INTERVAL > 0 && stores_controls) {
		/* Does nothing if the server has gone by then */
		dashio_work_reschedule(&upload_again_work,
				       K_SECONDS(CONFIG_DASHIO_DSM_UPLOAD_INTERVAL));
	}
	dashio_app_event(DASHIO_APP_EVT_STORE_UPLOAD_ENDED, conn, err);
}

/* The server didn't set the clock, or didn't answer the SDU REQUEST: no upload started */
static void upload_timeout(struct k_work *work)
{
	ARG_UNUSED(work);
	LOG_WRN("No %s from the Dash server", waiting_clock ? "clock" : "reply to the SDU REQUEST");
	dashio_dsm_upload_ended(&upload_conn, -ETIMEDOUT);
}
static K_WORK_DELAYABLE_DEFINE(upload_timeout_work, upload_timeout);

static void upload_wait(const dashio_connection_t *conn, bool for_clock)
{
	upload_conn = *conn;
	waiting_clock = for_clock;
	atomic_set(&uploading, 1);
	dashio_work_reschedule(&upload_timeout_work, UPLOAD_STEP_TIMEOUT);
}

/* Ask the server which stored values it has: its reply starts the storage manager's session */
static void send_request(const dashio_connection_t *conn)
{
	static char request[DASHIO_MAX_JSON_DECODE_LEN];
	int len;

	atomic_clear(&stored_new);
	len = dsm_build_timestamp_request(request, sizeof(request));
	if (len <= 0) {
		LOG_ERR("SDU REQUEST not built: %d", len);
		(void)k_work_cancel_delayable(&upload_timeout_work);
		dashio_dsm_upload_ended(conn, len < 0 ? len : -EIO);
		return;
	}
	(void)dashio_send_announce(request);
	upload_wait(conn, false);
}

/* The upload interval has passed: upload what was stored since, if the server is still there */
static void upload_again(struct k_work *work)
{
	ARG_UNUSED(work);
	if (!server_connected || atomic_get(&uploading)) {
		return; // A new connection uploads anyway; a running upload reschedules this
	}
	if (!atomic_get(&stored_new)) {
		dashio_work_reschedule(&upload_again_work,
				       K_SECONDS(CONFIG_DASHIO_DSM_UPLOAD_INTERVAL));
		return;
	}
	send_request(&upload_conn);
}

/* A value or a clear was queued for storing: the next interval's upload has something to send */
static bool stored(bool ok)
{
	if (ok) {
		atomic_set(&stored_new, 1);
	}
	return ok;
}

/*
 * Each connection to the Dash server starts an upload, and so, while it lasts, does each upload
 * interval in which something was stored (upload_again()). On connecting, the server sets the
 * clock (its reply to the CLK the device sends); then the device asks it which stored values it
 * wants. Each upload ends with DASHIO_APP_EVT_STORE_UPLOAD_ENDED: here when there's nothing to
 * upload, the server doesn't answer or the connection drops while waiting, else when the storage
 * manager's session ends. A clock set by anything else needs no upload.
 */
static void dsm_event(const struct dashio_app_event_msg *evt)
{
	if (!dashio_conn_is_dash_server(&evt->conn)) {
		return;
	}
	switch (evt->event) {
	case DASHIO_APP_EVT_MQTT_CONNECTED:
	case DASHIO_APP_EVT_LTE_CONNECTED:
		server_connected = true;
		if (stores_controls) {
			upload_wait(&evt->conn, true);
		} else {
			dashio_dsm_upload_ended(&evt->conn, 0);
		}
		break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
	case DASHIO_APP_EVT_LTE_DISCONNECTED:
		server_connected = false;
		(void)k_work_cancel_delayable(&upload_again_work);
		atomic_set(&server_behind, 1);
		/* Still waiting for CLK or the reply; a running session ends by itself (no ACKs) */
		if (k_work_delayable_is_pending(&upload_timeout_work)) {
			(void)k_work_cancel_delayable(&upload_timeout_work);
			dashio_dsm_upload_ended(&evt->conn, -ENOTCONN);
		}
		break;
	case DASHIO_APP_EVT_CLOCK_SET:
		/* Only the clock this connection waits for: a later one (the Dash app's CLK through
		 * the server, say) would send another SDU REQUEST during the upload */
		if (!stores_controls || !waiting_clock) {
			break;
		}
		send_request(&evt->conn);
		break;
	default:
		break;
	}
}
DASHIO_EVENT_HANDLER_DEFINE(dsm, 5, dsm_event);

dashio_data_error_code_t dashio_dsm_sdu_message(dashio_controls_t data_message_type,
						const char *json_str,
						dashio_connection_t *dash_connection)
{
	switch (data_message_type) {
	case DASHIO_DATA_MSG_REQUEST:
		(void)k_work_cancel_delayable(&upload_timeout_work); // The storage manager ends it
		return (json_str != NULL) ? ddm_data_sdu_request_handler(json_str, dash_connection)
					  : DASHIO_DATA_MESSAGE_ERROR;
	case DASHIO_DATA_MSG_ACK: /* json_str: the UPDATE's hash, from a server that echoes it */
		return ddm_data_sdu_ack_handler(dash_connection, json_str);
	case DASHIO_DATA_MSG_NACK:
		LOG_WRN("SDU NACK");
		return ddm_data_sdu_nack_handler(dash_connection, json_str);
	default:
		return DASHIO_DATA_MESSAGE_ERROR;
	}
}

bool dashio_dsm_hold_from_server(dashio_controls_t control_type, const char *control_id,
				 const char *sub_id)
{
	if (!atomic_get(&server_behind)) {
		return false;
	}
	switch (control_type) {
	case DASHIO_CONTROL_TIME_GRAPH:
		return dsm_is_stored(DASHIO_DSM_TGRPH, control_id, sub_id);
	case DASHIO_CONTROL_MAP:
		return dsm_is_stored(DASHIO_DSM_MAP, control_id, sub_id);
	case DASHIO_CONTROL_LOG:
		return dsm_is_stored(DASHIO_DSM_LOG, control_id, NULL);
	default:
		return false;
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
	return dsm_add_timegraph_line(control_id, line_id, name, line_type, color, axis);
}

int dashio_store_add_log(const char *control_id)
{
	(void)dashio_storage_enable(DASHIO_CONTROL_LOG, control_id);
	stores_controls = true;
	return dsm_add_log_id(control_id);
}

int dashio_store_add_map_track(const char *control_id, const char *track_id, const char *name,
			       const char *color)
{
	(void)dashio_storage_enable(DASHIO_CONTROL_MAP, control_id);
	stores_controls = true;
	return dsm_add_map_track(control_id, track_id, name, color, false);
}

int dashio_store_add_map_position(const char *control_id, const char *track_id, const char *name,
				  const char *color)
{
	(void)dashio_storage_enable(DASHIO_CONTROL_MAP, control_id);
	stores_controls = true;
	return dsm_add_map_track(control_id, track_id, name, color, true);
}

bool dashio_store_clear_time_graph_line(const char *control_id, const char *line_id)
{
	return stored(dsm_is_stored(DASHIO_DSM_TGRPH, control_id, line_id) &&
		      dsm_store_delete(control_id, line_id));
}

bool dashio_store_clear_map_track(const char *control_id, const char *track_id)
{
	return stored(dsm_is_stored(DASHIO_DSM_MAP, control_id, track_id) &&
		      dsm_store_delete(control_id, track_id));
}

bool dashio_store_clear_event_log(const char *control_id)
{
	return stored(dsm_is_stored(DASHIO_DSM_LOG, control_id, NULL) &&
		      dsm_store_delete(control_id, NULL));
}

bool dashio_store_map_point(const char *control_id, const char *track_id, double latitude,
			    double longitude)
{
	return stored(clock_is_set() &&
		      dsm_store_map_point(control_id, track_id, latitude, longitude));
}

bool dashio_store_time_graph_float(const char *control_id, const char *line_id, float value)
{
	return stored(clock_is_set() &&
		      dsm_store_time_graph_float_data(control_id, line_id, value));
}

bool dashio_store_time_graph_bool(const char *control_id, const char *line_id, bool value)
{
	return stored(clock_is_set() && dsm_store_time_graph_bool_data(control_id, line_id, value));
}

bool dashio_store_time_graph_array(const char *control_id, const char *line_id, const char *values)
{
	return stored(clock_is_set() &&
		      dsm_store_time_graph_array_data(control_id, line_id, values, strlen(values)));
}

bool dashio_store_event_log(const char *control_id, const char *color, char **lines,
			    size_t num_lines)
{
	return stored(clock_is_set() &&
		      dsm_store_event_log_entry(control_id, color, lines, num_lines));
}
