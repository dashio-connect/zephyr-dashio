/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Table: "\t<id>\tTBL\t<control>\t<row>\t<value>...\t<label>\t<units>\n" sets a row, numbered
 * from 0; "\t<id>\tTBL\t<control>\t<row>\n" clears it, and "\t<id>\tTBL\t<control>\n" clears them
 * all. Drawn as the app's TableDisplay: the column headings along the top, in the control colour,
 * then the rows under them, scrolled when there are more than fit. A row shows its label in the
 * label column (the layout's percent of the width, all of it with one column) and its values in
 * the columns after it, each column fontSize / 2 in from its sides. With more than two columns the
 * units follow the label in brackets; with two, the value. A number shows to the table's
 * precision, or as the app's Swift shows it with precision off ("12.0"). A row the device hasn't
 * sent, before the last one it has, is a gap half a row high.
 *
 * The rows are kept apart from the other controls' messages (dashio_display_table_store()), so
 * the table shows them all when its view comes round. The layout's row headings are its rows'
 * labels until the device sends the rows.
 */

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include <dashio.h>

#include "dashio_display_number.h"
#include "dashio_display_shared.h"

#define ROW_HEIGHT 1.2f // ROW_FONT_HEIGHT_RATIO: a row's height, of the font size
#define MAX_ROWS   MIN(DASHIO_DISPLAY_TABLE_ROWS, 40) // MAX_TABLE_ROWS
#define CELL_SIZE  DASHIO_DISPLAY_TABLE_ROW_TEXT

/* Keeping the rows */

/* A row number, digits only, as Swift's Int() reads it; -1 for none */
static int row_number(const char *field)
{
	char *end;
	unsigned long n;

	if (field[0] < '0' || field[0] > '9') {
		return -1;
	}
	errno = 0;
	n = strtoul(field, &end, 10);
	return (*end != '\0' || errno != 0 || n >= MAX_ROWS) ? -1 : (int)n;
}

void dashio_display_table_reset(const struct dashio_display_control *c)
{
	const struct dashio_display_table *t = &c->params.table;

	if (t->rows == NULL) {
		return;
	}
	memset(t->rows, 0, DASHIO_DISPLAY_TABLE_ROWS * sizeof(t->rows[0]));
	for (size_t r = 0; r < MIN(t->num_row_headings, DASHIO_DISPLAY_TABLE_ROWS); r++) {
		strncpy(t->rows[r].text, t->row_headings[r], sizeof(t->rows[r].text) - 1);
		t->rows[r].fields = t->columns;
	}
}

void dashio_display_table_store(const struct dashio_display_control *c,
				const struct dashio_display_msg *msg)
{
	struct dashio_display_table_row *rows = c->params.table.rows;
	struct dashio_display_table_row *row;
	size_t used = 0;
	int n;

	if (msg->type != DASHIO_CONTROL_TABLE || msg->num_fields < 1 || rows == NULL) {
		return;
	}
	if (msg->num_fields == 1) {
		dashio_display_table_reset(c);
		return;
	}
	n = row_number(msg->fields[1]);
	if (n < 0) {
		return;
	}
	row = &rows[n];
	row->fields = 0;
	row->text[0] = '\0';
	/* Its fields, the last holding any past the decoder's most, tabs and all */
	for (size_t f = 2; f < msg->num_fields; f++) {
		size_t room = sizeof(row->text) - used;
		const char *s = msg->fields[f];

		if (room > 1) {
			int written =
				snprintf(&row->text[used], room, "%s%s", (f > 2) ? "\t" : "", s);

			used = MIN(used + (size_t)written, sizeof(row->text) - 1);
		}
		row->fields++;
		for (; *s != '\0'; s++) {
			row->fields += (*s == '\t');
		}
	}
}

/* Drawing */

/* A row's field i (0 its first value), or "" */
static void row_field(const struct dashio_display_table_row *row, uint8_t i, char *buf, size_t size)
{
	const char *s = row->text;

	buf[0] = '\0';
	if (i >= row->fields) {
		return;
	}
	for (uint8_t f = 0; f < i && s != NULL; f++) {
		s = strchr(s, '\t');
		s = (s != NULL) ? s + 1 : NULL;
	}
	if (s != NULL) {
		snprintf(buf, size, "%.*s", (int)strcspn(s, "\t"), s);
	}
}

/* Text in area, cut short with "..." to fit, as a UILabel truncates its tail */
static void cell_draw(lv_layer_t *layer, const lv_area_t *area, const char *text,
		      const lv_font_t *font, lv_color_t color)
{
	char cut[CELL_SIZE + 4];
	int32_t w = lv_area_get_width(area);
	size_t len = strlen(text);

	if (w <= 0 || text[0] == '\0') {
		return;
	}
	if (dashio_draw_text_width(text, font) <= w) {
		dashio_draw_text(layer, area, text, font, color, LV_OPA_COVER, LV_TEXT_ALIGN_LEFT);
		return;
	}
	len = MIN(len, CELL_SIZE - 1);
	do {
		do { // Back a whole character, not into a UTF-8 one
			len--;
		} while (len > 0 && (text[len] & 0xC0) == 0x80);
		snprintf(cut, sizeof(cut), "%.*s...", (int)len, text);
	} while (len > 0 && dashio_draw_text_width(cut, font) > w);
	if (len > 0) {
		dashio_draw_text(layer, area, cut, font, color, LV_OPA_COVER, LV_TEXT_ALIGN_LEFT);
	}
}

/*
 * A value that's a number (spaces round it allowed) shown to the table's precision, or as Swift's
 * String(Double) with it off; anything else as it is
 */
static void number_format(char *value, size_t size, uint8_t precision)
{
	const char *s = value + strspn(value, " ");
	size_t len = strlen(s);
	char *end;
	double number;

	while (len > 0 && s[len - 1] == ' ') {
		len--;
	}
	if (len == 0) {
		return;
	}
	number = strtod(s, &end);
	if (end != s + len) {
		return;
	}
	if (precision > 0) {
		dashio_display_number(value, size, number, precision);
	} else {
		dashio_display_number_plain(value, size, number);
	}
}

/* The table's sizes, in pixels */
struct table_geom {
	int32_t row_h;     // A row's height, the heading's too
	int32_t pad;       // hSpace: a column's text in from its sides
	int32_t label_end; // The label column's right side
	float value_w;     // Each value column's width
	uint8_t columns;
};

static struct table_geom geom(const struct dashio_display_widget_ctx *ctx)
{
	const struct dashio_display_table *t = &ctx->control->params.table;
	struct table_geom g = {.columns = MAX(t->columns, 1)};
	float pcnt = (g.columns <= 1) ? 100.0f : (float)t->label_pcnt;

	g.row_h = (int32_t)lroundf((float)t->font_size * ROW_HEIGHT * ctx->pt);
	g.pad = (int32_t)lroundf((float)t->font_size / 2.0f * ctx->pt);
	g.label_end = (int32_t)lroundf((float)ctx->width * pcnt / 100.0f);
	g.value_w =
		(g.columns > 1) ? (float)(ctx->width - g.label_end) / (float)(g.columns - 1) : 0.0f;
	return g;
}

/* Column col's text area in the row at y: the label column's, else a value's */
static lv_area_t column_area(const struct table_geom *g, int32_t x0, int32_t y, int col,
			     bool label_row)
{
	int32_t start = (col == 0) ? 0 : g->label_end + (int32_t)lroundf((col - 1) * g->value_w);
	int32_t end = (col == 0) ? g->label_end
				 : g->label_end + (int32_t)lroundf(col * g->value_w) - g->pad;

	if (col == 0 && !label_row) {
		end -= g->pad; // A heading keeps clear of the next column; a row's label doesn't
	}
	return (lv_area_t){
		.x1 = x0 + start + g->pad, .x2 = x0 + end - 1, .y1 = y, .y2 = y + g->row_h - 1};
}

/* The rows' height: the last row sent and those above it, a gap half a row high */
static int32_t rows_height(const struct dashio_display_table *t, const struct table_geom *g)
{
	int32_t h = 0;
	int last = -1;

	for (int i = 0; i < MAX_ROWS; i++) {
		if (t->rows[i].fields > 0) {
			last = i;
		}
	}
	for (int i = 0; i <= last; i++) {
		h += (t->rows[i].fields > 0) ? g->row_h : g->row_h / 2;
	}
	return h;
}

/* The column headings along the top */
static void heading_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_table *t = &ctx->control->params.table;
	struct table_geom g = geom(ctx);
	const lv_font_t *font =
		dashio_display_font_size((int32_t)lroundf((float)t->font_size * ctx->pt));
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);
	for (int col = 0; col < MIN(g.columns, t->num_headings); col++) {
		lv_area_t at = column_area(&g, a.x1, a.y1, col, false);

		cell_draw(layer, &at, t->headings[col], font, ctx->color);
	}
}

