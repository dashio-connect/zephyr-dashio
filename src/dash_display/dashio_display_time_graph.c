/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Time Graph: "\t<id>\tTGRPH\t<control>\t<BRDCST|dashboard>\t<line>\t<name>\t<LINE|BAR|BOOL|DEL>
 * \t<colour>[\t<left|right>]\t<time>,<value>...\n", each point an ISO 8601 time and its value
 * (B for a break; T or F for a BOOL line's). Drawn as the app's TimeGraphDisplay, in a GraphFrame
 * (dashio_display_graph.c): the last stretch of time at the layout's time scale, now at the right,
 * the x numbers in the scale's units back from now; a LINE through its points, a BAR as steps
 * filled to 0 (half opaque) with the steps over them, a BOOL as steps filled below, true at the
 * top and false off the bottom; the key of the lines' names, in the app's middle font. Under the
 * graph, the app's toolbar: its menu (here: shows or hides the key, as a tap on the graph does),
 * zoom out, zoom in and back to now. A drag scrolls back in time, as the app's pan does; scrolled
 * back, the numbers count from the start, whose time shows under them.
 *
 * The points are kept apart from the other controls' messages (dashio_display_time_graph_store()),
 * each line's oldest first, so the graph shows them all when its view comes round. It shows the
 * points the device sends while the screen runs: a point needs the clock set.
 */

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <zephyr/sys/clock.h>
#include <zephyr/sys/util.h>

#include <dashio_internals.h>

#include "dashio_display_draw.h"
#include "dashio_display_graph.h"
#include "dashio_display_shared.h"
#include "dashio_display_text.h"

/* TimeGraphDisplay's sizes, in points */
#define TOOLBAR_HEIGHT 32.0f // BUTTON_TOOLBAR_HEIGHT
#define BUTTON_SIZE    26.0f
#define TOOLBAR_SIDE   8.0f  // STD_SPACE
#define TOOLBAR_MIN    5.0f  // Shown when the control is wider than this many buttons
#define KEY_FONT       13.5f // MED_FONT_SIZE
#define LINE_WIDTH     1.5f
#define FILL_OPA       128      // A BAR's and BOOL's fill: 0.5
#define PAN_STEPS      20       // A drag moves the time in twentieths of the scale's unit
#define DRAG_MOVED     8.0f     // Points a press moves to be a drag, not a tap
#define KEY_HIDDEN     BIT(0)   // In the state's has: tapped to hide the key
#define DEFAULT_COLOR  0xE6194B // The app's line palette's first, for a line with no colour

/* Each time scale: SetupGraphFrame()'s x axis */
static const struct time_scale {
	const char *title;
	int32_t unit;     // Seconds to one of the x axis's units (xFactor)
	int16_t span;     // In units, back from now
	uint8_t bars;     // The x grid lines
	uint8_t update_s; // Redrawn this often
} scales[DASHIO_DISPLAY_TIME_SCALES] = {
	[DASHIO_DISPLAY_TIME_5_MINS] = {"Minutes", 60, 5, 6, 5},
	[DASHIO_DISPLAY_TIME_15_MINS] = {"Minutes", 60, 15, 4, 5},
	[DASHIO_DISPLAY_TIME_30_MINS] = {"Minutes", 60, 30, 7, 10},
	[DASHIO_DISPLAY_TIME_1_HOUR] = {"Minutes", 60, 60, 7, 20},
	[DASHIO_DISPLAY_TIME_3_HOURS] = {"Hours", 3600, 3, 4, 30},
	[DASHIO_DISPLAY_TIME_6_HOURS] = {"Hours", 3600, 6, 7, 60},
	[DASHIO_DISPLAY_TIME_12_HOURS] = {"Hours", 3600, 12, 7, 120},
	[DASHIO_DISPLAY_TIME_1_DAY] = {"Hours", 3600, 24, 5, 120},
	[DASHIO_DISPLAY_TIME_2_DAYS] = {"Hours", 3600, 48, 5, 120},
	[DASHIO_DISPLAY_TIME_3_DAYS] = {"Days", 86400, 3, 4, 120},
	[DASHIO_DISPLAY_TIME_1_WEEK] = {"Days", 86400, 7, 8, 120},
	[DASHIO_DISPLAY_TIME_2_WEEKS] = {"Days", 86400, 14, 8, 120},
	[DASHIO_DISPLAY_TIME_1_MONTH] = {"Weeks", 604800, 4, 5, 120},
	[DASHIO_DISPLAY_TIME_3_MONTHS] = {"Months", 2628000, 3, 4, 120}, // A month: 365/12 days
	[DASHIO_DISPLAY_TIME_6_MONTHS] = {"Months", 2628000, 6, 7, 120},
	[DASHIO_DISPLAY_TIME_1_YEAR] = {"Months", 2628000, 12, 7, 120},
};

/* The toolbar's buttons, left to right */
enum tool {
	TOOL_MENU,
	TOOL_ZOOM_OUT,
	TOOL_ZOOM_IN,
	TOOL_NOW,
	TOOLS,
};
static const char *const tool_icons[TOOLS] = {"Menu", "Zoom Out", "Zoom In", "Right Double 2"};

/* A drag in progress: one at a time, as there's one finger */
static struct {
	int64_t offset_before;
	float moved; // Pixels across, since pressed
	float most;  // The most it's moved either way
} drag;

static float pts(const struct dashio_display_widget_ctx *ctx, float points)
{
	return points * ctx->pt;
}

/* Keeping the points */

static uint8_t line_type(const char *name)
{
	if (strcasecmp(name, "BAR") == 0) {
		return DASHIO_DISPLAY_TIME_GRAPH_BAR;
	}
	if (strcasecmp(name, "BOOL") == 0) {
		return DASHIO_DISPLAY_TIME_GRAPH_BOOL;
	}
	return DASHIO_DISPLAY_TIME_GRAPH_LINE;
}

/* A point's value, as the app reads it: false if it isn't one (an array of values included) */
static bool point_value(const char *text, uint8_t type, float *value)
{
	char buf[32];
	size_t n = 0;
	double v;

	for (; *text != '\0' && n < sizeof(buf) - 1; text++) {
		if (*text != ' ') {
			buf[n++] = (char)toupper((unsigned char)*text);
		}
	}
	buf[n] = '\0';
	if (type == DASHIO_DISPLAY_TIME_GRAPH_BOOL) {
		if (strcmp(buf, "TRUE") == 0 || strcmp(buf, "T") == 0 || strcmp(buf, "HIGH") == 0 ||
		    strcmp(buf, "H") == 0) {
			*value = 1.0f;
			return true;
		}
		if (strcmp(buf, "FALSE") == 0 || strcmp(buf, "F") == 0 || strcmp(buf, "LOW") == 0 ||
		    strcmp(buf, "L") == 0) {
			*value = 0.0f;
			return true;
		}
		return false;
	}
	if (strcmp(buf, "B") == 0 || strcmp(buf, "BREAK") == 0) {
		*value = NAN;
		return true;
	}
	if (dashio_display_parse_double(buf, &v)) {
		*value = (float)v;
		return true;
	}
	return false;
}

/* A point into its line, in time order; the oldest quarter goes when it's full */
static void point_add(struct dashio_display_time_line *line, int64_t time, float value)
{
	struct dashio_display_time_point *p = line->points;
	size_t i;

	if (line->count == DASHIO_DISPLAY_TIME_GRAPH_POINTS) {
		size_t drop = MAX(DASHIO_DISPLAY_TIME_GRAPH_POINTS / 4, 1);

		memmove(p, &p[drop], (line->count - drop) * sizeof(*p));
		line->count -= drop;
	}
	for (i = line->count; i > 0 && p[i - 1].time > time; i--) {
	}
	if (i > 0 && p[i - 1].time == time &&
	    (p[i - 1].value == value || (isnan(p[i - 1].value) && isnan(value)))) {
		return; // Had already
	}
	memmove(&p[i + 1], &p[i], (line->count - i) * sizeof(*p));
	p[i] = (struct dashio_display_time_point){.time = time, .value = value};
	line->count++;
}

/* "<time>,<value>" */
static void field_add(struct dashio_display_time_line *line, const char *s, size_t len)
{
	char buf[64];
	char *comma;
	int64_t time;
	float value;

	if (len == 0 || len >= sizeof(buf)) {
		return;
	}
	memcpy(buf, s, len);
	buf[len] = '\0';
	comma = strchr(buf, ',');
	if (comma == NULL) {
		return;
	}
	*comma = '\0';
	if (dashio_display_text_epoch(buf, &time) && point_value(comma + 1, line->type, &value)) {
		point_add(line, time, value);
	}
}

void dashio_display_time_graph_store(const struct dashio_display_control *c,
				     const struct dashio_display_msg *msg)
{
	struct dashio_display_time_lines *tl = c->params.time_graph.lines;
	struct dashio_display_time_line *lines;
	struct dashio_display_time_line *line = NULL;
	char id[DASHIO_DISPLAY_CHART_ID_SIZE];
	size_t first = 6; // The first point's field, after any axis

	if (msg->type != DASHIO_CONTROL_TIME_GRAPH || msg->num_fields < 5 || tl == NULL) {
		return;
	}
	lines = tl->lines;
	snprintf(id, sizeof(id), "%s", msg->fields[2]);
	for (int i = 0; i < DASHIO_DISPLAY_TIME_GRAPH_LINES; i++) {
		if (lines[i].id[0] != '\0' && strcmp(lines[i].id, id) == 0) {
			line = &lines[i];
			break;
		}
	}
	if (strcasecmp(msg->fields[4], "DEL") == 0) {
		if (line != NULL) {
			/* The rest move up, keeping their order */
			size_t after = &lines[DASHIO_DISPLAY_TIME_GRAPH_LINES] - line - 1;

			memmove(line, line + 1, after * sizeof(*line));
			lines[DASHIO_DISPLAY_TIME_GRAPH_LINES - 1].id[0] = '\0';
			lines[DASHIO_DISPLAY_TIME_GRAPH_LINES - 1].count = 0;
		}
		return;
	}
	if (line == NULL) {
		for (int i = 0; i < DASHIO_DISPLAY_TIME_GRAPH_LINES; i++) {
			if (lines[i].id[0] == '\0') {
				line = &lines[i];
				snprintf(line->id, sizeof(line->id), "%s", id);
				line->count = 0;
				break;
			}
		}
		if (line == NULL) {
			return; // No room
		}
	}

	lv_color_t color =
		(msg->num_fields > 5)
			? dashio_display_msg_color(msg->fields[5], lv_color_hex(DEFAULT_COLOR))
			: lv_color_hex(DEFAULT_COLOR);

	snprintf(line->name, sizeof(line->name), "%s", msg->fields[3]);
	line->type = line_type(msg->fields[4]);
	line->color = ((uint32_t)color.red << 16) | ((uint32_t)color.green << 8) | color.blue;
	line->right = false;
	if (msg->num_fields > 6 && strchr(msg->fields[6], ',') == NULL) {
		line->right = toupper((unsigned char)msg->fields[6][0]) == 'R';
		first = 7;
	}
	/* The points: the fields left, the last holding any past the decoder's most, tabs and all
	 */
	for (size_t f = first; f < msg->num_fields; f++) {
		for (const char *s = msg->fields[f];;) {
			size_t len = strcspn(s, "\t");

			field_add(line, s, len);
			if (s[len] != '\t') {
				break;
			}
			s += len + 1;
		}
	}
}

/* Drawing */

static uint8_t scale_of(const struct dashio_display_time_graph *p)
{
	return p->lines->zoomed ? p->lines->scale : p->scale;
}

/* Now: the clock, else (not set) the newest point */
static int64_t now_s(const struct dashio_display_time_lines *tl)
{
	struct timespec ts;
	int64_t newest = 0;

	if (sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) == 0 && ts.tv_sec >= DASHIO_VALID_TIME) {
		return ts.tv_sec;
	}
	for (int i = 0; i < DASHIO_DISPLAY_TIME_GRAPH_LINES; i++) {
		if (tl->lines[i].count > 0) {
			newest = MAX(newest, tl->lines[i].points[tl->lines[i].count - 1].time);
		}
	}
	return newest;
}

