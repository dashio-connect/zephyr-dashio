/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A temperature logger (the sensor is simulated): a dial and a time graph, reachable from anywhere
 * through the Dash server, and an alarm when it's too hot. Set the WiFi and Dash server login from
 * the Dash app over Bluetooth.
 *
 * With storage.conf the readings are kept in flash, and the logger connects to the Dash server
 * every 10 minutes ("Connect every" in the app): the server takes the readings stored since the
 * last time, the logger picks up the settings changed in the app meanwhile (store and forward:
 * SAF in the layout), and it disconnects once the upload has finished and the server has sent
 * those settings. It connects at once to
 * send an alarm. Without storage.conf it has nowhere to keep readings, so it stays connected.
 *
 * Bluetooth, for setting the logger up from the app, only runs after the board's BLE button is
 * pressed (CONFIG_DASHIO_BLE_BUTTON_DEFAULT_ON).
 *
 * One thread, main, owns the logger: the handlers for the Dash app's messages, the library's
 * events and the timers only post commands to it.
 */

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/zbus/zbus.h>
#include <dashio.h>

LOG_MODULE_REGISTER(mqtt_history, LOG_LEVEL_INF);

#define CONNECT_LIMIT K_MINUTES(5) /* Give up on a connection that hasn't uploaded by then */
#define ALARM_RESET   1.0f /* The alarm is sent again once it has been this far below its level */

static const char *log_rates[] = {"10 s", "30 s", "1 min", "5 min", "15 min"};
static const int log_rate_s[] = {10, 30, 60, 300, 900};
static const char *upload_rates[] = {"Always", "5 min", "10 min", "15 min", "1 hour", "6 hours"};
static const int upload_rate_s[] = {0, 300, 600, 900, 3600, 6 * 3600}; /* 0: stay connected */

BUILD_ASSERT(ARRAY_SIZE(log_rates) == ARRAY_SIZE(log_rate_s));
BUILD_ASSERT(ARRAY_SIZE(upload_rates) == ARRAY_SIZE(upload_rate_s));

/* The settings the Dash app changes, kept in flash. dashio_init() loads them. */
static struct templog_settings {
	uint8_t log_rate;    /* Index into log_rates */
	uint8_t upload_rate; /* Index into upload_rates */
	float alarm_above;   /* °C */
} settings = {.log_rate = 1, .upload_rate = 2, .alarm_above = 30.0f};

static int settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	struct templog_settings loaded;

	if (strcmp(name, "settings") != 0) {
		return -ENOENT;
	}
	if (len != sizeof(loaded) || read_cb(cb_arg, &loaded, sizeof(loaded)) != sizeof(loaded) ||
	    loaded.log_rate >= ARRAY_SIZE(log_rates) ||
	    loaded.upload_rate >= ARRAY_SIZE(upload_rates)) {
		return -EINVAL; /* Saved by a build with other settings: keep the defaults */
	}
	settings = loaded;
	return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(templog, "templog", NULL, settings_set, NULL, NULL);

static void settings_changed(void)
{
	if (settings_save_one("templog/settings", &settings, sizeof(settings)) != 0) {
		LOG_ERR("Settings not saved");
	}
}

/* What the logger is asked to do */
enum command_type {
	CMD_READ,          /* Time for a reading */
	CMD_CONNECT,       /* Time to connect to the Dash server, or a new login to try */
	CMD_CONNECT_LIMIT, /* The connection hasn't uploaded in CONNECT_LIMIT */
	CMD_CONNECTED,
	CMD_DISCONNECTED,
	CMD_UPLOAD_ENDED,
	CMD_SAF_ENDED, /* The Dash server's held settings have been handled */
	CMD_LOG_RATE,
	CMD_UPLOAD_RATE,
	CMD_ALARM_ABOVE,
};

struct command {
	enum command_type type;
	union {
		int position;
		float value;
	};
};

K_MSGQ_DEFINE(commands, sizeof(struct command), 8, 4);

static void post(const struct command *cmd)
{
	if (k_msgq_put(&commands, cmd, K_NO_WAIT) != 0) {
		LOG_WRN("Command %d dropped: the logger is busy", cmd->type);
	}
}

static void timer_expired(struct k_timer *timer)
{
	post(&(struct command){.type = (enum command_type)(uintptr_t)k_timer_user_data_get(timer)});
}

K_TIMER_DEFINE(read_timer, timer_expired, NULL);
K_TIMER_DEFINE(connect_timer, timer_expired, NULL);
K_TIMER_DEFINE(limit_timer, timer_expired, NULL);

static void start_timer(struct k_timer *timer, enum command_type type, k_timeout_t delay,
			k_timeout_t period)
{
	k_timer_user_data_set(timer, (void *)(uintptr_t)type);
	k_timer_start(timer, delay, period);
}

/* --- The connection to the Dash server --- */

