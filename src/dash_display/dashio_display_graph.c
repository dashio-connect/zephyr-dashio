/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* A graph's frame: KBGraphs' GraphFrame, for the Chart and the Time Graph (dashio_display_graph.h)
 */

#include <math.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_graph.h"
#include "dashio_display_number.h"

/* GraphFrame's sizes, in points */
#define FRAME_SPACE  5.0f // FRAME_OUTSIDE_SPACE
#define GRID_WIDTH   1.5f // GRID_LINE_WIDTH
#define TICK_LENGTH  3.0f
#define LABEL_FONT   10.0f // smallFontSize
#define X_FONT_SPACE 1.2f  // Of the font: the x numbers' and title's rows
#define Y_FONT_SPACE 2.1f  // ...and the y title's column
#define MIN_FRAME    10.0f
#define GRID_OPA     77 // FRAME_ALPHA 0.3
#define Y_PRECISION  3
#define X_PRECISION  5
#define X_SCI_DIGITS 5
#define HALF_SPACE   4.0f
#define STD_SPACE    8.0f
#define CROWDED      0.85f // The start time and title together past this much of the width

static float pts(const struct dashio_display_widget_ctx *ctx, float points)
{
	return points * ctx->pt;
}

const lv_font_t *dashio_graph_font(const struct dashio_display_widget_ctx *ctx)
{
	return dashio_display_font_size((int32_t)pts(ctx, LABEL_FONT));
}

/* The number on an axis's i-th of n grid lines, from 'from' to 'to' */
static double axis_value(float from, float to, int i, int n)
{
	return (double)from + ((double)to - (double)from) * ((double)i / (double)MAX(n - 1, 1));
}

/* The widest of an axis's numbers */
static float y_labels_width(float min, float max, int bars, const lv_font_t *font)
{
	float widest = 0;
	char text[24];

	for (int i = 0; i < bars; i++) {
		dashio_display_number(text, sizeof(text), axis_value(max, min, i, bars),
				      Y_PRECISION);
		widest = MAX(widest, (float)dashio_draw_text_width(text, font));
	}
	return widest;
}

struct dashio_graph_geom dashio_graph_geom(const struct dashio_display_widget_ctx *ctx,
					   const struct dashio_graph_setup *s, float height)
{
	const lv_font_t *font = dashio_graph_font(ctx);
	float w = (float)ctx->width;
	float fos = pts(ctx, FRAME_SPACE);
	float font_pt = pts(ctx, LABEL_FONT);
	float glw = pts(ctx, GRID_WIDTH);
	struct dashio_graph_geom g = {.height = height};

	if (s->x_title[0] != '\0') {
		g.x_space = 2.0f * font_pt * X_FONT_SPACE; // The numbers and the title
	}
	if (s->y_title[0] != '\0') {
		g.y_space = y_labels_width(s->y_min, s->y_max, s->y_bars, font) +
			    font_pt * Y_FONT_SPACE;
		g.tick_l = pts(ctx, TICK_LENGTH);
	}
	if (s->y_title_rt[0] != '\0') {
		g.y_space_r = y_labels_width(s->y_min_rt, s->y_max_rt, s->y_bars, font) +
			      font_pt * Y_FONT_SPACE;
		g.tick_r = pts(ctx, TICK_LENGTH);
	}

	float left = fos + g.y_space;
	float right = fos + g.y_space_r;
	float bottom = 2.0f * fos + g.x_space;

	if (left + pts(ctx, MIN_FRAME) + right > w) {
		left = right = 0; // Too narrow for the numbers: the app's constraints give up
	}
	if (bottom + fos + pts(ctx, MIN_FRAME) >= height) {
		bottom = 0;
	}
	g.grid_x1 = left;
	g.grid_y1 = fos;
	g.grid_w = MAX(w - left - right, 1.0f);
	g.grid_h = MAX(height - fos - bottom, 1.0f);
	g.plot_x1 = g.grid_x1 + (g.tick_l > 0 ? g.tick_l + glw : 0);
	g.plot_y1 = g.grid_y1 + glw;
	g.plot_w = MAX(g.grid_x1 + g.grid_w - (g.tick_r > 0 ? g.tick_r + glw : 0) - g.plot_x1, 1);
	g.plot_h = MAX(g.grid_h - pts(ctx, TICK_LENGTH) - 2.0f * glw, 1);
	return g;
}