/* The graph's frame: the layout's y axes and the time scale's x axis */
static struct dashio_graph_setup tg_setup(const struct dashio_display_time_graph *p,
					  const char *start)
{
	const struct time_scale *ts = &scales[scale_of(p)];
	float back = (float)((double)p->lines->offset / ts->unit);

	return (struct dashio_graph_setup){
		.x_title = ts->title,
		.y_title = p->y_label,
		.y_title_rt = p->y_label_rt,
		.x_start = start,
		.x_min = -(float)ts->span - back,
		.x_max = -back,
		.y_min = p->y_min,
		.y_max = p->y_max,
		.y_min_rt = p->y_min_rt,
		.y_max_rt = p->y_max_rt,
		.x_bars = ts->bars,
		.y_bars = p->y_bars,
	};
}

static bool has_toolbar(const struct dashio_display_widget_ctx *ctx)
{
	return (float)ctx->width > pts(ctx, BUTTON_SIZE * TOOLBAR_MIN);
}

/* The graph's height: the area's, less the toolbar's */
static float graph_height(const struct dashio_display_widget_ctx *ctx)
{
	return MAX((float)ctx->height - pts(ctx, TOOLBAR_HEIGHT), 1.0f);
}

/* A toolbar button's centre, from the area's top left */
static lv_point_t tool_centre(const struct dashio_display_widget_ctx *ctx, int tool)
{
	float side = pts(ctx, TOOLBAR_SIDE);
	float size = pts(ctx, BUTTON_SIZE);
	float gap = ((float)ctx->width - 2 * side - TOOLS * size) / (TOOLS - 1);

	return (lv_point_t){
		.x = (int32_t)lroundf(side + size / 2 + (float)tool * (size + gap)),
		.y = (int32_t)lroundf(graph_height(ctx) + size / 2),
	};
}

