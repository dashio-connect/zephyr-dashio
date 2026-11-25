/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef CHART_CONTROL_H
#define CHART_CONTROL_H

#include <dashio.h>
#include <dashio_internals.h>
#include <stdint.h>
#include <stdbool.h>

/* Implementation */

#include <string.h>
#include <stdio.h>
#include <ctype.h>

dashio_chart_registry_t dashio_charts = {0};

extern dashio_device_t dashio_device;

int dashio_register_chart(dashio_chart_control_t *chart)
{
	if (dashio_charts.count >= CONFIG_DASHIO_CHART_COUNT) {
		return -ENOMEM;
	}
	dashio_charts.charts[dashio_charts.count++] = chart;
	return 0;
}

void dashio_chart_init(dashio_chart_control_t *chart, const char *control_id)
{
	chart->line_count = 0;
	(void)dashio_control_id_valid(control_id); /* Logs one too long to send */
	sanitize_string(chart->control_id, control_id, sizeof(chart->control_id));
	dashio_register_chart(chart);
}

int dashio_chart_add_line(dashio_chart_control_t *chart, const char *line_id, const char *name,
			  dashio_chart_line_type_t line_type, dashio_color_t color, char axis_side)
{
	if (chart == NULL) {
		return -EINVAL;
	}
	if (chart->line_count >= CONFIG_DASHIO_MAX_NUMBER_CHART_LINES) {
		return -ENOMEM;
	}
	if (axis_side != 'L' && axis_side != 'R') {
		return -EINVAL;
	}
	uint8_t idx = chart->line_count;

	sanitize_string(chart->lines[idx].line_id, line_id, sizeof(chart->lines[idx].line_id));
	sanitize_string(chart->lines[idx].name, name, DASHIO_CHART_MAX_LINE_NAME_LEN);

	chart->lines[idx].line_type = line_type;
	chart->lines[idx].color = color;
	chart->lines[idx].axis_side = axis_side;
	chart->lines[idx].data_count = 0;

	chart->line_count++;

	return 0;
}

static int find_line_index(dashio_chart_control_t *chart, const char *line_id)
{
	for (uint8_t i = 0; i < chart->line_count; i++) {
		if (strcmp(chart->lines[i].line_id, line_id) == 0) {
			return i;
		}
	}
	return -ENODATA;
}

int dashio_chart_add_data(dashio_chart_control_t *chart, const char *line_id, const float *data,
			  uint16_t count)
{
	if (!chart || !line_id || !data || count == 0) {
		return -EINVAL;
	}

	int idx = find_line_index(chart, line_id);
	if (idx < 0) {
		return -EINVAL;
	}

	dashio_chart_line_t *line = &chart->lines[idx];
	uint16_t space_available = CONFIG_DASHIO_MAX_NUMBER_CHART_DATA_POINTS - line->data_count;

	if (space_available == 0) {
		return -ENOMEM; // Buffer full, no points added
	}

	uint16_t points_to_add = (count < space_available) ? count : space_available;
	memcpy(&line->data[line->data_count], data, points_to_add * sizeof(float));
	line->data_count += points_to_add;

	return points_to_add; // Positive: number of points added
}

int dashio_chart_clear_line_data(dashio_chart_control_t *chart, const char *line_id)
{
	int idx = find_line_index(chart, line_id);
	if (idx < 0) {
		return -idx;
	}

	chart->lines[idx].data_count = 0;
	return 0;
}

const char *dashio_line_type_to_str(dashio_chart_line_type_t line_type)
{
	static const char *line_type_strings[] = {"DEL", "LINE", "BAR", "SEGBAR", "PEAKBAR"};

	BUILD_ASSERT(ARRAY_SIZE(line_type_strings) == DASHIO_CHART_LINE_TYPE_PEAKBAR + 1);

	/* Unsigned: the enum is unsigned with -fshort-enums (NCS), so ">= 0" warns */
	if ((size_t)line_type < ARRAY_SIZE(line_type_strings)) {
		return line_type_strings[line_type];
	}
	return "LINE"; // Default to LINE for invalid values
}

int make_chart_send_line_msg(dashio_chart_control_t *chart, int line_indx, char *buffer,
			     size_t buffer_size)
{
	if (chart == NULL || buffer == NULL || buffer_size == 0) {
		return -EINVAL;
	}

	if (line_indx >= chart->line_count) {
		return -EINVAL;
	}
	int written = snprintf(buffer, buffer_size, "\t%s\tCHRT\t%s\t%s\t%s\t%s\t%s\t%c",
			       dashio_device.device_id, chart->control_id,
			       chart->lines[line_indx].line_id, chart->lines[line_indx].name,
			       dashio_line_type_to_str(chart->lines[line_indx].line_type),
			       dashio_color_to_str(chart->lines[line_indx].color),
			       chart->lines[line_indx].axis_side);

	if (written < 0 || written >= (int)buffer_size) {
		return -ENOMEM; // Buffer too small or encoding error
	}
	char float_str[16];
	int n;
	for (uint16_t j = 0; j < chart->lines[line_indx].data_count; j++) {
		format_float(float_str, 16, chart->lines[line_indx].data[j]);
		n = snprintf(buffer + written, buffer_size - written, "\t%s", float_str);
		if (n < 0 || written + n >= (int)buffer_size) {
			return -ENOMEM; // Buffer overflow
		}
		written += n;
	}
	n = snprintf(buffer + written, buffer_size - written, "\n");
	if (n < 0 || written + n >= (int)buffer_size) {
		return -ENOMEM;
	}
	written += n;
	return written;
}

#endif // CHART_CONTROL_H
