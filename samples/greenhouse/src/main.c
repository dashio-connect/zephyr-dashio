/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A greenhouse controller. It switches a heater, fan and grow lights from the temperature and
 * humidity, and you monitor and adjust it from the Dash app, over Bluetooth or from anywhere
 * through the Dash server.
 *
 * - Auto mode: the heater holds the target temperature; the fan vents when it's too hot or too
 *   humid; the lights follow their on and off times. Manual mode: the buttons switch the outputs.
 * - Alarms for frost, overheating, very high humidity and a failed sensor; an event log of every
 *   change; a climate time graph whose history the Dash server keeps.
 * - The settings are saved in flash. Those changed less often are in the app's provisioning menu.
 *
 * One thread, the controller, owns the greenhouse. The handlers for the Dash app's messages, the
 * library's events and the timers only post commands to it, so nothing needs a lock and the
 * handlers never wait (they run on the library's connection manager thread).
 */

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/clock.h>
#include <zephyr/zbus/zbus.h>
#include <dashio.h>
#include "greenhouse.h"

LOG_MODULE_REGISTER(greenhouse, LOG_LEVEL_INF);

#define CONTROL_PERIOD      K_SECONDS(5)  /* Read the sensor and update the outputs */
#define GRAPH_PERIOD        K_SECONDS(60) /* A point on the climate graph */
#define TABLE_PERIOD        K_SECONDS(30) /* The device table */
#define SAVE_DELAY          K_SECONDS(5)  /* Settings are saved once they stop changing */
#define HEATER_HYSTERESIS   0.5f /* Heater on below target - this, off above target + this */
#define FAN_OFFSET          3.0f /* The fan vents above target + this */
#define HUMIDITY_HYSTERESIS 5.0f /* The fan stops once humidity is this far below the maximum */
#define FROST_ALARM         4.0f
#define HEAT_ALARM          35.0f
#define HUMIDITY_ALARM      95.0f

static const char *modes[] = {"Auto", "Manual"};
static const char *const output_ids[] = {"HEATER", "FAN", "LIGHTS"};
static const char *const output_names[] = {"Heater", "Fan", "Lights"};

enum output {
	HEATER,
	FAN,
	LIGHTS,
	OUTPUT_COUNT,
};

/* What the controller thread is asked to do */
enum command_type {
	CMD_CONTROL_TICK,
	CMD_GRAPH_TICK,
	CMD_TABLE_TICK,
	CMD_SAVE,
	CMD_TARGET,
	CMD_MODE,
	CMD_OUTPUT,
	CMD_MAX_HUMIDITY,
	CMD_LIGHTS_ON,
	CMD_LIGHTS_OFF,
	CMD_LOG,     /* A line for the event log */
	CMD_STARTED, /* The clock is set: the first event log entry */
};

struct command {
	enum command_type type;
	union {
		float value;
		int position;
		enum output output;
		char text[32];
	};
};

K_MSGQ_DEFINE(commands, sizeof(struct command), 8, 4);

static void post(const struct command *cmd)
{
	if (k_msgq_put(&commands, cmd, K_NO_WAIT) != 0) {
		LOG_WRN("Command %d dropped: the controller is busy", cmd->type);
	}
}

/* The controller thread's state */
static bool outputs[OUTPUT_COUNT];
static float temperature, humidity;
static bool sensor_ok = true;

enum alarm {
	ALARM_FROST = BIT(0),
	ALARM_HEAT = BIT(1),
	ALARM_HUMIDITY = BIT(2),
	ALARM_SENSOR = BIT(3),
};
static uint32_t active_alarms;

/* --- Timers: each posts its tick --- */

static void timer_expired(struct k_timer *timer)
{
	struct command cmd = {.type = (enum command_type)(uintptr_t)k_timer_user_data_get(timer)};

	post(&cmd);
}

K_TIMER_DEFINE(control_timer, timer_expired, NULL);
K_TIMER_DEFINE(graph_timer, timer_expired, NULL);
K_TIMER_DEFINE(table_timer, timer_expired, NULL);
K_TIMER_DEFINE(save_timer, timer_expired, NULL);

static void start_timer(struct k_timer *timer, enum command_type type, k_timeout_t delay,
			k_timeout_t period)
{
	k_timer_user_data_set(timer, (void *)(uintptr_t)type);
	k_timer_start(timer, delay, period);
}

/* --- The event log --- */

/* Each kind of entry has a colour, by name for the storage manager */
enum event_kind {
	EVENT_INFO,
	EVENT_OUTPUT,
	EVENT_WARNING,
	EVENT_ALARM,
	EVENT_CLEARED,
};

static const struct {
	dashio_color_t color;
	const char *name;
} event_colors[] = {
	[EVENT_INFO] = {DASHIO_COLOR_WHITE, "white"},
	[EVENT_OUTPUT] = {DASHIO_COLOR_YELLOW, "yellow"},
	[EVENT_WARNING] = {DASHIO_COLOR_ORANGE, "orange"},
	[EVENT_ALARM] = {DASHIO_COLOR_RED, "red"},
	[EVENT_CLEARED] = {DASHIO_COLOR_LIME, "lime"},
};

static void log_event(enum event_kind kind, const char *format, ...)
{
	char text[64];
	const char *lines[] = {text};
	va_list args;

	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);

	LOG_INF("%s", text);
	dashio_send_event_log("EVENTS", event_colors[kind].color, lines, ARRAY_SIZE(lines));
#ifdef CONFIG_DASHIO_STORAGE_MANAGER
	/* Kept in flash for the Dash server; false until the clock is set */
	(void)dashio_store_event_log("EVENTS", event_colors[kind].name, (char **)lines,
				     ARRAY_SIZE(lines));
#endif
}