struct lines_arg {
	const struct dashio_display_widget_ctx *ctx;
	const lv_area_t *plot;
	const struct dashio_graph_setup *s;
	int64_t now;
	int32_t unit;
};

/* Where a line's points go on the screen */
struct mapping {
	float x0, x_scale; // x = x0 + seconds from now * x_scale
	float y0, y_scale; // y = y0 - (value - min) * y_scale
	float min, max;
	float lw;
	float bottom; // The plot's bottom edge
};

static float map_x(const struct mapping *m, const struct lines_arg *l, int64_t time)
{
	return m->x0 + (float)(time - l->now) * m->x_scale;
}

static float map_y(const struct mapping *m, float value)
{
	return m->y0 - (value - m->min) * m->y_scale;
}

/* A line through the points, broken at each break */
static void path_draw(lv_layer_t *layer, const struct dashio_display_time_line *line,
		      const struct mapping *m, const struct lines_arg *l, size_t from, size_t to,
		      lv_color_t color)
{
	int32_t width = MAX((int32_t)lroundf(m->lw), 1);
	float last_x = 0, last_y = 0;
	bool started = false;

	for (size_t i = from; i < to; i++) {
		const struct dashio_display_time_point *p = &line->points[i];

		if (isnan(p->value)) {
			started = false;
			continue;
		}
		float x = map_x(m, l, p->time);
		float y = map_y(m, p->value);

		if (!started) {
			last_x = x;
			last_y = y;
			started = true;
			continue;
		}
		/* Points closer than a pixel to the last drawn are passed over, but not the last */
		if (fabsf(x - last_x) < 1.0f && fabsf(y - last_y) < 1.0f && i + 1 < to) {
			continue;
		}
		dashio_draw_line(layer, last_x, last_y, x, y, width, color, LV_OPA_COVER, true);
		last_x = x;
		last_y = y;
	}
}

