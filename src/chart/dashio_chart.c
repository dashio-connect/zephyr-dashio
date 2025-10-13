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

extern dashio_device_t dashio_device;

void dashio_chart_init(dashio_chart_control_t *chart, const char *control_id)
{
    memset(chart, 0, sizeof(cdashio_hart_control_t));
    sanitize_string(chart->control_id, control_id, DASHIO_CONTROL_ID_LEN);
}

int dashio_chart_add_line(dashio_chart_control_t *chart,
                   const char *line_id,
                   const char *name,
                   chart_line_type_t line_type,
                   chart_color_t color,
                   bool right_axis)
{
    if (chart->line_count >= CONFIG_DASHIO_MAX_NUMBER_CHART_LINES) {
        return -1;
    }

    uint8_t idx = chart->line_count;

    sanitize_string(chart->line_ids[idx], line_id, DASHIO_MAX_LINE_ID_LEN);
    sanitize_string(chart->lines[idx].name, name, DASHIO_MAX_LINE_NAME_LEN);

    chart->lines[idx].line_type = line_type;
    chart->lines[idx].color = color;
    chart->lines[idx].right_axis = right_axis;
    chart->lines[idx].data_count = 0;

    chart->line_count++;

    return 0;
}

static int find_line_index(dashio_chart_control_t *chart, const char *line_id)
{
    for (uint8_t i = 0; i < chart->line_count; i++) {
        if (strcmp(chart->line_ids[i], line_id) == 0) {
            return i;
        }
    }
    return -1;
}

int dashio_chart_add_data(dashio_chart_control_t *chart,
                   const char *line_id,
                   const float *data,
                   uint16_t count)
{
    int idx = find_line_index(chart, line_id);
    if (idx < 0) {
        return -1;
    }

    chart_line_t *line = &chart->lines[idx];

    uint16_t space_available = CONFIG_DASHIO_MAX_NUMBER_CHART_DATA_POINTS - line->data_count;
    uint16_t points_to_add = (count < space_available) ? count : space_available;

    memcpy(&line->data[line->data_count], data, points_to_add * sizeof(float));
    line->data_count += points_to_add;

    return 0;
}

int dashio_chart_clear_line_data(dashio_chart_control_t *chart, const char *line_id)
{
    int idx = find_line_index(chart, line_id);
    if (idx < 0) {
        return -1;
    }

    chart->lines[idx].data_count = 0;
    return 0;
}

int send_chart_data(chart_control_t *chart, char *buffer, size_t buffer_size, uint8_t pool_index) {
    size_t offset = 0;
    int written;
    int total_sent = 0;
    // Reserve some space for safety margin before buffer overflow
    const size_t safety_margin = 64;
    const size_t max_fill = buffer_size - safety_margin;

    for (uint8_t i = 0; i < chart->line_count; i++) {
        chart_line_t *line = &chart->lines[i];
        const char *axis_side = line->right_axis ? "right" : "left";

        // Check if we need to send before writing header
        // Estimate: header is typically < 100 bytes
        if (offset > max_fill - 100) {
            buffer[offset] = '\0';
            if (send_pool_message(pool_index) != 0) {
                return -1;
            }
            total_sent += offset;
            offset = 0;
        }

        // Write control header + line ID + line info
        written = snprintf(buffer + offset, buffer_size - offset,
                          "\tCHRT\t%s\t%s\t%s\t%d\t%s\t%s\t",
                          chart->control_id,
                          chart->line_ids[i],
                          line->name,
                          line->line_type,
                          dashio_color_to_str(line->color),
                          axis_side);

        if (written < 0 || (size_t)written >= buffer_size - offset) {
            return -1;
        }
        offset += written;

        // Write data points
        for (uint16_t j = 0; j < line->data_count; j++) {
            // Check if we're approaching buffer limit
            // Estimate: each float is ~12 bytes max ("xxx.xxx\t" or "xxx.xxx")
            if (offset > max_fill - 15) {
                buffer[offset] = '\0';
                if (send_pool_message(pool_index) != 0) {
                    return -1;
                }
                total_sent += offset;
                offset = 0;
            }

            written = snprintf(buffer + offset, buffer_size - offset,
                             "%.3f%s",
                             line->data[j],
                             (j < line->data_count - 1) ? "\t" : "");

            if (written < 0 || (size_t)written >= buffer_size - offset) {
                return -1;
            }
            offset += written;
        }

        // Check if we can fit the newline
        if (offset > max_fill - 2) {
            buffer[offset] = '\0';
            if (send_pool_message(pool_index) != 0) {
                return -1;
            }
            total_sent += offset;
            offset = 0;
        }

        // Add newline
        if (offset + 1 >= buffer_size) {
            return -1;
        }
        buffer[offset++] = '\n';
    }

    // Send any remaining data
    if (offset > 0) {
        buffer[offset] = '\0';
        if (send_pool_message(pool_index) != 0) {
            return -1;
        }
        total_sent += offset;
    }

    return total_sent;
}

#endif // CHART_CONTROL_H