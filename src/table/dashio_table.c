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

static int find_row_index(dashio_table_control_t *table, const char *label) {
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

int send_clear_table_msg(dashio_table_control_t *table, char *buffer, size_t buffer_size, uint8_t pool_index) {
    snprintk(buffer, buffer_size, "\t%s\tTBL\t%s\n", dashio_device->device_id, table->control_id);
    return send_pool_message(pool_index);
}

int send_clear_table_row(dashio_table_control_t *table, uint8_t row_inx, char *buffer, size_t buffer_size, uint8_t pool_index) {
    snprintk(buffer, buffer_size, "\t%s\tTBL\t%s\t%d\n", dashio_device->device_id, table->control_id, row_inx)
    return send_pool_message(pool_index);
}

int send_table_data(dashio_table_control_t *table, char *buffer, size_t buffer_size, uint8_t pool_index) {
    size_t offset = 0;
    int written;
    int total_sent = 0;
    int err = 0;
    // Reserve some space for safety margin before buffer overflow
    const size_t safety_margin = 64;
    const size_t max_fill = buffer_size - safety_margin;

    if (table->row_count == 0){
        //Empty table
        return send_clear_table_msg(table, buffer, buffer_size, pool_index);
    }

    for (uint8_t i = 0; i < table->row_count; i++) {
        if (table->rows[i].column_data_count == 0) {
            err = send_clear_table_row(table, i, buffer, buffer_size, pool_index)
            if (err != 0) {
                return err;
            }
            continue;
        }
        written = snprintf(buffer buffer_size, "\t%s\tTBL\t%s\t%d", dashio_device->device_id, table->control_id, i);
        dashio_table_row_t *table_row = &table->rows[i];
        // Write data points
        for (uint16_t j = 0; j < table_row->column_data_count; j++) {
            written = snprintf(buffer + offset, buffer_size - offset, "\t%s", table_row->row_data[j]);
            offset += written;
        }
        if (table_row->units) {
            if (table_row->label) {
                snprintf(buffer + offset, buffer_size - offset, "\t%s\t%s\n", table_row->label, table_row->units);
            } else {
                snprintf(buffer + offset, buffer_size - offset, "\t\t%s\n", table_row->units);
            }
        } else {
            if (table_row->label) {
                snprintf(buffer + offset, buffer_size - offset, "%s\n", table_row->label);
            } else {
                snprintf(buffer + offset, buffer_size - offset, "\n");
            }
        }
        err = send_pool_message(pool_index);
        if (err != 0) {
            return err;
        }
    }
    return 0;
}

#endif //CHART_CONTROL_H