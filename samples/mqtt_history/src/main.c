/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A temperature (simulated) on a dial and a time graph, reachable from anywhere through the Dash
 * server. Set the WiFi and Dash server login from the Dash app over Bluetooth. With
 * storage.conf, the readings are also kept in flash and uploaded to the Dash server, so the
 * time graph shows their history.
 */

#include <math.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/zbus/zbus.h>
#include <dashio.h>

LOG_MODULE_REGISTER(mqtt_history, LOG_LEVEL_INF);

#define READING_INTERVAL K_SECONDS(30)

/* Follow the connection to the Dash server. A listener runs in the publisher's thread: be quick */
static void dashio_events(const struct zbus_channel *chan)
{
	const struct dashio_app_event_msg *evt = zbus_chan_const_msg(chan);

	switch (evt->event) {
	case DASHIO_APP_EVT_NETWORK_UP:
		LOG_INF("Network up");
		break;
	case DASHIO_APP_EVT_MQTT_CONNECTED:
	case DASHIO_APP_EVT_LTE_CONNECTED:
		LOG_INF("Connected to the Dash server");
		break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
	case DASHIO_APP_EVT_LTE_DISCONNECTED:
		LOG_INF("Disconnected from the Dash server");
		break;
	case DASHIO_APP_EVT_LTE_REGISTERED:
		LOG_INF("LTE registered, RSSI %d dBm", (int)evt->value);
		break;
	case DASHIO_APP_EVT_LTE_ERROR:
		LOG_ERR("LTE can't run: %d", (int)evt->value);
		break;
	case DASHIO_APP_EVT_CLOCK_SET:
		LOG_INF("Clock set by the Dash server");
		break;
	default:
		break;
	}
}
ZBUS_LISTENER_DEFINE(dashio_events_listener, dashio_events);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, dashio_events_listener, 0);

/* Stands in for a real sensor */
static float read_temperature(void)
{
	return 20.0f + 5.0f * sinf((float)k_uptime_get() / 600000.0f);
}

int main(void)
{
	dashio_init("TempLog", "Temperature");
	dashio_init_dial("TEMP", 0);
#ifdef CONFIG_DASHIO_STORAGE_MANAGER
	/* The Dash server keeps this line's history */
	dashio_store_add_time_graph_line("TG1", "TEMP", "Temperature", "LINE", "red", 'L');
#endif

	while (1) {
		float temperature = read_temperature();

		dashio_send_dial("TEMP", temperature);
		dashio_send_debug_log(DASHIO_COLOR_WHITE, "Temperature %.2f°C, uptime %lld s",
				      (double)temperature, k_uptime_get() / 1000);
		dashio_send_time_graph_line("TG1", "TEMP", "Temperature", DASHIO_COLOR_RED, 'L',
					    temperature);
#ifdef CONFIG_DASHIO_STORAGE_MANAGER
		/* False until the Dash server has set the clock */
		(void)dashio_store_time_graph_float("TG1", "TEMP", temperature);
#endif
		k_sleep(READING_INTERVAL);
	}
	return 0;
}
