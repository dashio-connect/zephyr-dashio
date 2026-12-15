/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Chart: "\t<id>\tCHRT\t<control>\t<line>\t<name>\t<LINE|BAR|SEGBAR|PEAKBAR|DEL>\t<colour>
 * [\t<L|R>]\t<value>...\n", a line's values spread evenly across the chart. Drawn as the app's
 * ChartDisplay with KBGraphs' LineAndBarGraph, in a GraphFrame (dashio_display_graph.c): the
 * lines clipped to the grid, bars behind lines, and the grid over them; the key of their names,
 * sized for how many there are; a tap shows or hides it.
 *
 * The lines are kept apart from the other controls' messages (dashio_display_chart_store()), each
 * Chart's in its own table, so a Chart shows them all when its view comes round.
 */

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_graph.h"
#include "dashio_display_shared.h"

/* LineAndBarGraph's sizes, in points */
#define LINE_WIDTH   1.5f
#define BAR_WIDTH    0.75f // Of the space for each value
#define SEGMENT_PT   11.0f // ChartDisplay's SEGMENT_HEIGTH: a segmented bar's segment
#define SEG_SPACE    2.0f
#define SEG_RADIUS   2.0f
#define PEAK_HEIGHT  4.0f
#define PEAK_RADIUS  2.0f
#define KEY_MIN_FONT 8.0f
#define KEY_FONT_DIV 5.0f   // MAX_FONT_SCALE
#define KEY_HIDDEN   BIT(0) // In the state's has: tapped to hide the key

static float pts(const struct dashio_display_widget_ctx *ctx, float points)
{
	return points * ctx->pt;
}

/* Keep a field's value: a number, else NAN, as the app's Double() */
static float value_of(const char *text, size_t len)
{
	char buf[32];
	double v;

	while (len > 0 && *text == ' ') {
		text++;
		len--;
	}
	while (len > 0 && text[len - 1] == ' ') {
		len--;
	}
	if (len == 0 || len >= sizeof(buf)) {
		return NAN;
	}
	memcpy(buf, text, len);
	buf[len] = '\0';
	return dashio_display_parse_double(buf, &v) ? (float)v : NAN;
}

static uint8_t line_type(const char *name)
{
	if (strcasecmp(name, "BAR") == 0) {
		return DASHIO_DISPLAY_CHART_BAR;
	}
	if (strcasecmp(name, "SEGBAR") == 0) {
		return DASHIO_DISPLAY_CHART_SEGBAR;
	}
	if (strcasecmp(name, "PEAKBAR") == 0) {
		return DASHIO_DISPLAY_CHART_PEAKBAR;
	}
	return DASHIO_DISPLAY_CHART_LINE;
}

void dashio_display_chart_store(const struct dashio_display_control *c,
				const struct dashio_display_msg *msg)
{
	struct dashio_display_chart_line *lines = c->params.chart.lines;
	struct dashio_display_chart_line *line = NULL;
	char id[DASHIO_DISPLAY_CHART_ID_SIZE];
	size_t first = 5; // The first value's field, after any axis

	if (msg->type != DASHIO_CONTROL_CHART || msg->num_fields < 5 || lines == NULL) {
		return;
	}
	snprintf(id, sizeof(id), "%s", msg->fields[1]);
	for (int i = 0; i < DASHIO_DISPLAY_CHART_LINES; i++) {
		if (lines[i].id[0] != '\0' && strcmp(lines[i].id, id) == 0) {
			line = &lines[i];
			break;
		}
	}
	if (strcasecmp(msg->fields[3], "DEL") == 0) {
		if (line != NULL) {
			/* The rest move up, keeping their order */
			size_t after = &lines[DASHIO_DISPLAY_CHART_LINES] - line - 1;

			memmove(line, line + 1, after * sizeof(*line));
			lines[DASHIO_DISPLAY_CHART_LINES - 1].id[0] = '\0';
		}
		return;
	}

	bool right = false;

	if (msg->num_fields > 5) {
		char axis = (char)toupper((unsigned char)msg->fields[5][0]);

		if (axis == 'R' || axis == 'L') {
			right = axis == 'R';
			first = 6;
		}
	}
	/* The values: the fields left, the last holding any past the decoder's most, tabs and all
	 */
	float values[DASHIO_DISPLAY_CHART_POINTS];
	uint16_t count = 0;

	for (size_t f = first; f < msg->num_fields && count < ARRAY_SIZE(values); f++) {
		const char *s = msg->fields[f];

		for (;;) {
			size_t len = strcspn(s, "\t");

			values[count++] = value_of(s, len);
			if (s[len] != '\t' || count == ARRAY_SIZE(values)) {
				break;
			}
			s += len + 1;
		}
	}
	if (line == NULL) {
		/* A new line: only one with values, and only while there's room */
		for (int i = 0; i < DASHIO_DISPLAY_CHART_LINES && count > 0; i++) {
			if (lines[i].id[0] == '\0') {
				line = &lines[i];
				snprintf(line->id, sizeof(line->id), "%s", id);
				break;
			}
		}
		if (line == NULL) {
			return;
		}
	}
	snprintf(line->name, sizeof(line->name), "%s", msg->fields[2]);
	line->type = line_type(msg->fields[3]);
	lv_color_t color = dashio_display_msg_color(msg->fields[4], lv_color_black());

	line->color = ((uint32_t)color.red << 16) | ((uint32_t)color.green << 8) | color.blue;
	line->right = right;
	memcpy(line->values, values, count * sizeof(values[0]));
	line->count = count;
}