/* The rows, in the scrolled content under the headings */
static void rows_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_table *t = &ctx->control->params.table;
	struct table_geom g = geom(ctx);
	float size = MIN((float)t->font_size * ctx->pt, max_font(ctx)); // GetFont(defaultHeight:)
	const lv_font_t *font = dashio_display_font_size((int32_t)lroundf(size));
	lv_layer_t *layer = lv_event_get_layer(e);
	char label[CELL_SIZE + 4];
	char units[CELL_SIZE];
	char value[CELL_SIZE + 4];
	lv_area_t a;
	int32_t y;
	int32_t h = rows_height(t, &g);

	lv_obj_get_coords(lv_event_get_target_obj(e), &a);
	y = a.y1;
	for (int i = 0; i < MAX_ROWS && y < a.y1 + h; i++) {
		const struct dashio_display_table_row *row = &t->rows[i];

		if (row->fields == 0) {
			y += g.row_h / 2;
			continue;
		}
		if (y + g.row_h > layer->_clip_area.y1 && y <= layer->_clip_area.y2) {
			/* Its label is the field after its values, its units the next */
			row_field(row, g.columns - 1, label, sizeof(label));
			row_field(row, g.columns, units, sizeof(units));
			if (g.columns > 2 && units[0] != '\0') {
				size_t len = strlen(label);

				snprintf(&label[len], sizeof(label) - len, " (%s)", units);
			}
			lv_area_t at = column_area(&g, a.x1, y, 0, true);

			cell_draw(layer, &at, label, font, ctx->color);
			for (int col = 1; col < g.columns; col++) {
				if (col - 1 >= row->fields) {
					break;
				}
				row_field(row, col - 1, value, sizeof(value));
				number_format(value, sizeof(value), t->precision);
				if (g.columns == 2 && units[0] != '\0') {
					size_t len = strlen(value);

					snprintf(&value[len], sizeof(value) - len, " %s", units);
				}
				at = column_area(&g, a.x1, y, col, true);
				cell_draw(layer, &at, value, font, ctx->color);
			}
		}
		y += g.row_h;
	}
}

