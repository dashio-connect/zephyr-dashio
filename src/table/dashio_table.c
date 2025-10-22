/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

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

dashio_table_registry_t dashio_tables = {0};

extern dashio_device_t dashio_device;

void dashio_register_table(dashio_table_control_t *table)
{
	if (dashio_tables.count >= CONFIG_DASHIO_TABLE_COUNT) {
		return -ENOMEM;
	}
	dashio_tables.tables[dashio_tables.count++] = table;
	return 0;
}

void dashio_table_init(dashio_table_control_t *table, const char *control_id)
{
	table->row_count = 0;
	sanitize_string(table->control_id, control_id, DASHIO_CONTROL_ID_LEN);
	dashio_register_table(table);
}

// label and units can be null
int dashio_table_add_row(dashio_table_control_t *table, const char *label, const char *units)
{
	if (table == NULL) {
		return -EINVAL;
	}

	if (table->row_count >= CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS) {
		return -EINVAL;
	}

	uint8_t idx = table->row_count;

	sanitize_string(table->rows[idx].label, label, DASHIO_TABLE_MAX_RAW_NAME_LEN);
	sanitize_string(table->rows[idx].units, units, DASHIO_TABLE_MAX_RAW_NAME_LEN);

	table->row_count++;
	return 0;
}

static int find_row_index(dashio_table_control_t *table, const char *label)
{
	for (uint8_t i = 0; i < table->row_count; i++) {
		if (strcmp(table->rows[i].label, label) == 0) {
			return i;
		}
	}
	return -ENODATA;
}

int dashio_table_add_data(dashio_table_control_t *table, uint8_t row_indx, uint8_t column_index,
			  const char *data, size_t data_len)
{
	if (table == NULL || data == NULL) {
		return -1;
	}

	if ((column_index >= CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS) ||
	    (row_indx >= CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS)) {
		return -EINVAL;
	}

	sanitize_string(table->rows[row_indx].row_data[column_index].str_data, data,
			DASHIO_TABLE_MAX_ITEM_LEN);

	if (table->row_count <= row_indx) {
		table->row_count = row_indx + 1;
	}
	if (table->rows[row_indx].column_data_count <= column_index) {
		table->rows[row_indx].column_data_count = column_index + 1;
	}
	return 0;
}

int dashio_table_add_data_int(dashio_table_control_t *table, uint8_t row_indx, uint8_t column_index,
			      int data)
{
	if ((column_index > table->row_count) || (row_indx > CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS)) {
		return -1;
	}

	int len = snprintf(&table->rows[row_indx].row_data[column_index].str_data,
			   DASHIO_TABLE_MAX_ITEM_LEN, "%d", data);
	if (table->row_count <= row_indx) {
		table->row_count = row_indx + 1;
	}
	if (table->rows[row_indx].column_data_count <= column_index) {
		table->rows[row_indx].column_data_count = column_index + 1;
	}
	return 0;
}

int dashio_table_add_data_float(dashio_table_control_t *table, uint8_t row_indx,
				uint8_t column_index, float data)
{
	if ((column_index > table->row_count) || (row_indx > CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS)) {
		return -1;
	}
	char value_str[16];
	format_float(&table->rows[row_indx].row_data[column_index].str_data,
		     DASHIO_TABLE_MAX_ITEM_LEN, value);
	if (table->row_count <= row_indx) {
		table->row_count = row_indx + 1;
	}
	if (table->rows[row_indx].column_data_count <= column_index) {
		table->rows[row_indx].column_data_count = column_index + 1;
	}
	return 0;
}

int dashio_table_clear_row_data(dashio_table_control_t *table, uint8_t row_indx)
{
	table->rows[row_indx].column_data_count = 0;
	return 0;
}

int dashio_table_clear_all_data(dashio_table_control_t *table, uint8_t row_indx)
{
	for (int i = 0; i < CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS; i++) {
		table->rows[i].column_data_count = 0;
	}
	table->row_count = 0;
	return 0;
}

int make_table_clear_msg(dashio_table_control_t *table, char *buffer, size_t buffer_size,
			 uint8_t pool_index)
{
	return snprintf(buffer, buffer_size, "\t%s\tTBL\t%s\n", dashio_device.device_id,
			table->control_id);
}

int make_table_clear_row_msg(dashio_table_control_t *table, uint8_t row_indx, char *buffer,
			     size_t buffer_size)
{
	return snprintf(buffer, buffer_size, "\t%s\tTBL\t%s\t%d\n", dashio_device.device_id,
			table->control_id, row_indx);
}

int make_table_send_row_msg(dashio_table_control_t *table, uint8_t row_indx, char *buffer,
			    size_t buffer_size)
{
	if (table == NULL || buffer == NULL || buffer_size == 0) {
		return -EINVAL;
	}

	if (row_indx >= table->row_count) {
		return -EINVAL;
	}

	int written = snprintf(buffer, buffer_size, "\t%s\tTBL\t%s\t%d", dashio_device.device_id,
			       table->control_id, row_indx);

	if (written < 0 || written >= buffer_size) {
		return -ENOMEM; // Buffer too small or encoding error
	}

	// Add column data
	for (uint16_t j = 0; j < table->rows[row_indx].column_data_count; j++) {
		int n = snprintf(buffer + written, buffer_size - written, "\t%s",
				 table->rows[row_indx].row_data[j].str_data);
		if (n < 0 || written + n >= buffer_size) {
			return -ENOMEM; // Buffer overflow
		}
		written += n;
	}

	// Add label and units
	bool has_label = table->rows[row_indx].label[0] != '\0';
	bool has_units = table->rows[row_indx].units[0] != '\0';

	int n;
	if (has_units) {
		if (has_label) {
			n = snprintf(buffer + written, buffer_size - written, "\t%s\t%s\n",
				     table->rows[row_indx].label, table->rows[row_indx].units);
		} else {
			n = snprintf(buffer + written, buffer_size - written, "\t\t%s\n",
				     table->rows[row_indx].units);
		}
	} else {
		if (has_label) {
			n = snprintf(buffer + written, buffer_size - written, "\t%s\n",
				     table->rows[row_indx].label);
		} else {
			n = snprintf(buffer + written, buffer_size - written, "\n");
		}
	}

	if (n < 0 || written + n >= buffer_size) {
		return -ENOMEM;
	}
	written += n;

	return written;
}

#endif // CHART_CONTROL_H