/* The chart's frame: the layout's axes */
static struct dashio_graph_setup chart_setup(const struct dashio_display_chart *p)
{
	return (struct dashio_graph_setup){
		.x_title = p->x_label,
		.y_title = p->y_label,
		.y_title_rt = p->y_label_rt,
		.x_min = p->x_min,
		.x_max = p->x_max,
		.y_min = p->y_min,
		.y_max = p->y_max,
		.y_min_rt = p->y_min_rt,
		.y_max_rt = p->y_max_rt,
		.x_bars = p->x_bars,
		.y_bars = p->y_bars,
		.x_between = p->x_between,
	};
}

static void line_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
		      const lv_area_t *plot, const struct dashio_display_chart_line *line)
{
	const struct dashio_display_chart *p = &ctx->control->params.chart;
	float min = line->right ? p->y_min_rt : p->y_min;
	float max = line->right ? p->y_max_rt : p->y_max;
	float pw = (float)lv_area_get_width(plot);
	float ph = (float)lv_area_get_height(plot);
	lv_color_t color = lv_color_hex(line->color);
	int n = line->count;

	if (n < 2 || max == min) {
		return;
	}
	if (line->type == DASHIO_DISPLAY_CHART_LINE) {
		/* A line through the points, over any gaps */
		float lw = pts(ctx, LINE_WIDTH);
		float h_adj = ph - lw;
		float y_factor = h_adj / (max - min);
		float last_x = 0, last_y = 0;
		bool started = false;

		for (int i = 0; i < n; i++) {
			if (isnan(line->values[i])) {
				continue;
			}
			float x = (float)plot->x1 + (float)i * pw / (float)(n - 1);
			float y = (float)plot->y1 + h_adj - (line->values[i] - min) * y_factor +
				  lw / 2;

			if (started) {
				dashio_draw_line(layer, last_x, last_y, x, y,
						 MAX((int32_t)lroundf(lw), 1), color, LV_OPA_COVER,
						 true);
			}
			last_x = x;
			last_y = y;
			started = true;
		}
		return;
	}

	/* Bars: one to a value, each in the middle of its share of the width */
	float centres = pw / (float)n;
	float bar_w = centres * BAR_WIDTH;
	int segments =
		(line->type == DASHIO_DISPLAY_CHART_SEGBAR) ? (int)(ph / ctx->pt / SEGMENT_PT) : 1;

	for (int i = 0; i < n; i++) {
		if (isnan(line->values[i])) {
			continue;
		}
		float percent = (line->values[i] - min) * 100.0f / (max - min);
		float x = (float)plot->x1 + (float)i * centres + centres / 2;
		lv_area_t r = {
			.x1 = (int32_t)lroundf(x - bar_w / 2),
			.x2 = (int32_t)lroundf(x + bar_w / 2) - 1,
			.y1 = plot->y1,
			.y2 = plot->y2,
		};

		if (line->type == DASHIO_DISPLAY_CHART_PEAKBAR) {
			/* A bar's top alone, kept just outside the frame past either end */
			float thick = pts(ctx, PEAK_HEIGHT);
			float pos = CLAMP(ph - percent * ph / 100, -thick, ph + thick);

			r.y1 = plot->y1 + (int32_t)lroundf(pos - thick / 2);
			r.y2 = r.y1 + MAX((int32_t)lroundf(thick), 1) - 1;
			dashio_draw_rect(layer, &r, (int32_t)lroundf(pts(ctx, PEAK_RADIUS)), 0,
					 color, LV_OPA_COVER);
		} else {
			dashio_draw_bar(layer, &r, false, percent, 100.0f, segments,
					pts(ctx, SEG_SPACE), (int32_t)lroundf(pts(ctx, SEG_RADIUS)),
					color, LV_OPA_COVER);
		}
	}
}