/* --- Sending states to the Dash app --- */

static void send_outputs(void)
{
	for (size_t i = 0; i < OUTPUT_COUNT; i++) {
		dashio_send_button(output_ids[i],
				   outputs[i] ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
	}
}

static void send_lights_time(const char *id, int16_t minutes)
{
	char text[16];

	time_format(text, sizeof(text), minutes, settings.utc_offset);
	dashio_send_text_box(id, text, DASHIO_COLOR_WHITE);
}

static void send_status(void)
{
	char text[48];
	const char *state;

	if (!sensor_ok) {
		state = "Sensor failed";
	} else if (outputs[HEATER]) {
		state = "Heating";
	} else if (outputs[FAN]) {
		state = "Venting";
	} else {
		state = "Idle";
	}
	snprintf(text, sizeof(text), "%s: %s", modes[settings.mode], state);
	dashio_send_text_box("STATUS", text, sensor_ok ? DASHIO_COLOR_WHITE : DASHIO_COLOR_RED);
}

/* --- Control --- */

/* Local time in minutes past midnight, or -1 until the clock is set (e.g. by the Dash server) */
static int local_minutes(void)
{
	struct timespec now;

	if (!dashio_clock_valid() || sys_clock_gettime(SYS_CLOCK_REALTIME, &now) != 0) {
		return -1;
	}
	return (int)(((now.tv_sec / 60 + settings.utc_offset) % (24 * 60) + 24 * 60) % (24 * 60));
}

static bool lights_scheduled_on(void)
{
	int now = local_minutes();

	if (now < 0) {
		return outputs[LIGHTS]; /* Leave them until the time is known */
	}
	if (settings.lights_on <= settings.lights_off) {
		return now >= settings.lights_on && now < settings.lights_off;
	}
	return now >= settings.lights_on || now < settings.lights_off; /* On overnight */
}

/* Switch the outputs, and log and send any that changed */
static void set_outputs(const bool new_outputs[OUTPUT_COUNT], const char *reason)
{
	for (size_t i = 0; i < OUTPUT_COUNT; i++) {
		if (outputs[i] != new_outputs[i]) {
			outputs[i] = new_outputs[i];
			log_event(EVENT_OUTPUT, "%s %s (%s)", output_names[i],
				  outputs[i] ? "on" : "off", reason);
		}
	}
	io_set_outputs(outputs[HEATER], outputs[FAN], outputs[LIGHTS]);
	send_outputs();
}

static void auto_control(void)
{
	bool next[OUTPUT_COUNT] = {outputs[HEATER], outputs[FAN], lights_scheduled_on()};

	if (!sensor_ok) {
		next[HEATER] = false; /* Safe without a temperature */
		next[FAN] = false;
	} else {
		if (temperature < settings.target - HEATER_HYSTERESIS) {
			next[HEATER] = true;
		} else if (temperature > settings.target + HEATER_HYSTERESIS) {
			next[HEATER] = false;
		}

		if (temperature > settings.target + FAN_OFFSET ||
		    humidity > settings.max_humidity) {
			next[FAN] = true;
		} else if (temperature < settings.target + FAN_OFFSET - 1.0f &&
			   humidity < settings.max_humidity - HUMIDITY_HYSTERESIS) {
			next[FAN] = false;
		}
		if (next[FAN]) {
			next[HEATER] = false; /* Don't heat air that's being vented */
		}
	}
	set_outputs(next, "auto");
}

/* An alarm once when its condition starts, and an event when it clears */
static void check_alarm(enum alarm alarm, bool active, const char *message)
{
	if (active && !(active_alarms & alarm)) {
		active_alarms |= alarm;
		dashio_send_alarm("ALARM", "Greenhouse Alarm", message);
		log_event(EVENT_ALARM, "%s", message);
	} else if (!active && (active_alarms & alarm)) {
		active_alarms &= ~alarm;
		log_event(EVENT_CLEARED, "Cleared: %s", message);
	}
}

static void control_tick(void)
{
	char message[48];
	bool ok = io_read(&temperature, &humidity) == 0;

	if (ok != sensor_ok) {
		sensor_ok = ok;
		check_alarm(ALARM_SENSOR, !ok, "Sensor failed");
	}
	if (sensor_ok) {
		dashio_send_debug_log(DASHIO_COLOR_WHITE, "Read %.2f°C, %.1f%%", (double)temperature,
				      (double)humidity);
	} else {
		dashio_send_debug_log(DASHIO_COLOR_RED, "Sensor read failed");
	}
	if (sensor_ok) {
		dashio_send_dial("TEMP", temperature);
		dashio_send_dial("HUMID", humidity);
		dashio_send_knob_dial("TARGET", temperature);
		dashio_send_single_bar("MAXHUM", roundf(humidity)); /* Humidity against the limit */
	} else {
		dashio_send_dial_na("TEMP");
		dashio_send_dial_na("HUMID");
		dashio_send_knob_dial_na("TARGET");
	}

	if (settings.mode == MODE_AUTO) {
		auto_control();
	}
	send_status();

	if (sensor_ok) {
		snprintf(message, sizeof(message), "Frost risk: %.1f°C", (double)temperature);
		check_alarm(ALARM_FROST, temperature < FROST_ALARM, message);
		snprintf(message, sizeof(message), "Too hot: %.1f°C", (double)temperature);
		check_alarm(ALARM_HEAT, temperature > HEAT_ALARM, message);
		snprintf(message, sizeof(message), "Humidity very high: %.0f%%", (double)humidity);
		check_alarm(ALARM_HUMIDITY, humidity > HUMIDITY_ALARM, message);
	}
}

/* Each point has the time, so points are only sent once the Dash server has set the clock */
static void graph_tick(void)
{
	if (!sensor_ok) {
		return;
	}
	dashio_send_time_graph_line("CLIMATE", "TEMP", "Temperature", DASHIO_COLOR_RED, 'L',
				    temperature);
	dashio_send_time_graph_line("CLIMATE", "TARGET", "Target", DASHIO_COLOR_ORANGE, 'L',
				    settings.target);
	dashio_send_time_graph_line("CLIMATE", "HUMID", "Humidity", DASHIO_COLOR_DODGER_BLUE, 'R',
				    humidity);
#ifdef CONFIG_DASHIO_STORAGE_MANAGER
	(void)dashio_store_time_graph_float("CLIMATE", "TEMP", temperature);
	(void)dashio_store_time_graph_float("CLIMATE", "TARGET", settings.target);
	(void)dashio_store_time_graph_float("CLIMATE", "HUMID", humidity);
#endif
}

/* A setting changed: save it once they stop changing (e.g. while a knob is turned) */
static void settings_changed(void)
{
	start_timer(&save_timer, CMD_SAVE, SAVE_DELAY, K_NO_WAIT);
}

static void set_lights_time(const char *id, const char *name, const char *text, int16_t *setting)
{
	int16_t minutes, utc_offset = settings.utc_offset;

	if (time_parse(text, &minutes, &utc_offset) != 0) {
		log_event(EVENT_WARNING, "Not a time: %s", text);
	} else {
		*setting = minutes;
		settings.utc_offset = utc_offset;
		settings_changed();
		log_event(EVENT_INFO, "%s at %02d:%02d", name, minutes / 60, minutes % 60);
	}
	send_lights_time(id, *setting);
}

static void handle(const struct command *cmd)
{
	switch (cmd->type) {
	case CMD_CONTROL_TICK:
		control_tick();
		break;
	case CMD_GRAPH_TICK:
		graph_tick();
		break;
	case CMD_TABLE_TICK:
		system_table_send();
		break;
	case CMD_SAVE:
		if (settings_save_greenhouse() != 0) {
			LOG_ERR("Settings not saved");
		}
		break;
	case CMD_TARGET:
		settings.target = roundf(cmd->value * 10.0f) / 10.0f;
		settings_changed();
		dashio_send_knob("TARGET", settings.target);
		log_event(EVENT_INFO, "Target set to %.1f°C", (double)settings.target);
		break;
	case CMD_MODE:
		if (cmd->position >= 0 && cmd->position < (int)ARRAY_SIZE(modes)) {
			settings.mode = cmd->position;
			settings_changed();
			log_event(EVENT_INFO, "%s mode", modes[settings.mode]);
			control_tick(); /* Auto takes over straight away */
		}
		dashio_send_selector_position("MODE", settings.mode);
		send_status();
		break;
	case CMD_OUTPUT:
		if (settings.mode == MODE_AUTO) {
			log_event(EVENT_WARNING, "Switch to Manual mode to control the %s",
				  output_names[cmd->output]);
			send_outputs(); /* Put the app's button back */
		} else {
			bool next[OUTPUT_COUNT];

			memcpy(next, outputs, sizeof(next));
			next[cmd->output] = !next[cmd->output];
			set_outputs(next, "manual");
			send_status();
		}
		break;
	case CMD_MAX_HUMIDITY:
		settings.max_humidity = roundf(cmd->value);
		settings_changed();
		dashio_send_slider("MAXHUM", settings.max_humidity);
		log_event(EVENT_INFO, "Max humidity set to %.0f%%", (double)settings.max_humidity);
		break;
	case CMD_LIGHTS_ON:
		set_lights_time("LT_ON", "Lights on", cmd->text, &settings.lights_on);
		break;
	case CMD_LIGHTS_OFF:
		set_lights_time("LT_OFF", "Lights off", cmd->text, &settings.lights_off);
		break;
	case CMD_LOG:
		log_event(EVENT_INFO, "%s", cmd->text);
		break;
	case CMD_STARTED:
		log_event(EVENT_CLEARED, "Started in %s mode", modes[settings.mode]);
		break;
	}
}

/* --- The Dash app's messages: posted to the controller --- */

static void target_handler(const dashio_rx_msg_t *msg)
{
	post(&(struct command){.type = CMD_TARGET, .value = msg->control_data.rx_float_value});
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_KNOB, "TARGET", target_handler);

static void mode_handler(const dashio_rx_msg_t *msg)
{
	post(&(struct command){.type = CMD_MODE, .position = msg->control_data.rx_int_value});
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SELECTOR, "MODE", mode_handler);

/* One handler for the three buttons: msg->control_id says which */
static void output_handler(const dashio_rx_msg_t *msg)
{
	for (size_t i = 0; i < OUTPUT_COUNT; i++) {
		if (strcmp(msg->control_id, output_ids[i]) == 0) {
			post(&(struct command){.type = CMD_OUTPUT, .output = i});
		}
	}
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "HEATER", output_handler);
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "FAN", output_handler);
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "LIGHTS", output_handler);