static bool server_on = true; /* dashio_init() turns it on */
static bool server_connected;
static bool uploading; /* Connected, or connecting, until the stored readings are uploaded */
/* On this connection: the upload has ended, the held settings have been handled */
static bool upload_ended;
static bool saf_ended;

static void server_enable(bool on)
{
	if (on == server_on) {
		return;
	}
	server_on = on;
	LOG_INF("%s the Dash server", on ? "Connecting to" : "Disconnecting from");
	/* WiFi (MQTT), or LTE when it's the only one or the one turned on at startup */
	if (IS_ENABLED(CONFIG_DASHIO_LTE) && (!IS_ENABLED(CONFIG_DASHIO_MQTT) ||
					      IS_ENABLED(CONFIG_DASHIO_DASH_SERVER_DEFAULT_LTE))) {
		(void)dashio_lte_enable(on);
	} else {
		(void)dashio_mqtt_enable(on);
	}
}

/*
 * How long LTE stays off between connections: the upload interval. With an EG800G the modem then
 * sleeps in PSM in between, still registered, and connects again without an attach.
 */
static void set_off_time(void)
{
	int every =
		IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER) ? upload_rate_s[settings.upload_rate] : 0;

	if (IS_ENABLED(CONFIG_DASHIO_LTE)) {
		(void)dashio_lte_set_off_time(every);
	}
}

/* Connect until the stored readings are uploaded, or CONNECT_LIMIT */
static void upload(void)
{
	k_timer_stop(&connect_timer);
	server_enable(true);
	if (!uploading) {
		uploading = true;
		start_timer(&limit_timer, CMD_CONNECT_LIMIT, CONNECT_LIMIT, K_NO_WAIT);
	}
}

/* Disconnect until the next upload. "Always", or without the storage manager: stay connected. */
static void upload_done(void)
{
	int every = upload_rate_s[settings.upload_rate];

	uploading = false;
	k_timer_stop(&limit_timer);
	if (IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER) && every > 0) {
		server_enable(false);
		start_timer(&connect_timer, CMD_CONNECT, K_SECONDS(every), K_NO_WAIT);
	}
}

/* --- Readings and the alarm --- */

static bool alarm_armed = true;
static bool alarm_pending; /* To send once connected */
static float alarm_temperature;

/* Stands in for a real sensor */
static float read_temperature(void)
{
	return 20.0f + 5.0f * sinf((float)k_uptime_get() / 600000.0f);
}

static void send_alarm(void)
{
	char body[48];

	snprintf(body, sizeof(body), "%.1f°C, above %.1f°C", (double)alarm_temperature,
		 (double)settings.alarm_above);
	if (dashio_send_alarm("HOT", "Too hot", body) == 0) {
		alarm_pending = false;
	}
}

static void check_alarm(float temperature)
{
	if (alarm_armed && temperature > settings.alarm_above) {
		alarm_armed = false;
		alarm_pending = true;
		alarm_temperature = temperature;
		LOG_WRN("Too hot: %.1f°C", (double)temperature);
		if (server_connected) {
			send_alarm();
		} else {
			upload(); /* Sent once connected */
		}
	} else if (!alarm_armed && temperature < settings.alarm_above - ALARM_RESET) {
		alarm_armed = true;
	}
}

static void take_reading(void)
{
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
	check_alarm(temperature);
}

static void handle(const struct command *cmd)
{
	switch (cmd->type) {
	case CMD_READ:
		take_reading();
		break;
	case CMD_CONNECT:
		upload();
		break;
	case CMD_CONNECT_LIMIT:
		LOG_WRN("No upload in time: trying again later");
		upload_done();
		break;
	case CMD_CONNECTED:
		server_connected = true;
		upload_ended = false;
		saf_ended = false;
		if (alarm_pending) {
			send_alarm();
		}
		break;
	case CMD_DISCONNECTED:
		server_connected = false;
		break;
	case CMD_UPLOAD_ENDED:
	case CMD_SAF_ENDED:
		/* Both come once per connection. Turning the connection off sends what's queued first:
		 * the settings' replies, and the layout if the server asked for it */
		upload_ended |= (cmd->type == CMD_UPLOAD_ENDED);
		saf_ended |= (cmd->type == CMD_SAF_ENDED);
		if (uploading && upload_ended && saf_ended) {
			upload_done();
		}
		break;
	case CMD_LOG_RATE:
		if (cmd->position >= 0 && cmd->position < (int)ARRAY_SIZE(log_rates)) {
			settings.log_rate = cmd->position;
			settings_changed();
			start_timer(&read_timer, CMD_READ, K_SECONDS(log_rate_s[settings.log_rate]),
				    K_SECONDS(log_rate_s[settings.log_rate]));
			LOG_INF("Logging every %s", log_rates[settings.log_rate]);
		}
		dashio_send_selector_position("LOGRATE", settings.log_rate);
		break;
	case CMD_UPLOAD_RATE:
		if (cmd->position >= 0 && cmd->position < (int)ARRAY_SIZE(upload_rates)) {
			settings.upload_rate = cmd->position;
			settings_changed();
			set_off_time();
			LOG_INF("Connecting every %s", upload_rates[settings.upload_rate]);
			/* The new schedule starts now, or after the upload under way */
			if (upload_rate_s[settings.upload_rate] == 0) {
				upload(); /* And stays connected */
			} else if (!uploading) {
				upload_done();
			}
		}
		dashio_send_selector_position("UPLOAD", settings.upload_rate);
		break;
	case CMD_ALARM_ABOVE:
		settings.alarm_above = roundf(cmd->value * 10.0f) / 10.0f;
		settings_changed();
		alarm_armed = true; /* The next reading checks the new level */
		dashio_send_knob("ALARM", settings.alarm_above);
		LOG_INF("Alarm above %.1f°C", (double)settings.alarm_above);
		break;
	}
}