/*
 * Steps: each point's value held until the next point (or now, after the last), filled to y0
 * half opaque, and for a BAR the steps drawn over the fill
 */
static void steps_draw(lv_layer_t *layer, const struct dashio_display_time_line *line,
		       const struct mapping *m, const struct lines_arg *l, size_t from, size_t to,
		       lv_color_t color, float y0, bool outline)
{
	int32_t width = MAX((int32_t)lroundf(m->lw), 1);
	bool is_bool = line->type == DASHIO_DISPLAY_TIME_GRAPH_BOOL;

	for (size_t i = from; i < to; i++) {
		const struct dashio_display_time_point *p = &line->points[i];

		if (isnan(p->value)) {
			continue;
		}
		/* A BOOL's true at the top, false below the bottom */
		float v = !is_bool ? p->value : (p->value > 0) ? m->max : m->min - fabsf(m->min);
		float y = map_y(m, v);
		float x1 = map_x(m, l, p->time);
		float x2 = (i + 1 < line->count) ? map_x(m, l, line->points[i + 1].time)
						 : map_x(m, l, l->now);
		bool next_valid = i + 1 < line->count && !isnan(line->points[i + 1].value);
		lv_area_t r = {
			.x1 = (int32_t)lroundf(x1),
			.x2 = (int32_t)lroundf(x2) - 1,
			.y1 = (int32_t)lroundf(MIN(y, y0)),
			.y2 = (int32_t)lroundf(MAX(y, y0)) - 1,
		};

		if (r.x2 >= r.x1 && r.y2 >= r.y1) {
			dashio_draw_rect(layer, &r, 0, 0, color, FILL_OPA);
		}
		if (!outline) {
			continue;
		}
		dashio_draw_line(layer, x1, y, x2, y, width, color, LV_OPA_COVER, false);
		if (next_valid && i + 1 < to) {
			float y_next = map_y(m, line->points[i + 1].value);

			dashio_draw_line(layer, x2, y, x2, y_next, width, color, LV_OPA_COVER,
					 false);
		}
	}
}