static void table_create(const struct dashio_display_widget_ctx *ctx)
{
	const struct dashio_display_table *t = &ctx->control->params.table;
	struct table_geom g = geom(ctx);
	int32_t top = (t->num_headings > 0) ? g.row_h : 0;
	lv_obj_t *scroll = lv_obj_create(ctx->area);
	lv_obj_t *content;

	lv_obj_add_event_cb(ctx->area, heading_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);

	/* The rows scroll under the headings, as the app's UIScrollView does */
	lv_obj_remove_style_all(scroll);
	lv_obj_set_pos(scroll, 0, top);
	lv_obj_set_size(scroll, ctx->width, MAX(ctx->height - top, 0));
	lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
	lv_obj_set_scrollbar_mode(scroll, LV_SCROLLBAR_MODE_ACTIVE);
	lv_obj_set_style_width(scroll, dashio_display_px(ctx, 3.0f), LV_PART_SCROLLBAR);
	lv_obj_set_style_radius(scroll, dashio_display_px(ctx, 1.5f), LV_PART_SCROLLBAR);
	lv_obj_set_style_bg_color(scroll, dashio_display_contrast(ctx->fill), LV_PART_SCROLLBAR);
	lv_obj_set_style_bg_opa(scroll, LV_OPA_40, LV_PART_SCROLLBAR);

	content = lv_obj_create(scroll);
	lv_obj_remove_style_all(content);
	lv_obj_set_size(content, ctx->width, rows_height(t, &g));
	dashio_lv_set_clickable(content, false);
	lv_obj_add_event_cb(content, rows_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
}

static void table_update(const struct dashio_display_widget_ctx *ctx,
			 const struct dashio_display_msg *msg)
{
	lv_obj_t *scroll = lv_obj_get_child(ctx->area, 0);
	lv_obj_t *content = (scroll != NULL) ? lv_obj_get_child(scroll, 0) : NULL;
	struct table_geom g = geom(ctx);

	ARG_UNUSED(msg);
	if (content != NULL) { // Drawn from the kept rows
		lv_obj_set_height(content, rows_height(&ctx->control->params.table, &g));
		lv_obj_invalidate(content);
	}
}

DASHIO_DISPLAY_WIDGET_DEFINE(table, DASHIO_CONTROL_TABLE, table_create, table_update);
