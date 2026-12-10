/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The layout on the device's own screen (CONFIG_DASHIO_DISPLAY): the controls in config_1.c64,
 * drawn by the library, with values that change every second.
 */

#include <math.h>
#include <stdio.h>

#include <zephyr/kernel.h>
#include <dashio.h>

static const char *modes[] = {"Auto", "Manual", "Off"};
static char status[32] = "Starting";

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
	dashio_init_button("HEATER", DASHIO_BUTTON_ON);
	dashio_init_button("FAN", DASHIO_BUTTON_OFF);
	dashio_init_button("LIGHTS", DASHIO_BUTTON_OFF);
	dashio_init_slider("LEVEL", 40.0f);
	dashio_init_slider("FANSPD", 60.0f);

	for (int t = 1;; t++) {
		float temp = 24.0f + 8.0f * sinf(t / 5.0f);

		k_sleep(K_SECONDS(1));
		dashio_send_dial("TEMP", temp);
		dashio_send_dial("HUMID", 60.0f + 30.0f * cosf(t / 7.0f));
		dashio_send_knob_dial("TARGET", temp);
		dashio_send_button("FAN", (t % 2) ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
		dashio_send_selector("MODE", (t / 4) % ARRAY_SIZE(modes), modes, ARRAY_SIZE(modes));
		dashio_send_slider("LEVEL", (t * 7) % 100);
		snprintf(status, sizeof(status), "Running %d s", t);
		dashio_send_text_box("STATUS", status,
				     (temp > 30.0f) ? DASHIO_COLOR_RED : DASHIO_COLOR_WHITE);
	}
	return 0;
}