static void line_draw(lv_layer_t *layer, const struct lines_arg *l,
		      const struct dashio_display_time_line *line)
{
	const struct dashio_graph_setup *s = l->s;
	float min = line->right ? s->y_min_rt : s->y_min;
	float max = line->right ? s->y_max_rt : s->y_max;
	float pw = (float)lv_area_get_width(l->plot);
	float ph = (float)lv_area_get_height(l->plot);
	float span_s = (s->x_max - s->x_min) * (float)l->unit;
	lv_color_t color = lv_color_hex(line->color);
	struct mapping m = {.min = min, .max = max, .lw = pts(l->ctx, LINE_WIDTH)};

	if (line->count == 0 || max == min || span_s <= 0) {
		return;
	}
	/* DrawGraphXYLine's: the line's width kept inside the plot */
	float h_adj = ph - m.lw;

	m.x_scale = pw / span_s;
	m.x0 = (float)l->plot->x1 - s->x_min * (float)l->unit * m.x_scale;
	m.y_scale = h_adj / (max - min);
	m.y0 = (float)l->plot->y1 + h_adj + m.lw / 2;
	m.bottom = (float)l->plot->y1 + ph;

	/* The points in view, and one either side so the line runs off the edges */
	int64_t start = l->now + (int64_t)(s->x_min * (float)l->unit);
	int64_t end = l->now + (int64_t)(s->x_max * (float)l->unit);
	size_t from = 0;
	size_t to = line->count;

	while (from < line->count && line->points[from].time < start) {
		from++;
	}
	from = (from > 0) ? from - 1 : 0;
	for (size_t i = from; i < line->count; i++) {
		if (line->points[i].time > end) {
			to = i + 1;
			break;
		}
	}

	switch (line->type) {
	case DASHIO_DISPLAY_TIME_GRAPH_BAR:
		/* Filled to 0 (DrawGraphXYFlatLineFill to the centre) */
		steps_draw(layer, line, &m, l, from, to, color,
			   (float)l->plot->y1 + ph - (0 - min) * m.y_scale, true);
		break;
	case DASHIO_DISPLAY_TIME_GRAPH_BOOL:
		steps_draw(layer, line, &m, l, from, to, color, m.bottom, false);
		break;
	default:
		path_draw(layer, line, &m, l, from, to, color);
		break;
	}
}

static void lines_draw(lv_layer_t *layer, const void *arg)
{
	const struct lines_arg *l = arg;
	const struct dashio_display_time_line *lines =
		l->ctx->control->params.time_graph.lines->lines;

	/* Steps behind, lines in front, as LineAndBarGraph orders their images */
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < DASHIO_DISPLAY_TIME_GRAPH_LINES && lines[i].id[0] != '\0';
		     i++) {
			if ((lines[i].type == DASHIO_DISPLAY_TIME_GRAPH_LINE) == (pass == 1)) {
				line_draw(layer, l, &lines[i]);
			}
		}
	}
}

