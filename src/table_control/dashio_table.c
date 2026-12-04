/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Table controls (CONFIG_DASHIO_TABLE): rows of cells kept in the application's
 * dashio_table_control_t, and sent a row per message (\t<id>\tTBL\t<table>\t<row>\t<cells>...).
 */

#include <stdio.h>
#include <string.h>
#include <zephyr/logging/log.h>

#include <dashio.h>
#include <dashio_internals.h>

LOG_MODULE_REGISTER(dashio_table, CONFIG_DASHIO_LOG_LEVEL);

/* Every table, for STATUS replies (dashio_tx_msg_manager.c) */
dashio_table_registry_t dashio_tables;

void dashio_table_init(dashio_table_control_t *table, const char *control_id,
		       uint8_t number_data_columns)
{
	if (number_data_columns > CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS) {
		LOG_ERR("Table %s: %u columns, room for %d", control_id, number_data_columns,
			CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS);
		number_data_columns = CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS;
	}
	table->row_count = 0;
	table->number_data_columns = number_data_columns;
	(void)dashio_control_id_valid(control_id); /* Logs one too long to send */
	sanitize_string(table->control_id, control_id, sizeof(table->control_id));

	if (dashio_tables.count < CONFIG_DASHIO_TABLE_COUNT) {
		dashio_tables.tables[dashio_tables.count++] = table;
	} else {
		LOG_ERR("No room for table %s: CONFIG_DASHIO_TABLE_COUNT", table->control_id);
	}
}

int dashio_table_add_row(dashio_table_control_t *table, const char *label, const char *units)
{
	if (table == NULL || table->row_count >= CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS) {
		return -EINVAL;
	}

	dashio_table_row_t *row = &table->rows[table->row_count];

	sanitize_string(row->label, label, sizeof(row->label));
	sanitize_string(row->units, units, sizeof(row->units));
	return table->row_count++;
}

/* Set a cell's text. A row past the last is added, without a label. */
static int set_cell(dashio_table_control_t *table, uint8_t row_indx, uint8_t column_index,
		    const char *text)
{
	if (table == NULL || text == NULL || row_indx >= CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS ||
	    column_index >= table->number_data_columns) {
		return -EINVAL;
	}
	sanitize_string(table->rows[row_indx].row_data[column_index].str_data, text,
			DASHIO_TABLE_MAX_ITEM_LEN);
	table->row_count = MAX(table->row_count, row_indx + 1);
	return 0;
}

int dashio_table_add_data(dashio_table_control_t *table, uint8_t row_indx, uint8_t column_index,
			  const char *data)
{
	return set_cell(table, row_indx, column_index, data);
}

int dashio_table_add_data_int(dashio_table_control_t *table, uint8_t row_indx, uint8_t column_index,
			      int data)
{
	char text[DASHIO_TABLE_MAX_ITEM_LEN];

	snprintf(text, sizeof(text), "%d", data);
	return set_cell(table, row_indx, column_index, text);
}

int dashio_table_add_data_float(dashio_table_control_t *table, uint8_t row_indx,
				uint8_t column_index, float data)
{
	char text[DASHIO_TABLE_MAX_ITEM_LEN];

	format_float_digits(text, sizeof(text), data, DASHIO_TABLE_FLOAT_DIGITS);
	return set_cell(table, row_indx, column_index, text);
}

int dashio_table_clear_row_data(dashio_table_control_t *table, uint8_t row_indx)
{
	if (table == NULL || row_indx >= CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS) {
		return -EINVAL;
	}
	for (int i = 0; i < table->number_data_columns; i++) {
		table->rows[row_indx].row_data[i].str_data[0] = '\0';
	}
	return 0;
}

int dashio_table_clear_all_data(dashio_table_control_t *table, uint8_t row_indx)
{
	ARG_UNUSED(row_indx);
	for (int i = 0; i < CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS; i++) {
		int err = dashio_table_clear_row_data(table, i);

		if (err) {
			return err;
		}
	}
	return 0;
}

/* \t<device>\tTBL\t<table>\t<row>\t<cell>...[\t<label>[\t<units>]]\n: the label is sent when there
 * are units, even empty, so they stay in their column */
int make_table_send_row_msg(dashio_table_control_t *table, uint8_t row_indx, char *buffer,
			    size_t buffer_size)
{
	if (table == NULL || buffer == NULL || buffer_size == 0 || row_indx >= table->row_count) {
		return -EINVAL;
	}

	const dashio_table_row_t *row = &table->rows[row_indx];
	int written = snprintf(buffer, buffer_size, "\t%s\tTBL\t%s\t%d", dashio_device.device_id,
			       table->control_id, row_indx);

	for (uint8_t j = 0; j < table->number_data_columns && written < (int)buffer_size; j++) {
		written += snprintf(buffer + written, buffer_size - written, "\t%s",
				    row->row_data[j].str_data);
	}
	if (written < (int)buffer_size) {
		if (row->units[0] != '\0') {
			written += snprintf(buffer + written, buffer_size - written, "\t%s\t%s\n",
					    row->label, row->units);
		} else if (row->label[0] != '\0') {
			written += snprintf(buffer + written, buffer_size - written, "\t%s\n",
					    row->label);
		} else {
			written += snprintf(buffer + written, buffer_size - written, "\n");
		}
	}
	return (written < (int)buffer_size) ? written : -ENOMEM;
}
