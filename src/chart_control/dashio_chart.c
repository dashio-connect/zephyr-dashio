/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Chart controls (CONFIG_DASHIO_CHART): lines of values kept in the application's
 * dashio_chart_control_t, and sent a line per message
 * (\t<id>\tCHRT\t<chart>\t<line>\t<name>\t<type>\t<colour>\t<axis>\t<values>...).
 */

#include <stdio.h>
#include <string.h>
#include <zephyr/logging/log.h>

#include <dashio.h>
#include <dashio_internals.h>

LOG_MODULE_REGISTER(dashio_chart, CONFIG_DASHIO_LOG_LEVEL);

/* Every chart, for STATUS replies (dashio_tx_msg_manager.c) */
dashio_chart_registry_t dashio_charts;

void dashio_chart_init(dashio_chart_control_t *chart, const char *control_id)
{
	chart->line_count = 0;
	(void)dashio_control_id_valid(control_id); /* Logs one too long to send */
	sanitize_string(chart->control_id, control_id, sizeof(chart->control_id));

	if (dashio_charts.count < CONFIG_DASHIO_CHART_COUNT) {
		dashio_charts.charts[dashio_charts.count++] = chart;
	} else {
		LOG_ERR("No room for chart %s: CONFIG_DASHIO_CHART_COUNT", chart->control_id);
	}
}

int dashio_chart_add_line(dashio_chart_control_t *chart, const char *line_id, const char *name,
			  dashio_chart_line_type_t line_type, dashio_color_t color, char axis_side)
{
	if (chart == NULL || (axis_side != 'L' && axis_side != 'R')) {
		return -EINVAL;
	}
	if (chart->line_count >= CONFIG_DASHIO_MAX_NUMBER_CHART_LINES) {
		return -ENOMEM;
	}

	dashio_chart_line_t *line = &chart->lines[chart->line_count++];

	sanitize_string(line->line_id, line_id, sizeof(line->line_id));
	sanitize_string(line->name, name, DASHIO_CHART_MAX_LINE_NAME_LEN);
	line->line_type = line_type;
	line->color = color;
	line->axis_side = axis_side;
	line->data_count = 0;
	return 0;
}

static dashio_chart_line_t *find_line(dashio_chart_control_t *chart, const char *line_id)
{
	if (chart == NULL || line_id == NULL) {
		return NULL;
	}
	for (uint8_t i = 0; i < chart->line_count; i++) {
		if (strcmp(chart->lines[i].line_id, line_id) == 0) {
			return &chart->lines[i];
		}
	}
	return NULL;
}

int dashio_chart_add_data(dashio_chart_control_t *chart, const char *line_id, const float *data,
			  uint16_t count)
{
	dashio_chart_line_t *line = find_line(chart, line_id);

	if (line == NULL || data == NULL || count == 0) {
		return -EINVAL;
	}

	uint16_t space = CONFIG_DASHIO_MAX_NUMBER_CHART_DATA_POINTS - line->data_count;

	if (space == 0) {
		return -ENOMEM;
	}
	count = MIN(count, space);
	memcpy(&line->data[line->data_count], data, count * sizeof(float));
	line->data_count += count;
	return count;
}

int dashio_chart_clear_line_data(dashio_chart_control_t *chart, const char *line_id)
{
	dashio_chart_line_t *line = find_line(chart, line_id);

	if (line == NULL) {
		return -EINVAL;
	}
	line->data_count = 0;
	return 0;
}

static const char *line_type_str(dashio_chart_line_type_t line_type)
{
	static const char *const names[] = {"DEL", "LINE", "BAR", "SEGBAR", "PEAKBAR"};

	BUILD_ASSERT(ARRAY_SIZE(names) == DASHIO_CHART_LINE_TYPE_PEAKBAR + 1);

	/* Unsigned: the enum is unsigned with -fshort-enums (NCS), so ">= 0" warns */
	return ((size_t)line_type < ARRAY_SIZE(names)) ? names[line_type] : "LINE";
}

int make_chart_send_line_msg(dashio_chart_control_t *chart, int line_indx, char *buffer,
			     size_t buffer_size)
{
	if (chart == NULL || buffer == NULL || buffer_size == 0 || line_indx < 0 ||
	    line_indx >= chart->line_count) {
		return -EINVAL;
	}

	const dashio_chart_line_t *line = &chart->lines[line_indx];
	int written = snprintf(buffer, buffer_size, "\t%s\tCHRT\t%s\t%s\t%s\t%s\t%s\t%c",
			       dashio_device.device_id, chart->control_id, line->line_id,
			       line->name, line_type_str(line->line_type),
			       dashio_color_to_str(line->color), line->axis_side);

	for (uint16_t j = 0; j < line->data_count && written < (int)buffer_size; j++) {
		char value[16];

		format_float(value, sizeof(value), line->data[j]);
		written += snprintf(buffer + written, buffer_size - written, "\t%s", value);
	}
	if (written < (int)buffer_size) {
		written += snprintf(buffer + written, buffer_size - written, "\n");
	}
	return (written < (int)buffer_size) ? written : -ENOMEM;
}