static void toolbar_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			 const lv_area_t *a)
{
	int32_t size = (int32_t)lroundf(pts(ctx, BUTTON_SIZE));

	for (int i = 0; i < TOOLS; i++) {
		lv_point_t c = tool_centre(ctx, i);

		dashio_display_icon_draw(layer, dashio_display_icon_find(tool_icons[i]),
					 a->x1 + c.x, a->y1 + c.y, size, ctx->tap, LV_OPA_COVER);
	}
}

static void tg_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_time_graph *p = &ctx->control->params.time_graph;
	const struct time_scale *ts = &scales[scale_of(p)];
	lv_layer_t *layer = lv_event_get_layer(e);
	int64_t now = now_s(p->lines);
	char start[48];
	lv_area_t a;

	if (p->lines->offset != 0) {
		int64_t from = now - p->lines->offset - (int64_t)ts->span * ts->unit;

		dashio_display_text_nice_time(start, sizeof(start), from,
					      CONFIG_DASHIO_DISPLAY_UTC_OFFSET, false);
	}

	struct dashio_graph_setup s = tg_setup(p, (p->lines->offset != 0) ? start : NULL);
	struct dashio_graph_geom g = dashio_graph_geom(ctx, &s, graph_height(ctx));

	lv_obj_get_coords(ctx->area, &a);

	lv_area_t plot = dashio_graph_plot(&a, &g);
	struct lines_arg l = {.ctx = ctx, .plot = &plot, .s = &s, .now = now, .unit = ts->unit};

	dashio_graph_clipped(layer, &plot, lines_draw, &l);
	dashio_graph_frame_draw(layer, ctx, &a, &s, &g); // The grid over the lines
	if (has_toolbar(ctx)) {
		toolbar_draw(layer, ctx, &a);
	}
	if (ctx->state->has & KEY_HIDDEN) {
		return;
	}

	struct dashio_graph_key keys[DASHIO_DISPLAY_TIME_GRAPH_LINES];
	int n = 0;

	for (; n < DASHIO_DISPLAY_TIME_GRAPH_LINES && p->lines->lines[n].id[0] != '\0'; n++) {
		keys[n] = (struct dashio_graph_key){
			.name = p->lines->lines[n].name,
			.color = lv_color_hex(p->lines->lines[n].color),
		};
	}
	if (n > 0) {
		dashio_graph_key_draw(layer, ctx, &plot, keys, n,
				      (int32_t)lroundf(pts(ctx, KEY_FONT)), p->key_left);
	}
}

/* Touch */

static void redraw_every(const struct dashio_display_widget_ctx *ctx);

/* ZoomTo(): the scale one step in or out, keeping the middle where it was when scrolled back */
static void zoom(const struct dashio_display_widget_ctx *ctx, int step)
{
	const struct dashio_display_time_graph *p = &ctx->control->params.time_graph;
	struct dashio_display_time_lines *tl = p->lines;
	int64_t old_span = (int64_t)scales[scale_of(p)].span * scales[scale_of(p)].unit;
	int scale = CLAMP((int)scale_of(p) + step, 0, DASHIO_DISPLAY_TIME_SCALES - 1);

	tl->scale = (uint8_t)scale;
	tl->zoomed = true;
	if (tl->offset != 0) {
		int64_t new_span = (int64_t)scales[scale].span * scales[scale].unit;

		tl->offset = MAX(tl->offset - (new_span - old_span) / 2, 0);
	}
	redraw_every(ctx);
}

static void tool_pressed(const struct dashio_display_widget_ctx *ctx, int tool)
{
	switch (tool) {
	case TOOL_MENU:
		ctx->state->has ^= KEY_HIDDEN;
		break;
	case TOOL_ZOOM_OUT:
		zoom(ctx, 1);
		break;
	case TOOL_ZOOM_IN:
		zoom(ctx, -1);
		break;
	default:
		ctx->control->params.time_graph.lines->offset = 0;
		break;
	}
	lv_obj_invalidate(ctx->area);
}

static void tg_pressed(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);

	drag.offset_before = ctx->control->params.time_graph.lines->offset;
	drag.moved = 0;
	drag.most = 0;
}