lv_area_t dashio_graph_plot(const lv_area_t *a, const struct dashio_graph_geom *g)
{
	return dashio_draw_area(a->x1 + (int32_t)lroundf(g->plot_x1),
				a->y1 + (int32_t)lroundf(g->plot_y1), (int32_t)lroundf(g->plot_w),
				(int32_t)lroundf(g->plot_h));
}

static void grid_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
		      const lv_area_t *a, const struct dashio_graph_setup *s,
		      const struct dashio_graph_geom *g)
{
	float glw = pts(ctx, GRID_WIDTH);
	int32_t width = MAX((int32_t)lroundf(glw), 1);
	float x0 = (float)a->x1 + g->grid_x1;
	float y0 = (float)a->y1 + g->grid_y1;
	float v_space = (g->grid_h - pts(ctx, TICK_LENGTH) - glw) / (float)(s->y_bars - 1);
	float h_space = (g->grid_w - g->tick_l - g->tick_r - glw) / (float)(s->x_bars - 1);

	for (int i = 0; i < s->y_bars; i++) {
		float y = y0 + glw / 2 + v_space * (float)i;

		dashio_draw_line(layer, x0, y, x0 + g->grid_w, y, width, ctx->color, GRID_OPA,
				 false);
	}
	for (int i = 0; i < s->x_bars; i++) {
		float x = x0 + glw / 2 + g->tick_l + h_space * (float)i;

		dashio_draw_line(layer, x, y0, x, y0 + g->grid_h, width, ctx->color, GRID_OPA,
				 false);
	}
}

static void label_at(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx, float x1,
		     float cy, const char *text, const lv_font_t *font)
{
	int32_t w = dashio_draw_text_width(text, font) + 1;
	int32_t h = lv_font_get_line_height(font);
	lv_area_t at =
		dashio_draw_area((int32_t)lroundf(x1), (int32_t)lroundf(cy - h / 2.0f), w, h);

	dashio_draw_text(layer, &at, text, font, ctx->color, LV_OPA_COVER, LV_TEXT_ALIGN_LEFT);
}

/* One side's y numbers: right-aligned against the grid on the left, left-aligned on the right */
static void y_labels_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			  const lv_area_t *a, const struct dashio_graph_setup *s,
			  const struct dashio_graph_geom *g, bool right, const lv_font_t *font)
{
	float fos = pts(ctx, FRAME_SPACE);
	float glw = pts(ctx, GRID_WIDTH);
	float font_pt = pts(ctx, LABEL_FONT);
	float v_space = (g->grid_h - pts(ctx, TICK_LENGTH) - glw) / (float)(s->y_bars - 1);
	float min = right ? s->y_min_rt : s->y_min;
	float max = right ? s->y_max_rt : s->y_max;
	float lh = (float)lv_font_get_line_height(font);

	for (int i = 0; i < s->y_bars; i++) {
		char text[24];
		float cy = glw / 2 + v_space * (float)i + fos;

		dashio_display_number(text, sizeof(text), axis_value(max, min, i, s->y_bars),
				      Y_PRECISION);

		float w = (float)dashio_draw_text_width(text, font);

		if (cy - lh / 2 < fos / 2) {
			cy += cy - lh / 2 + fos / 2; // GraphFrame's nudge for the top number
		}

		float x1 = right ? (float)ctx->width - fos - g->y_space_r + font_pt / 2
				 : fos + g->y_space - w - font_pt / 2;

		label_at(layer, ctx, (float)a->x1 + x1, (float)a->y1 + cy, text, font);
	}
}

