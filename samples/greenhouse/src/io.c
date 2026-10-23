/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The greenhouse's sensor and outputs, from the board's devicetree:
 * - ambient-temp0: a temperature and humidity sensor (e.g. a BME280, SHT3x or DHT22). Without
 *   one, the greenhouse is simulated.
 * - heater, fan and grow-light: GPIOs that switch their relays. Any that are missing are only
 *   logged.
 */

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/logging/log.h>
#include "greenhouse.h"

LOG_MODULE_REGISTER(io, LOG_LEVEL_INF);

#define SENSOR_NODE DT_ALIAS(ambient_temp0)
#define HAS_SENSOR  DT_NODE_HAS_STATUS_OKAY(SENSOR_NODE)

#if HAS_SENSOR
static const struct device *const sensor = DEVICE_DT_GET(SENSOR_NODE);
#endif

enum {
	OUTPUT_HEATER,
	OUTPUT_FAN,
	OUTPUT_LIGHTS,
};

static const struct gpio_dt_spec outputs[] = {
	[OUTPUT_HEATER] = GPIO_DT_SPEC_GET_OR(DT_ALIAS(heater), gpios, {0}),
	[OUTPUT_FAN] = GPIO_DT_SPEC_GET_OR(DT_ALIAS(fan), gpios, {0}),
	[OUTPUT_LIGHTS] = GPIO_DT_SPEC_GET_OR(DT_ALIAS(grow_light), gpios, {0}),
};

void io_init(void)
{
#if HAS_SENSOR
	if (!device_is_ready(sensor)) {
		LOG_ERR("Sensor %s isn't ready", sensor->name);
	}
#else
	LOG_INF("No ambient-temp0 sensor: the greenhouse is simulated");
#endif
	for (size_t i = 0; i < ARRAY_SIZE(outputs); i++) {
		if (outputs[i].port == NULL) {
			continue;
		}
		if (!gpio_is_ready_dt(&outputs[i]) ||
		    gpio_pin_configure_dt(&outputs[i], GPIO_OUTPUT_INACTIVE) != 0) {
			LOG_ERR("Output %zu can't be used", i);
		}
	}
}

const char *io_sensor_name(void)
{
#if HAS_SENSOR
	return sensor->name;
#else
	return "Simulated";
#endif
}

int io_read(float *temperature, float *humidity)
{
#if HAS_SENSOR
	struct sensor_value value;
	int rc = sensor_sample_fetch(sensor);

	if (rc == 0) {
		rc = sensor_channel_get(sensor, SENSOR_CHAN_AMBIENT_TEMP, &value);
		*temperature = sensor_value_to_float(&value);
	}
	if (rc == 0) {
		rc = sensor_channel_get(sensor, SENSOR_CHAN_HUMIDITY, &value);
		*humidity = sensor_value_to_float(&value);
	}
	return rc;
#else
	simulator_read(temperature, humidity);
	return 0;
#endif
}

void io_set_outputs(bool heater, bool fan, bool lights)
{
	const bool on[] = {[OUTPUT_HEATER] = heater, [OUTPUT_FAN] = fan, [OUTPUT_LIGHTS] = lights};

	for (size_t i = 0; i < ARRAY_SIZE(outputs); i++) {
		if (outputs[i].port != NULL) {
			gpio_pin_set_dt(&outputs[i], on[i]);
		}
	}
	if (!HAS_SENSOR) {
		simulator_set_outputs(heater, fan, lights);
	}
}