/* NewPanValue(): dragged right goes back in time */
static void tg_pressing(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_time_graph *p = &ctx->control->params.time_graph;
	const struct time_scale *ts = &scales[scale_of(p)];
	lv_point_t moved;

	lv_indev_get_vect(lv_indev_active(), &moved);
	if (moved.x == 0) {
		return;
	}
	drag.moved += (float)moved.x;
	drag.most = MAX(drag.most, fabsf(drag.moved));
	if (drag.most < pts(ctx, DRAG_MOVED)) {
		return;
	}

	double ratio = (double)drag.moved / ctx->width * ts->span;
	int64_t steps = (int64_t)lround(ratio * PAN_STEPS);
	int64_t offset = MAX(drag.offset_before + steps * ts->unit / PAN_STEPS, 0);

	if (offset != p->lines->offset) {
		p->lines->offset = offset;
		lv_obj_invalidate(ctx->area);
	}
}

/* A tap: a toolbar button, else the key shown or hidden */
static void tg_clicked(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	lv_point_t at;
	lv_area_t a;

	if (drag.most >= pts(ctx, DRAG_MOVED)) {
		return; // It was a drag
	}
	lv_indev_get_point(lv_indev_active(), &at);
	lv_obj_get_coords(ctx->area, &a);
	if (has_toolbar(ctx) && at.y - a.y1 >= (int32_t)graph_height(ctx)) {
		int32_t half = (int32_t)lroundf(pts(ctx, BUTTON_SIZE) / 2 + pts(ctx, TOOLBAR_SIDE));

		for (int i = 0; i < TOOLS; i++) {
			if (abs(at.x - a.x1 - tool_centre(ctx, i).x) <= half) {
				tool_pressed(ctx, i);
				return;
			}
		}
		return;
	}
	ctx->state->has ^= KEY_HIDDEN;
	lv_obj_invalidate(ctx->area);
}

/* Redrawn as time goes by, as often as the scale's update interval */
static void tg_tick(lv_timer_t *timer)
{
	lv_obj_invalidate(lv_timer_get_user_data(timer));
}

static lv_timer_t *timer;
static lv_obj_t *timer_area;

static void redraw_every(const struct dashio_display_widget_ctx *ctx)
{
	uint32_t ms = scales[scale_of(&ctx->control->params.time_graph)].update_s * MSEC_PER_SEC;

	if (timer != NULL && timer_area == ctx->area) {
		lv_timer_set_period(timer, ms);
	}
}

static void tg_deleted(lv_event_t *e)
{
	lv_obj_t *area = lv_event_get_target(e);

	if (timer != NULL && timer_area == area) {
		lv_timer_delete(timer);
		timer = NULL;
		timer_area = NULL;
	}
}

static void tg_create(const struct dashio_display_widget_ctx *ctx)
{
	const struct dashio_display_time_graph *p = &ctx->control->params.time_graph;
	struct dashio_graph_setup s = tg_setup(p, NULL);
	struct dashio_graph_geom g = dashio_graph_geom(ctx, &s, graph_height(ctx));
	lv_obj_t *area = ctx->area;

	lv_obj_add_event_cb(area, tg_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	lv_obj_add_event_cb(area, tg_pressed, LV_EVENT_PRESSED, (void *)ctx);
	lv_obj_add_event_cb(area, tg_pressing, LV_EVENT_PRESSING, (void *)ctx);
	lv_obj_add_event_cb(area, tg_clicked, LV_EVENT_CLICKED, (void *)ctx);
	lv_obj_add_event_cb(area, tg_deleted, LV_EVENT_DELETE, NULL);
	dashio_lv_set_clickable(area, true);
	dashio_graph_titles_create(ctx, &s, &g);

	/* One timer, for the Time Graph shown last: a view rarely has two */
	if (timer != NULL) {
		lv_timer_delete(timer);
	}
	timer = lv_timer_create(tg_tick, scales[scale_of(p)].update_s * MSEC_PER_SEC, area);
	timer_area = area;
}

static void tg_update(const struct dashio_display_widget_ctx *ctx,
		      const struct dashio_display_msg *msg)
{
	ARG_UNUSED(msg);
	lv_obj_invalidate(ctx->area); // Drawn from the kept points
}

DASHIO_DISPLAY_WIDGET_DEFINE(time_graph, DASHIO_CONTROL_TIME_GRAPH, tg_create, tg_update);