/* GetTitleFontSize(lines / 1.5): smaller for more lines */
static int32_t key_font_size(const struct dashio_display_widget_ctx *ctx, int lines)
{
	float size = (float)ctx->view->ctrl_title_font_size * ctx->pt;
	float most = (float)ctx->height / (KEY_FONT_DIV * (float)lines / 1.5f);

	return (int32_t)MAX(MIN(size, most), KEY_MIN_FONT * ctx->pt);
}

struct lines_arg {
	const struct dashio_display_widget_ctx *ctx;
	const lv_area_t *plot;
};

/* Bars behind, lines in front */
static void lines_draw(lv_layer_t *layer, const void *arg)
{
	const struct lines_arg *l = arg;
	const struct dashio_display_chart_line *lines = l->ctx->control->params.chart.lines;

	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < DASHIO_DISPLAY_CHART_LINES && lines[i].id[0] != '\0'; i++) {
			if ((lines[i].type == DASHIO_DISPLAY_CHART_LINE) == (pass == 1)) {
				line_draw(layer, l->ctx, l->plot, &lines[i]);
			}
		}
	}
}

static void chart_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_chart *p = &ctx->control->params.chart;
	lv_layer_t *layer = lv_event_get_layer(e);
	struct dashio_graph_setup s = chart_setup(p);
	struct dashio_graph_geom g = dashio_graph_geom(ctx, &s, (float)ctx->height);
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);

	lv_area_t plot = dashio_graph_plot(&a, &g);

	if (p->lines != NULL) {
		dashio_graph_clipped(layer, &plot, lines_draw,
				     &(struct lines_arg){.ctx = ctx, .plot = &plot});
	}
	dashio_graph_frame_draw(layer, ctx, &a, &s, &g); // The grid over the lines
	if (p->lines == NULL || (ctx->state->has & KEY_HIDDEN)) {
		return;
	}

	struct dashio_graph_key keys[DASHIO_DISPLAY_CHART_LINES];
	int n = 0;

	for (; n < DASHIO_DISPLAY_CHART_LINES && p->lines[n].id[0] != '\0'; n++) {
		keys[n] = (struct dashio_graph_key){
			.name = p->lines[n].name,
			.color = lv_color_hex(p->lines[n].color),
		};
	}
	if (n > 0) {
		dashio_graph_key_draw(layer, ctx, &plot, keys, n, key_font_size(ctx, n),
				      p->key_left);
	}
}

static void chart_clicked(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);

	ctx->state->has ^= KEY_HIDDEN;
	lv_obj_invalidate(ctx->area);
}

static void chart_create(const struct dashio_display_widget_ctx *ctx)
{
	struct dashio_graph_setup s = chart_setup(&ctx->control->params.chart);
	struct dashio_graph_geom g = dashio_graph_geom(ctx, &s, (float)ctx->height);

	lv_obj_add_event_cb(ctx->area, chart_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	lv_obj_add_event_cb(ctx->area, chart_clicked, LV_EVENT_CLICKED, (void *)ctx);
	dashio_lv_set_clickable(ctx->area, true);
	dashio_graph_titles_create(ctx, &s, &g);
}

static void chart_update(const struct dashio_display_widget_ctx *ctx,
			 const struct dashio_display_msg *msg)
{
	ARG_UNUSED(msg);
	lv_obj_invalidate(ctx->area); // Drawn from the kept lines
}

DASHIO_DISPLAY_WIDGET_DEFINE(chart, DASHIO_CONTROL_CHART, chart_create, chart_update);
