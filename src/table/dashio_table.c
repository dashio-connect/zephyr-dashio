#ifndef TABLE_CONTROL_H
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

void dashio_table_init(dashio_table_control_t *table, const char *control_id) {
    memset(table, 0, sizeof(dashio_table_control_t));
    sanitize_string(table->control_id, control_id, DASHIO_CONTROL_ID_LEN);
}

int dashio_table_add_row(dashio_table_control_t *table, const char *label, const char *units) {
    if (table->row_count >= CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS) {
        return -1;
    }

    uint8_t idx = table->line_count;

    sanitize_string(table->row_ids[idx].label, label, DASHIO_TABLE_MAX_RAW_NAME_LEN);
    sanitize_string(table->row_ids[idx].name, units, DASHIO_TABLE_MAX_RAW_NAME_LEN);

    table->row_count++;

    return 0;
}

static int find_row_index(dashio_table_control_t *table, const char *label)
{
    for (uint8_t i = 0; i < chart->line_count; i++) {
        if (strcmp(chart->line_ids[i], line_id) == 0) {
            return i;
        }
    }
    return -1;
}

int dashio_table_add_data(dashio_table_control_t *table, uint8_t row_indx, uint8_t column_index, const char *data, size_t data_len) {
    if ((column_index > table->CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS) ||
        (row_indx > CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS)) {
        return -1;
    }
    int copy_len = data_len;
    if (data_len > DASHIO_TABLE_MAX_ITEM_LEN){
        copy_len = DASHIO_TABLE_MAX_ITEM_LEN;
    }
    memcpy(&table->rows[row_indx], data, copy_len);
    if (table->row_count < row_indx){
        table->row_count = row_indx;
    }
    if (table->rows.column_data_count < column_index){
        table->rows.column_data_count = column_index;
    }
    return 0;
}

int dashio_table_clear_row_data(dashio_table_control_t *table, uint8_t row_indx) {
    table->rows[row_indx].column_data_count = 0;
    return 0;
}

int dashio_table_clear_all_data(dashio_table_control_t *table, uint8_t row_indx) {
    for(int i = 0; i < CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS; i++){
        table->rows.column_data_count = 0;
    }
    table->row_count=0;
    return 0;
}

int send_clear_table_row_(dashio_table_control_t *table, uint8_t row_inx, char *buffer, size_t buffer_size, uint8_t pool_index) {

}

int send_table_data(dashio_table_control_t *table, char *buffer, size_t buffer_size, uint8_t pool_index) {
    size_t offset = 0;
    int written;
    int total_sent = 0;
    // Reserve some space for safety margin before buffer overflow
    const size_t safety_margin = 64;
    const size_t max_fill = buffer_size - safety_margin;

    if (table->row_count == 0){
        //Empty table
        snprintk(buffer, buffer_size, "\t%s\tTBL\t%s\n", dashio_device->device_id, table->control_id);
        int err = send_pool_message(pool_index);
        if (err != 0) {
            return err;
        }
        return 1;
    }


    for (uint8_t i = 0; i < table->row_count; i++) {
        if (offset > max_fill - 100) {
            buffer[offset] = '\0';
            if (send_pool_message(pool_index) != 0) {
                return -1;
            }
            total_sent += offset;
            offset = 0;
        }

        if (table->rows[i].column_data_count == 0) {
            written = snprintf(buffer + offset, buffer_size - offset, "\t%s\tTBL\t%s\t%d\n" dashio_device->device_id, table->control_id, i)

            if (written < 0 || (size_t)written >= buffer_size - offset) {
                return -1;
            }
            offset += written;
            
        }

        // Check if we need to send before writing header
        // Estimate: header is typically < 100 bytes

        // Write control header + line ID + line info
        written = snprintf(buffer + offset, buffer_size - offset,
                          "\tCHRT\t%s\t%s\t%s\t%d\t%s\t%s\t",
                          chart->control_id,
                          chart->line_ids[i],
                          line->name,
                          line->line_type,
                          dashio_color_to_str(line->color),
                          axis_side);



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

#endif //CHART_CONTROL_H