/* The x numbers, then the title (and a scrolled Time Graph's start time) under the lines */
static void x_labels_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			  const lv_area_t *a, const struct dashio_graph_setup *s,
			  const struct dashio_graph_geom *g, const lv_font_t *font)
{
	float fos = pts(ctx, FRAME_SPACE);
	float glw = pts(ctx, GRID_WIDTH);
	float font_pt = pts(ctx, LABEL_FONT);
	int n = s->x_bars - (s->x_between ? 1 : 0);
	float space = (g->grid_w - g->tick_l - g->tick_r - glw) / (float)MAX(n - 1, 1);
	float cy = g->height - fos - g->x_space + font_pt / 2;
	float first_x1 = 0;

	for (int i = 0; i < n; i++) {
		char text[24];
		/* Scrolled back, the numbers count from the start time */
		double v = (s->x_start != NULL) ? axis_value(0, s->x_max - s->x_min, i, n)
						: axis_value(s->x_min, s->x_max, i, n);
		float x = glw / 2 + space * (float)i + g->tick_l;

		if (s->x_between) {
			x += g->grid_w / (float)n / 2;
		}
		dashio_display_number_sci(text, sizeof(text), v, X_PRECISION, X_SCI_DIGITS);

		float w = (float)dashio_draw_text_width(text, font);
		float x1 = fos + g->y_space + x - w / 2;

		x1 = MIN(x1, (float)ctx->width - fos - w); // Kept in, as the app keeps them
		x1 = MAX(x1, fos);
		if (i == 0) {
			first_x1 = x1;
		}
		label_at(layer, ctx, (float)a->x1 + x1, (float)a->y1 + cy, text, font);
	}

	int32_t lh = lv_font_get_line_height(font);
	lv_area_t at = {
		.x1 = a->x1 + (int32_t)g->plot_x1,
		.x2 = a->x1 + (int32_t)(g->plot_x1 + g->plot_w) - 1,
		.y2 = a->y1 + (int32_t)lroundf(g->height - pts(ctx, HALF_SPACE)),
	};
	lv_text_align_t align = LV_TEXT_ALIGN_CENTER;

	at.y1 = at.y2 - lh + 1;
	if (s->x_start != NULL) {
		int32_t start_w = dashio_draw_text_width(s->x_start, font);
		lv_area_t start = at;

		start.x1 = a->x1 + (int32_t)lroundf(first_x1);
		start.x2 = start.x1 + start_w;
		dashio_draw_text(layer, &start, s->x_start, font, ctx->color, LV_OPA_COVER,
				 LV_TEXT_ALIGN_LEFT);
		if ((float)(start_w * 2 + dashio_draw_text_width(s->x_title, font)) >
		    g->plot_w * CROWDED) {
			align = LV_TEXT_ALIGN_RIGHT;
		}
	}
	dashio_draw_text(layer, &at, s->x_title, font, ctx->color, LV_OPA_COVER, align);
}

void dashio_graph_frame_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			     const lv_area_t *a, const struct dashio_graph_setup *s,
			     const struct dashio_graph_geom *g)
{
	const lv_font_t *font = dashio_graph_font(ctx);

	grid_draw(layer, ctx, a, s, g);
	if (s->y_title[0] != '\0') {
		y_labels_draw(layer, ctx, a, s, g, false, font);
	}
	if (s->y_title_rt[0] != '\0') {
		y_labels_draw(layer, ctx, a, s, g, true, font);
	}
	if (s->x_title[0] != '\0') {
		x_labels_draw(layer, ctx, a, s, g, font);
	}
}

