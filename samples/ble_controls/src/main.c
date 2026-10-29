/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A knob, a dial and a button over BLE. Turning the knob in the Dash app moves the dial; the
 * button sets both back to zero. The layout, config_1.c64, is made by layout.py.
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <dashio.h>

LOG_MODULE_REGISTER(ble_controls, LOG_LEVEL_INF);

static float value;

static void show(float new_value)
{
	value = new_value;
	dashio_send_knob("KNB", value); /* Echo it, so every connected app shows it */
	dashio_send_knob_dial("KNB", value);
	dashio_send_dial("DIAL", value);
}

static void knob_handler(const dashio_rx_msg_t *msg)
{
	show(msg->control_data.rx_float_value);
	dashio_send_debug_log(DASHIO_COLOR_WHITE, "Knob turned to %.1f", (double)value);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_KNOB, "KNB", knob_handler);

static void button_handler(const dashio_rx_msg_t *msg)
{
	ARG_UNUSED(msg);
	show(0.0f);
	dashio_send_debug_log(DASHIO_COLOR_YELLOW, "Zeroed");
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "RESET", button_handler);

int main(void)
{
	if (!dashio_init("BLECtrl", "BLE Controls")) {
		LOG_WRN("Not everything started: see the log");
	}

	dashio_init_knob("KNB", value);
	dashio_init_knob_dial("KNB", value);
	dashio_init_dial("DIAL", value);
	dashio_init_button("RESET", DASHIO_BUTTON_OFF);

	return 0;
}