static void max_humidity_handler(const dashio_rx_msg_t *msg)
{
	post(&(struct command){.type = CMD_MAX_HUMIDITY,
			       .value = msg->control_data.rx_float_value});
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SLIDER, "MAXHUM", max_humidity_handler);

/* The text is only valid during the call: the command takes a copy */
static void lights_time_handler(const dashio_rx_msg_t *msg)
{
	struct command cmd = {
		.type = strcmp(msg->control_id, "LT_ON") == 0 ? CMD_LIGHTS_ON : CMD_LIGHTS_OFF,
	};

	strncpy(cmd.text, msg->control_data.text, sizeof(cmd.text) - 1);
	post(&cmd);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_TEXT, "LT_ON", lights_time_handler);
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_TEXT, "LT_OFF", lights_time_handler);

/* --- The library's events. A listener runs in the publisher's thread: be quick --- */

static void post_log(const char *text)
{
	struct command cmd = {.type = CMD_LOG};

	strncpy(cmd.text, text, sizeof(cmd.text) - 1);
	post(&cmd);
}

static void dashio_events(const struct zbus_channel *chan)
{
	const struct dashio_app_event_msg *evt = zbus_chan_const_msg(chan);
	static bool clock_set;

	switch (evt->event) {
	case DASHIO_APP_EVT_MQTT_CONNECTED:
	case DASHIO_APP_EVT_LTE_CONNECTED:
		LOG_INF("Connected to the Dash server");
		break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
	case DASHIO_APP_EVT_LTE_DISCONNECTED:
		LOG_INF("Disconnected from the Dash server");
		break;
	case DASHIO_APP_EVT_CLOCK_SET: /* Each time MQTT connects */
		if (!clock_set) {
			/*
			 * An entry sent before the Dash server is connected is lost, and has no
			 * time until it sets the clock: so the first entry is sent now
			 */
			clock_set = true;
			post(&(struct command){.type = CMD_STARTED});
		}
		break;
	case DASHIO_APP_EVT_DEVICE_NAME_SET:
		post_log("Renamed in the app");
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
	char text[16];
	char status[] = "Starting";

	io_init();
	if (!dashio_init("Greenhouse", "Greenhouse")) { /* Loads the settings too */
		LOG_WRN("Not everything started: see the log");
	}

	/* Every control's state, for the app's status request */
	dashio_init_knob("TARGET", settings.target);
	dashio_init_selector("MODE", settings.mode, modes, ARRAY_SIZE(modes));
	for (size_t i = 0; i < OUTPUT_COUNT; i++) {
		dashio_init_button(output_ids[i], DASHIO_BUTTON_OFF);
	}
	dashio_init_text_box("STATUS", status, DASHIO_COLOR_WHITE);
	dashio_init_slider("MAXHUM", settings.max_humidity);
	time_format(text, sizeof(text), settings.lights_on, settings.utc_offset);
	dashio_init_text_box("LT_ON", text, DASHIO_COLOR_WHITE);
	time_format(text, sizeof(text), settings.lights_off, settings.utc_offset);
	dashio_init_text_box("LT_OFF", text, DASHIO_COLOR_WHITE);
	system_table_init();

	/* The history of the graph and log, for the app */
#ifdef CONFIG_DASHIO_STORAGE_MANAGER
	/* Kept in flash and uploaded, so there are no gaps while the device is offline */
	dashio_store_add_time_graph_line("CLIMATE", "TEMP", "Temperature", "LINE", "red", 'L');
	dashio_store_add_time_graph_line("CLIMATE", "TARGET", "Target", "LINE", "orange", 'L');
	dashio_store_add_time_graph_line("CLIMATE", "HUMID", "Humidity", "LINE", "dodgerblue", 'R');
	dashio_store_add_log("EVENTS");
#else
	/* Kept by the Dash server, from what the device sends while connected */
	dashio_storage_enable(DASHIO_CONTROL_TIME_GRAPH, "CLIMATE");
	dashio_storage_enable(DASHIO_CONTROL_LOG, "EVENTS");
#endif

	LOG_INF("Started in %s mode", modes[settings.mode]);
	start_timer(&control_timer, CMD_CONTROL_TICK, K_NO_WAIT, CONTROL_PERIOD);
	start_timer(&graph_timer, CMD_GRAPH_TICK, K_SECONDS(2), GRAPH_PERIOD);
	start_timer(&table_timer, CMD_TABLE_TICK, K_SECONDS(1), TABLE_PERIOD);

	/* The controller */
	while (k_msgq_get(&commands, &cmd, K_FOREVER) == 0) {
		handle(&cmd);
	}
	return 0;
}
