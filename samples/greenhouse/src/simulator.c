/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A simulated greenhouse, so the sample runs on a board without a sensor or relays. Its
 * temperature and humidity respond to the weather outside and to the heater, fan and lights.
 */

#include <math.h>
#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include "greenhouse.h"

static float temperature = 16.0f;
static float humidity = 70.0f;
static bool heater_on, fan_on, lights_on;
static int64_t last_read;

#define TWO_PI 6.2831853f

/* A day between about 6°C and 20°C. The simulated day starts at 9am when the board starts */
static float outside_temperature(void)
{
	float hours_since_9am = (float)(k_uptime_get() % (24 * 3600 * 1000LL)) / 3600000.0f;

	return 13.0f + 7.0f * sinf(hours_since_9am / 24.0f * TWO_PI);
}

/* -1 to 1 */
static float noise(void)
{
	return (float)(sys_rand32_get() % 2001) / 1000.0f - 1.0f;
}

void simulator_set_outputs(bool heater, bool fan, bool lights)
{
	heater_on = heater;
	fan_on = fan;
	lights_on = lights;
}

void simulator_read(float *temperature_out, float *humidity_out)
{
	int64_t now = k_uptime_get();
	float seconds = MIN((float)(now - last_read) / 1000.0f, 60.0f);
	float leak = 0.0015f + (fan_on ? 0.004f : 0.0f);

	last_read = now;

	/* The greenhouse drifts towards the outside temperature, faster with the fan on */
	temperature += (outside_temperature() - temperature) * leak * seconds;
	if (heater_on) {
		temperature += 0.012f * seconds;
	}
	if (lights_on) {
		temperature += 0.002f * seconds;
	}

	/* Plants keep the air humid. Heating and venting dry it */
	humidity += (80.0f - humidity) * 0.002f * seconds;
	if (heater_on) {
		humidity -= 0.02f * seconds;
	}
	if (fan_on) {
		humidity -= 0.05f * seconds;
	}
	humidity = CLAMP(humidity, 20.0f, 100.0f);

	*temperature_out = roundf((temperature + 0.1f * noise()) * 10.0f) / 10.0f;
	*humidity_out = roundf((humidity + 0.5f * noise()) * 10.0f) / 10.0f;
}
