/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The layout on the device's own screen (CONFIG_DASHIO_DISPLAY): the controls in config_1.c64,
 * drawn by the library. The climate's values change every second; the buttons, mode, level, target
 * and fan speed are the user's, from the screen or the Dash app: a handler takes each, and sends
 * back the new state, which every connection shows, the screen included.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <dashio.h>

static const char *modes[] = {"Auto", "Manual", "Off"};
static char status[32] = "Starting";
static bool heater = true;
static bool fan;
static bool lights;

/* The buttons toggle */
static void button_handler(const dashio_rx_msg_t *msg)
{
	bool *on = (strcmp(msg->control_id, "HEATER") == 0) ? &heater
		   : (strcmp(msg->control_id, "FAN") == 0)  ? &fan
							    : &lights;

	*on = !*on;
	dashio_send_button(msg->control_id, *on ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, NULL, button_handler);

static void mode_handler(const dashio_rx_msg_t *msg)
{
	int mode = msg->control_data.rx_int_value;

	if (mode >= 0 && mode < ARRAY_SIZE(modes)) {
		dashio_send_selector("MODE", mode, modes, ARRAY_SIZE(modes));
	}
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SELECTOR, "MODE", mode_handler);

/* The level and fan speed sliders, and the target knob: taken as they are */
static void slider_handler(const dashio_rx_msg_t *msg)
{
	dashio_send_slider(msg->control_id, msg->control_data.rx_float_value);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SLIDER, NULL, slider_handler);

static void knob_handler(const dashio_rx_msg_t *msg)
{
	dashio_send_knob(msg->control_id, msg->control_data.rx_float_value);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_KNOB, NULL, knob_handler);

int main(void)
{
	if (!dashio_init("Display", "Display demo")) {
		return 0;
	}
	dashio_init_dial("TEMP", 21.5f);
	dashio_init_dial("HUMID", 55.0f);
	dashio_init_knob("TARGET", 22.0f);
	dashio_init_knob_dial("TARGET", 22.0f);
	dashio_init_text_box("STATUS", status, DASHIO_COLOR_WHITE);
	dashio_init_selector("MODE", 0, modes, ARRAY_SIZE(modes));
	dashio_init_button("HEATER", heater ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
	dashio_init_button("FAN", fan ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
	dashio_init_button("LIGHTS", lights ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
	dashio_init_slider("LEVEL", 40.0f);
	dashio_init_slider("FANSPD", 60.0f);

	for (int t = 1;; t++) {
		float temp = 24.0f + 8.0f * sinf(t / 5.0f);

		k_sleep(K_SECONDS(1));
		dashio_send_dial("TEMP", temp);
		dashio_send_dial("HUMID", 60.0f + 30.0f * cosf(t / 7.0f));
		dashio_send_knob_dial("TARGET", temp);
		snprintf(status, sizeof(status), "Running %d s", t);
		dashio_send_text_box("STATUS", status,
				     (temp > 30.0f) ? DASHIO_COLOR_RED : DASHIO_COLOR_WHITE);
	}
	return 0;
}
