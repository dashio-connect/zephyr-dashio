/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef GREENHOUSE_H_
#define GREENHOUSE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The sensor and outputs (io.c): from the devicetree, or the simulator */
void io_init(void);
int io_read(float *temperature, float *humidity);
void io_set_outputs(bool heater, bool fan, bool lights);
const char *io_sensor_name(void);

/* A greenhouse that responds to its outputs (simulator.c), for boards without a sensor */
void simulator_read(float *temperature, float *humidity);
void simulator_set_outputs(bool heater, bool fan, bool lights);

/* The settings the Dash app changes, kept in flash (settings.c) */
enum mode {
	MODE_AUTO,
	MODE_MANUAL,
};

struct greenhouse_settings {
	uint8_t mode;       /* enum mode */
	float target;       /* °C */
	float max_humidity; /* % */
	int16_t lights_on;  /* Minutes past midnight, local time */
	int16_t lights_off;
	int16_t utc_offset; /* Local time's offset from UTC in minutes, from the app's times */
};

/* Loaded by dashio_init(), with the library's settings */
extern struct greenhouse_settings settings;

int settings_save_greenhouse(void);
int time_parse(const char *text, int16_t *minutes, int16_t *utc_offset);
void time_format(char *buf, size_t size, int16_t minutes, int16_t utc_offset);

/* The Device view's table (system_table.c) */
void system_table_init(void);
void system_table_send(void);

#endif /* GREENHOUSE_H_ */
