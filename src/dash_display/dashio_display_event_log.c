/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Event Log: "\t<id>\tLOG\t<control>\t<time>\t<colour>\t<line>...\n", an event at an ISO 8601 time
 * (empty before the clock is set) in a colour. Drawn as the app's EventLogDisplay: its newest
 * event filling the control in the event's colour, its corners rounded but for those by the
 * title, its text in black or white to stand out: "Time: <when>", "Device: <name>", then its
 * lines, from the top left, cut off at the bottom; or "No Events", centred, in the control colour.
 * A tap opens every event kept in the app's Events pop-up (dashio_display_view.c), each a card
 * in its colour, the newest at the bottom.
 *
 * The events are kept apart from the other controls' messages (dashio_display_event_log_store()),
 * oldest first, so the log shows them all when its view comes round. It shows the events the
 * device sends while the screen runs.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <zephyr/sys/clock.h>
#include <zephyr/sys/util.h>

#include <dashio.h>
#include <dashio_internals.h>

#include "dashio_display_draw.h"
#include "dashio_display_shared.h"
#include "dashio_display_text.h"

/* EventLogDisplay's sizes, in points */
#define CORNER_RADIUS 4.0f // The view's CORNER_RADIUS less BORDER_WIDTH
#define TEXT_TOP      8.0f // UITextView's text container inset
#define TEXT_SIDE     5.0f // ...and its line fragment padding
#define MAX_FONT_DIV  5.0f // MAX_FONT_SCALE: the font at most a fifth of the height
#define MIN_FONT      8.0f
#define NAME_SIZE     64

/* Keeping the events */

void dashio_display_event_log_store(const struct dashio_display_control *c,
				    const struct dashio_display_msg *msg)
{
	struct dashio_display_events *log = c->params.event_log;
	struct dashio_display_event ev = {0};
	struct timespec now;
	size_t used = 0;

	if (msg->type != DASHIO_CONTROL_LOG || msg->num_fields < 3 || log == NULL) {
		return;
	}
	if (!dashio_display_text_epoch(msg->fields[1], &ev.time)) {
		/* No time (the device's clock isn't set): when it came, if the screen knows */
		if (msg->fields[1][0] != '\0') {
			return; // Not an event: a reply from the device's store, say
		}
		if (sys_clock_gettime(SYS_CLOCK_REALTIME, &now) == 0 &&
		    now.tv_sec >= DASHIO_VALID_TIME) {
			ev.time = now.tv_sec;
		}
	}
	ev.color = lv_color_to_u32(dashio_display_msg_color(msg->fields[2], lv_color_white())) &
		   0xFFFFFF;
	/* Its lines: the fields left, the last holding any past the decoder's most, tabs and all */
	for (size_t f = 3; f < msg->num_fields; f++) {
		for (const char *s = msg->fields[f];;) {
			size_t len = strcspn(s, "\t");
			size_t room = sizeof(ev.text) - used;

			if (room > 1) {
				int n = snprintf(&ev.text[used], room, "%.*s\n", (int)len, s);

				used = MIN(used + (size_t)n, sizeof(ev.text) - 1);
			}
			if (s[len] != '\t') {
				break;
			}
			s += len + 1;
		}
	}
	/* The same event again (a STATUS reply, say) isn't another */
	for (uint16_t i = 0; i < log->count; i++) {
		const struct dashio_display_event *had = &log->events[i];

		if (had->time == ev.time && had->color == ev.color &&
		    strcmp(had->text, ev.text) == 0) {
			return;
		}
	}
	if (log->count == DASHIO_DISPLAY_EVENT_LOG_EVENTS) {
		memmove(&log->events[0], &log->events[1],
			(log->count - 1) * sizeof(log->events[0]));
		log->count--;
	}
	/* In time order, as the app sorts them */
	uint16_t at = log->count;

	while (at > 0 && log->events[at - 1].time > ev.time) {
		at--;
	}
	memmove(&log->events[at + 1], &log->events[at], (log->count - at) * sizeof(ev));
	log->events[at] = ev;
	log->count++;
}

/* An event's card */

/* One line, wrapped at a's width, from y; returns how high it is */
static int32_t line_draw(lv_layer_t *layer, const lv_area_t *a, int32_t y, const char *text,
			 const lv_font_t *font, lv_color_t color)
{
	int32_t w = lv_area_get_width(a);
	int32_t h = (text[0] != '\0') ? dashio_draw_text_height(text, font, w)
				      : lv_font_get_line_height(font);

	if (layer != NULL && y <= a->y2) {
		lv_area_t at = {.x1 = a->x1, .x2 = a->x2, .y1 = y, .y2 = MIN(y + h - 1, a->y2)};

		dashio_draw_text_wrapped(layer, &at, text, font, color, LV_OPA_COVER);
	}
	return h;
}