/* --- The Dash app's messages: posted to the logger --- */

static void log_rate_handler(const dashio_rx_msg_t *msg)
{
	post(&(struct command){.type = CMD_LOG_RATE, .position = msg->control_data.rx_int_value});
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SELECTOR, "LOGRATE", log_rate_handler);

static void upload_rate_handler(const dashio_rx_msg_t *msg)
{
	post(&(struct command){.type = CMD_UPLOAD_RATE,
			       .position = msg->control_data.rx_int_value});
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SELECTOR, "UPLOAD", upload_rate_handler);

static void alarm_handler(const dashio_rx_msg_t *msg)
{
	post(&(struct command){.type = CMD_ALARM_ABOVE, .value = msg->control_data.rx_float_value});
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_KNOB, "ALARM", alarm_handler);

/* --- The library's events. A listener runs in the publisher's thread: be quick --- */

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
		post(&(struct command){.type = CMD_CONNECTED});
		break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
	case DASHIO_APP_EVT_LTE_DISCONNECTED:
		LOG_INF("Disconnected from the Dash server");
		post(&(struct command){.type = CMD_DISCONNECTED});
		break;
	case DASHIO_APP_EVT_LTE_REGISTERED:
		if (evt->value != 0) {
			LOG_INF("LTE registered, RSSI %d dBm", (int)evt->value);
		} else {
			LOG_INF("LTE registered, RSSI unknown");
		}
		break;
	case DASHIO_APP_EVT_LTE_PSM:
		LOG_INF("LTE modem asleep in PSM, TAU %d s", (int)evt->value);
		break;
	case DASHIO_APP_EVT_LTE_ERROR:
		LOG_ERR("LTE can't run: %d", (int)evt->value);
		break;
	case DASHIO_APP_EVT_CLOCK_SET:
		LOG_INF("Clock set by the Dash server");
		break;
	case DASHIO_APP_EVT_STORE_UPLOAD_ENDED:
		LOG_INF("Upload ended: %d", (int)evt->value);
		post(&(struct command){.type = CMD_UPLOAD_ENDED});
		break;
	case DASHIO_APP_EVT_SAF_ENDED:
		LOG_INF("Held settings handled: %d", (int)evt->value);
		post(&(struct command){.type = CMD_SAF_ENDED});
		break;
	case DASHIO_APP_EVT_WIFI_LOGIN_SET:
	case DASHIO_APP_EVT_DASH_LOGIN_SET: /* Try the new login now */
		post(&(struct command){.type = CMD_CONNECT});
		break;
	default:
		break;
	}
}
ZBUS_LISTENER_DEFINE(dashio_events_listener, dashio_events);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, dashio_events_listener, 0);

int main(void)
{
	struct command cmd;

	dashio_init("TempLog", "Temperature"); /* Loads the settings too */
	set_off_time(); /* In time for the modem's start-up, which asks the network for PSM */

	/* Every control's state, for the app's status request and the Dash server's store */
	dashio_init_dial("TEMP", 0);
	dashio_init_selector("LOGRATE", settings.log_rate, log_rates, ARRAY_SIZE(log_rates));
	dashio_init_selector("UPLOAD", settings.upload_rate, upload_rates,
			     ARRAY_SIZE(upload_rates));
	dashio_init_knob("ALARM", settings.alarm_above);
#ifdef CONFIG_DASHIO_STORAGE_MANAGER
	/* The Dash server keeps this line's history */
	dashio_store_add_time_graph_line("TG1", "TEMP", "Temperature", "LINE", "red", 'L');
#endif

	LOG_INF("Logging every %s, connecting every %s", log_rates[settings.log_rate],
		IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER) ? upload_rates[settings.upload_rate]
							  : upload_rates[0]);
	start_timer(&read_timer, CMD_READ, K_NO_WAIT, K_SECONDS(log_rate_s[settings.log_rate]));
	upload(); /* The first connection also sets the clock, which storing needs */

	while (k_msgq_get(&commands, &cmd, K_FOREVER) == 0) {
		handle(&cmd);
	}
	return 0;
}
