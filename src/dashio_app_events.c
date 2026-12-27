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

#if IS_ENABLED(CONFIG_DASHIO_DEBUG_EVENTS)
/* Each event's line in the Dash app's debug log (DASH_DBG) */
struct debug_event {
	const char *name;
	dashio_color_t color;
	bool neg_is_error; // A negative value is an error: show it in red
};

static const struct debug_event debug_events[] = {
	[DASHIO_APP_EVT_BLE_CONNECTED] = {"BLE connected", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_BLE_DISCONNECTED] = {"BLE disconnected", DASHIO_COLOR_ORANGE},
	[DASHIO_APP_EVT_BLE_AUTHENTICATED] = {"BLE authenticated", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_TCP_CONNECTED] = {"TCP connected", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_TCP_DISCONNECTED] = {"TCP disconnected", DASHIO_COLOR_ORANGE},
	[DASHIO_APP_EVT_TCP_AUTHENTICATED] = {"TCP authenticated", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_NETWORK_UP] = {"Network up", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_NETWORK_DOWN] = {"Network down", DASHIO_COLOR_ORANGE},
	[DASHIO_APP_EVT_WIFI_CONNECT_FAILED] = {"WiFi connect failed", DASHIO_COLOR_RED},
	[DASHIO_APP_EVT_MQTT_CONNECTED] = {"MQTT connected", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_MQTT_DISCONNECTED] = {"MQTT disconnected", DASHIO_COLOR_ORANGE},
	[DASHIO_APP_EVT_LTE_CONNECTED] = {"LTE connected", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_LTE_DISCONNECTED] = {"LTE disconnected", DASHIO_COLOR_ORANGE, true},
	[DASHIO_APP_EVT_LTE_REGISTERED] = {"LTE registered, RSSI", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_LTE_REGISTRATION_LOST] = {"LTE registration lost", DASHIO_COLOR_ORANGE},
	[DASHIO_APP_EVT_LTE_POWERED_DOWN] = {"LTE powered down", DASHIO_COLOR_WHITE, true},
	[DASHIO_APP_EVT_LTE_ERROR] = {"LTE error", DASHIO_COLOR_RED},
	[DASHIO_APP_EVT_LTE_SIGNAL_POOR] = {"LTE signal poor", DASHIO_COLOR_RED},
	[DASHIO_APP_EVT_LTE_PSM] = {"LTE asleep in PSM, TAU", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_SERVER_APP_ACTIVE] = {"Server app active", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_SERVER_APP_INACTIVE] = {"Server app inactive", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_SERVER_LOGIN_REFUSED] = {"Server login refused", DASHIO_COLOR_RED},
	[DASHIO_APP_EVT_SAF_ENDED] = {"Store and forward ended", DASHIO_COLOR_WHITE, true},
	[DASHIO_APP_EVT_CLOCK_SET] = {"Clock set", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_DEVICE_NAME_SET] = {"Device name set", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_WIFI_LOGIN_SET] = {"WiFi login set", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_DASH_LOGIN_SET] = {"Dash login set", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_PROV_SET] = {"Setting changed", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_GNSS_FIX] = {"GNSS fix", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_GNSS_FIX_FAILED] = {"GNSS fix failed", DASHIO_COLOR_ORANGE, true},
	[DASHIO_APP_EVT_BLE_KEY_CONFIRMED] = {"S2 key confirmed", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_OTA_STARTED] = {"OTA started", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_OTA_ENDED] = {"OTA ended", DASHIO_COLOR_RED},
	[DASHIO_APP_EVT_OTA_CONFIRMED] = {"OTA confirmed", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_STORE_UPLOAD_ENDED] = {"Upload ended", DASHIO_COLOR_WHITE, true},
	[DASHIO_APP_EVT_STORE_DATA_LOST] = {"Unsent data lost from", DASHIO_COLOR_RED},
	[DASHIO_APP_EVT_STORE_CLOCK_BEHIND] = {"Clock behind stored", DASHIO_COLOR_RED},
	[DASHIO_APP_EVT_REBOOTING] = {"Rebooting", DASHIO_COLOR_ORANGE},
	[DASHIO_APP_EVT_CERT_INSTALLED] = {"Certificate installed", DASHIO_COLOR_GREEN},
	[DASHIO_APP_EVT_CERT_REFUSED] = {"Certificate refused", DASHIO_COLOR_RED},
	[DASHIO_APP_EVT_INSTALLATION_SET] = {"Installation set", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_INSTALLATION_STATUS] = {"Role status", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_NFC_READ] = {"NFC tag read", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_SCREEN_OFF] = {"Screen off", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_SCREEN_ON] = {"Screen on", DASHIO_COLOR_WHITE},
	[DASHIO_APP_EVT_TASKS_LOADED] = {"Tasks loaded", DASHIO_COLOR_WHITE},
};

static const char *const conn_names[] = {
	[DASHIO_TCP_CONN] = "TCP",
	[DASHIO_BLE_PERIPHERAL_CONN] = "BLE",
	[DASHIO_MQTT_CONN] = "MQTT",
	[DASHIO_LTE_CONN] = "LTE",
	[DASHIO_SERIAL_CONN] = "serial",
	[DASHIO_DISPLAY_CONN] = "display",
};

/* On the DCM's work queue, as dashio_send_debug_log() may wait for a buffer */
static void debug_event(const struct dashio_app_event_msg *evt)
{
	const struct debug_event *de = NULL;
	char conn[16] = "";
	char value[24] = "";

	if (evt->event < ARRAY_SIZE(debug_events) && debug_events[evt->event].name != NULL) {
		de = &debug_events[evt->event];
	}
	if (evt->conn.connection < ARRAY_SIZE(conn_names) &&
	    conn_names[evt->conn.connection] != NULL) {
		snprintk(conn, sizeof(conn), " (%s)", conn_names[evt->conn.connection]);
	}
#if IS_ENABLED(CONFIG_DASHIO_EXT_CONN)
	if (evt->conn.connection == DASHIO_EXT_CONN) {
		snprintk(conn, sizeof(conn), " (%s)", dashio_ext_conn.name);
	}
#endif
	if (evt->value != 0) {
		snprintk(value, sizeof(value), " %lld", (long long)evt->value);
	}
	if (de == NULL) {
		(void)dashio_send_debug_log(DASHIO_COLOR_WHITE, "Event %d%s%s", evt->event, value,
					    conn);
		return;
	}
	(void)dashio_send_debug_log((de->neg_is_error && evt->value < 0) ? DASHIO_COLOR_RED
									  : de->color,
				    "%s%s%s", de->name, value, conn);
}
DASHIO_EVENT_HANDLER_DEFINE(debug_events, 9, debug_event);
#endif