int32_t dashio_display_event_draw(lv_layer_t *layer, const lv_area_t *a,
				  const struct dashio_display_event *ev, const lv_font_t *font,
				  const lv_font_t *body, lv_color_t color)
{
	char line[DASHIO_DISPLAY_EVENT_LOG_TEXT + 16];
	char name[NAME_SIZE];
	int32_t y = a->y1;
	bool first = true;

	if (ev->time != 0) {
		char when[48];

		dashio_display_text_nice_time(when, sizeof(when), ev->time,
					      CONFIG_DASHIO_DISPLAY_UTC_OFFSET, true);
		snprintf(line, sizeof(line), "Time: %s", when);
	} else {
		snprintf(line, sizeof(line), "Time:");
	}
	y += line_draw(layer, a, y, line, font, color);
	if (dashio_device_name(name, sizeof(name)) >= 0 && name[0] != '\0') {
		snprintf(line, sizeof(line), "Device: %s", name);
		y += line_draw(layer, a, y, line, font, color);
	}
	for (const char *s = ev->text; *s != '\0';) {
		size_t len = strcspn(s, "\n");

		snprintf(line, sizeof(line), "%.*s", (int)len, s);
		y += line_draw(layer, a, y, line, first ? font : body, color);
		first = false;
		s += len + (s[len] == '\n');
	}
	return y - a->y1;
}

/* Drawing in the view */

static int32_t font_size(const struct dashio_display_widget_ctx *ctx)
{
	float size = (float)ctx->view->ctrl_title_font_size;

	size = MIN(size, (float)ctx->height / ctx->pt / MAX_FONT_DIV);
	return (int32_t)lroundf(MAX(size, MIN_FONT) * ctx->pt);
}

static void log_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_events *log = ctx->control->params.event_log;
	lv_layer_t *layer = lv_event_get_layer(e);
	const lv_font_t *font = dashio_display_font_size(font_size(ctx));
	int32_t top = (int32_t)lroundf(TEXT_TOP * ctx->pt);
	int32_t side = (int32_t)lroundf(TEXT_SIDE * ctx->pt);
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);

	lv_area_t text = {.x1 = a.x1 + side, .x2 = a.x2 - side, .y1 = a.y1 + top, .y2 = a.y2};

	if (log->count == 0) {
		text.y2 = text.y1 + lv_font_get_line_height(font) - 1;
		dashio_draw_text(layer, &text, "No Events", font, ctx->color, LV_OPA_COVER,
				 LV_TEXT_ALIGN_CENTER);
		return;
	}

	const struct dashio_display_event *ev = &log->events[log->count - 1];
	lv_color_t color = lv_color_hex(ev->color);
	int32_t radius = (int32_t)lroundf(CORNER_RADIUS * ctx->pt);

	/* Its corners rounded, but for those against the title */
	dashio_draw_rect(layer, &a, radius, 0, color, LV_OPA_COVER);
	if (ctx->title_h > 0) {
		lv_area_t square = a;

		if (ctx->control->title_pos == DASHIO_DISPLAY_TITLE_BOTTOM) {
			square.y1 = (a.y1 + a.y2) / 2;
		} else {
			square.y2 = (a.y1 + a.y2) / 2;
		}
		dashio_draw_rect(layer, &square, 0, 0, color, LV_OPA_COVER);
	}
	(void)dashio_display_event_draw(layer, &text, ev, font, font,
					dashio_display_contrast(color));
}

static void log_clicked(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);

	dashio_display_event_list(ctx->control);
}

static void log_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_add_event_cb(ctx->area, log_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	lv_obj_add_event_cb(ctx->area, log_clicked, LV_EVENT_CLICKED, (void *)ctx);
	dashio_lv_set_clickable(ctx->area, true);
	join_group(ctx->area);
	dashio_display_focus_style(ctx->area);
}

static void log_update(const struct dashio_display_widget_ctx *ctx,
		       const struct dashio_display_msg *msg)
{
	ARG_UNUSED(msg);
	lv_obj_invalidate(ctx->area); // Drawn from the kept events
}

DASHIO_DISPLAY_WIDGET_DEFINE(event_log, DASHIO_CONTROL_LOG, log_create, log_update);