static void y_title_create(const struct dashio_display_widget_ctx *ctx, const char *text,
			   bool right, const struct dashio_graph_geom *g, const lv_font_t *font)
{
	lv_obj_t *label = lv_label_create(ctx->area);
	int32_t w = dashio_draw_text_width(text, font) + 1;
	int32_t h = lv_font_get_line_height(font);
	float fos = pts(ctx, FRAME_SPACE);
	float cx = right ? (float)ctx->width - fos - (float)h / 2 : fos + (float)h / 2;
	float cy = fos + g->plot_h / 2;

	lv_label_set_text(label, text);
	lv_obj_set_style_text_font(label, font, 0);
	lv_obj_set_style_text_color(label, ctx->color, 0);
	lv_obj_set_size(label, w, h);
	lv_obj_set_pos(label, (int32_t)lroundf(cx - (float)w / 2),
		       (int32_t)lroundf(cy - (float)h / 2));
	lv_obj_set_style_transform_pivot_x(label, w / 2, 0);
	lv_obj_set_style_transform_pivot_y(label, h / 2, 0);
	lv_obj_set_style_transform_rotation(label, -900, 0);
	dashio_lv_set_clickable(label, false);
}

void dashio_graph_titles_create(const struct dashio_display_widget_ctx *ctx,
				const struct dashio_graph_setup *s,
				const struct dashio_graph_geom *g)
{
	const lv_font_t *font = dashio_graph_font(ctx);

	if (s->y_title[0] != '\0') {
		y_title_create(ctx, s->y_title, false, g, font);
	}
	if (s->y_title_rt[0] != '\0') {
		y_title_create(ctx, s->y_title_rt, true, g, font);
	}
}

void dashio_graph_key_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			   const lv_area_t *plot, const struct dashio_graph_key *keys, int n,
			   int32_t size, bool left)
{
	const lv_font_t *font = dashio_display_font_size(size);
	int32_t lh = lv_font_get_line_height(font);
	int32_t widest = 0;
	int named = 0;

	for (int i = 0; i < n; i++) {
		if (keys[i].name[0] != '\0') {
			widest = MAX(widest, dashio_draw_text_width(keys[i].name, font));
			named++;
		}
	}
	if (named == 0) {
		return;
	}

	int32_t half = (int32_t)lroundf(pts(ctx, HALF_SPACE));
	int32_t std = (int32_t)lroundf(pts(ctx, STD_SPACE));
	lv_area_t text = {.y1 = plot->y1 + std};
	/* The box: the control's background, more solid the more solid that is */
	float solid = 1.0f - (float)ctx->view->ctrl_bkgnd_transparency / 100.0f;
	lv_opa_t opa = (lv_opa_t)lroundf(255.0f * (0.25f + 0.5f * solid));

	text.x1 = left ? plot->x1 + half : plot->x2 + 1 - std - widest;
	text.x2 = text.x1 + widest - 1;
	text.y2 = text.y1 + named * lh - 1;

	lv_area_t box = text;

	lv_area_increase(&box, half, half);
	dashio_draw_rect(layer, &box, half, 0, ctx->fill, opa);
	for (int i = 0; i < n; i++) {
		if (keys[i].name[0] == '\0') {
			continue;
		}
		text.y2 = text.y1 + lh - 1;
		dashio_draw_text(layer, &text, keys[i].name, font, keys[i].color, LV_OPA_COVER,
				 LV_TEXT_ALIGN_LEFT);
		text.y1 += lh;
	}
}

void dashio_graph_clipped(lv_layer_t *layer, const lv_area_t *area,
			  void (*draw)(lv_layer_t *layer, const void *arg), const void *arg)
{
	/* LVGL's intersection is named differently in each version */
	lv_area_t clip = layer->_clip_area;
	lv_area_t inside = {
		.x1 = MAX(clip.x1, area->x1),
		.y1 = MAX(clip.y1, area->y1),
		.x2 = MIN(clip.x2, area->x2),
		.y2 = MIN(clip.y2, area->y2),
	};

	if (inside.x1 <= inside.x2 && inside.y1 <= inside.y2) {
		layer->_clip_area = inside;
		draw(layer, arg);
		layer->_clip_area = clip;
	}
}
