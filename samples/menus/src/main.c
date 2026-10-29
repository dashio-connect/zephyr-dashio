/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A lamp, to show Menus, a ButtonGroup and the Dash app's provisioning menu. The view has a text
 * box with the lamp's state, a Menu with its level and colour, and a ButtonGroup to turn it on,
 * off or to auto. The provisioning menu (the device's settings in the app) has the room's name and
 * a maximum level. The layout, config_1.c64, is made by layout.py.
 *
 * The library replies with the states of a Menu's or ButtonGroup's controls when the app opens it,
 * so the application only keeps their states up to date.
 */

#include <stdio.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#include <dashio.h>

LOG_MODULE_REGISTER(menus, LOG_LEVEL_INF);

static const char *const modes[] = {"ON", "OFF", "AUTO"};
static const char *colours[] = {"Warm", "Neutral", "Cool"};

static size_t mode;
static float level = 60.0f;
static uint8_t colour;
static char room[32] = "Lounge";
static float max_level = 100.0f;

/* The text box on the view: e.g. "Lounge: ON, 60%, Warm" */
static void format_state(char *text, size_t size)
{
	snprintf(text, size, "%s: %s, %d%%, %s", room, modes[mode], (int)level, colours[colour]);
}

static void send_state(void)
{
	char text[64];

	format_state(text, sizeof(text));
	dashio_send_text_box("STATE", text, DASHIO_COLOR_WHITE);
}

static void level_handler(const dashio_rx_msg_t *msg)
{
	level = MIN(msg->control_data.rx_float_value, max_level);
	dashio_send_slider("LEVEL", level);
	send_state();
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SLIDER, "LEVEL", level_handler);

static void colour_handler(const dashio_rx_msg_t *msg)
{
	if (msg->control_data.rx_int_value >= 0 &&
	    msg->control_data.rx_int_value < (int)ARRAY_SIZE(colours)) {
		colour = msg->control_data.rx_int_value;
	}
	dashio_send_selector_position("COLOUR", colour);
	send_state();
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SELECTOR, "COLOUR", colour_handler);

/* One handler for the ButtonGroup's three buttons: msg->control_id says which */
static void mode_handler(const dashio_rx_msg_t *msg)
{
	for (size_t i = 0; i < ARRAY_SIZE(modes); i++) {
		if (strcmp(msg->control_id, modes[i]) == 0) {
			mode = i;
		}
	}
	for (size_t i = 0; i < ARRAY_SIZE(modes); i++) {
		dashio_send_button(modes[i], i == mode ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
	}
	send_state();
	dashio_send_debug_log(DASHIO_COLOR_WHITE, "Mode %s, from button %s", modes[mode],
			      msg->control_id);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "ON", mode_handler);
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "OFF", mode_handler);
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "AUTO", mode_handler);

static void room_handler(const dashio_rx_msg_t *msg)
{
	snprintf(room, sizeof(room), "%s", msg->control_data.text); /* msg is only valid here */
	dashio_send_text_box("ROOM", room, DASHIO_COLOR_WHITE);
	send_state();
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_TEXT, "ROOM", room_handler);

static void max_level_handler(const dashio_rx_msg_t *msg)
{
	max_level = msg->control_data.rx_float_value;
	dashio_send_slider("MAXLVL", max_level);
	if (level > max_level) {
		level = max_level;
		dashio_send_slider("LEVEL", level);
		send_state();
	}
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SLIDER, "MAXLVL", max_level_handler);

/* Called after the library has sent the provisioning menu's states */
static void settings_opened(const dashio_rx_msg_t *msg)
{
	ARG_UNUSED(msg);
	LOG_INF("Settings opened");
	dashio_send_debug_log(DASHIO_COLOR_SKY_BLUE, "Settings opened");
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_PROVISIONING, "PROV", settings_opened);

int main(void)
{
	char state[64];

	if (!dashio_init("Lamp", "Menu Lamp")) {
		LOG_WRN("Not everything started: see the log");
	}

	/* Every control's state, including those in Menus, the ButtonGroup and the settings */
	format_state(state, sizeof(state));
	dashio_init_text_box("STATE", state, DASHIO_COLOR_WHITE);
	dashio_init_slider("LEVEL", level);
	dashio_init_selector("COLOUR", colour, colours, ARRAY_SIZE(colours));
	for (size_t i = 0; i < ARRAY_SIZE(modes); i++) {
		dashio_init_button(modes[i], i == mode ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
	}
	dashio_init_text_box("ROOM", room, DASHIO_COLOR_WHITE);
	dashio_init_slider("MAXLVL", max_level);

	return 0;
}
