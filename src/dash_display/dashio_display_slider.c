/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Slider: "\t<id>\tSLDR\t<control>\t<value>\n" for the knob, "\t<id>\tBAR\t<control>\t<value>
 * [\t<value>]\n" for its bar, or two bars side by side; a bar that follows the slider (BarMode
 * FOLLOW) shows the knob's value instead. Drawn as the app's KBGraphs SliderMeter: upright, or
 * across when wider than high; the bar solid or in segments, red past the red value; ticks down
 * both sides and the knob, an outlined bar across, over it. A disabled slider is its bar alone.
 *
 * Tapped or dragged, the knob goes to the finger, and its value is sent when it's let go; with keys
 * or an encoder, a step of 5% is sent at each.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_number.h"
#include "dashio_display_shared.h"

#define SLIDER_KNOB_LEN  22.0f // Points: the knob's length along the slider
#define SLIDER_KNOB_LINE 2.0f  // ...its outline
#define SLIDER_KNOB_R    6.0f  // ...and corners
#define SLIDER_KNOB_OPA  51    // Its fill, at 0.2
#define SLIDER_BAR_WIDTH 0.8f  // The bar, of the slider's width
#define SLIDER_TWO_GAP   1.0f  // Points between two bars
#define SLIDER_SEG_SPACE 2.0f  // Points between segments
#define SLIDER_SEG_R     2.0f
#define SLIDER_TICK_LEN  6.0f // Points

#define SLIDER_KNOB   0
#define SLIDER_BAR1   1
#define SLIDER_BAR2   2
#define SLIDER_BAR_NA BIT(7) // In has: the bar's last message was NA

static bool slider_across(const struct dashio_display_widget_ctx *ctx)
{
	return ctx->width > ctx->height;
}

/* One bar in r, filled to percent, red past red_percent: solid, or in segments */
static void slider_bar_draw(lv_layer_t *layer, const lv_area_t *r, bool across, float percent,
			    float red_percent, int segments, float pt, lv_color_t color,
			    lv_opa_t opa)
{
	lv_color_t red = lv_palette_main(LV_PALETTE_RED);
	int32_t len = across ? lv_area_get_width(r) : lv_area_get_height(r);
	float pos = CLAMP(percent, 0.0f, 100.0f) * len / 100;
	float red_pos = red_percent * len / 100;

	if (segments <= 1) {
		int32_t to = (int32_t)lroundf(MIN(pos, red_pos));
		int32_t end = (int32_t)lroundf(pos);
		lv_area_t part = *r;

		if (across) {
			part.x2 = r->x1 + to - 1;
			dashio_draw_rect(layer, &part, 0, 0, color, opa);
			part.x1 = r->x1 + to;
			part.x2 = r->x1 + end - 1;
		} else {
			part.y1 = r->y2 + 1 - to;
			dashio_draw_rect(layer, &part, 0, 0, color, opa);
			part.y2 = r->y2 - to;
			part.y1 = r->y2 + 1 - end;
		}
		if (end > to) {
			dashio_draw_rect(layer, &part, 0, 0, red, opa);
		}
		return;
	}
	/* The app's count of lit segments, in its integer arithmetic */
	int lit = abs(segments * ((int)lroundf(percent) + 50 / segments) / 100);
	float seg = (float)len / segments;
	float space = SLIDER_SEG_SPACE * pt;
	int32_t radius = (int32_t)lroundf(SLIDER_SEG_R * pt);

	for (int i = 0; i < MIN(lit, segments); i++) {
		float near = i * seg + space; // From the bar's start: the bottom, or the left
		float far = near + seg - space;
		bool is_red = (near + far) / 2 > red_pos;
		lv_area_t part = *r;

		if (across) {
			part.x1 = r->x1 + (int32_t)lroundf(near);
			part.x2 = r->x1 + (int32_t)lroundf(far) - 1;
		} else {
			part.y2 = r->y2 - (int32_t)lroundf(near - space) - (int32_t)lroundf(space);
			part.y1 = part.y2 - (int32_t)lroundf(seg - space) + 1;
		}
		dashio_draw_rect(layer, &part, radius, 0, is_red ? red : color, opa);
	}
}

/* Where a slider across shows its minimum (at the left) or maximum: the area's whole height */
static lv_area_t slider_end_label(const lv_area_t *a, const char *text, const lv_font_t *font,
				  bool left)
{
	lv_point_t size;

	lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	return left ? dashio_draw_area(a->x1, a->y1, size.x + 1, lv_area_get_height(a))
		    : dashio_draw_area(a->x2 - size.x, a->y1, size.x + 1, lv_area_get_height(a));
}

static float slider_percent(const struct dashio_display_slider *p, double value)
{
	return dial_fraction(value, p->min, p->max) * 100.0f;
}

static void slider_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_slider *p = &ctx->control->params.slider;
	const struct dashio_display_widget_state *st = ctx->state;
	lv_layer_t *layer = lv_event_get_layer(e);
	float pt = ctx->pt;
	bool across = slider_across(ctx);
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);

	int32_t w = lv_area_get_width(&a);
	int32_t h = lv_area_get_height(&a);
	float knob_len = SLIDER_KNOB_LEN * pt;
	float gap = knob_len / 2; // The bar's ends are clear of the knob's
	float red_percent = (float)(int)CLAMP(slider_percent(p, p->red_value), 0.0f, 100.0f);
	lv_color_t knob = dashio_display_color(p->knob_color, ctx->color);
	lv_color_t grey = dashio_display_contrast(ctx->fill);

	/* The bar, or two */
	lv_area_t bar = a;

	if (across) {
		int32_t bh = (int32_t)(h * SLIDER_BAR_WIDTH);

		bar.x1 = a.x1 + (int32_t)gap;
		bar.x2 = a.x2 - (int32_t)gap;
		bar.y1 = a.y1 + (h - bh) / 2;
		bar.y2 = bar.y1 + bh - 1;
	} else {
		int32_t bw = (int32_t)(w * SLIDER_BAR_WIDTH);

		bar.y1 = a.y1 + (int32_t)gap;
		bar.y2 = a.y2 - (int32_t)gap;
		bar.x1 = a.x1 + (w - bw) / 2;
		bar.x2 = bar.x1 + bw - 1;
	}
	int segments = 0;

	if (p->segmented) {
		/* Two to a knob's length: along the bar upright, the frame's width across */
		segments = across ? (int)((w + 2 * BORDER_PT * pt) / knob_len) * 2
				  : (int)(h / knob_len) * 2;
	}
	int bar1 = p->bar_follows ? SLIDER_KNOB : SLIDER_BAR1;

	if (st->has & BIT(bar1)) {
		bool valid = p->bar_follows || !(st->has & SLIDER_BAR_NA);
		float red_at = valid ? red_percent : 100.0f;
		lv_color_t color = valid ? dashio_display_color(p->bar_color, ctx->color) : grey;
		lv_opa_t opa = valid ? LV_OPA_COVER : GREY_OPA;
		bool two = !p->bar_follows && (st->has & BIT(SLIDER_BAR2));

		if (two) {
			int32_t gap2 = (int32_t)lroundf(SLIDER_TWO_GAP * pt);
			lv_area_t b1 = bar;
			lv_area_t b2 = bar;

			if (across) {
				b1.y2 = bar.y1 + lv_area_get_height(&bar) / 2 - gap2 - 1;
				b2.y1 = bar.y2 + 1 - lv_area_get_height(&bar) / 2 + gap2;
			} else {
				b1.x2 = bar.x1 + lv_area_get_width(&bar) / 2 - gap2 - 1;
				b2.x1 = bar.x2 + 1 - lv_area_get_width(&bar) / 2 + gap2;
			}
			slider_bar_draw(layer, &b1, across, slider_percent(p, st->values[bar1]),
					red_at, segments, pt, color, opa);
			slider_bar_draw(layer, &b2, across,
					slider_percent(p, st->values[SLIDER_BAR2]), red_at,
					segments, pt, color, opa);
		} else {
			slider_bar_draw(layer, &bar, across, slider_percent(p, st->values[bar1]),
					red_at, segments, pt, color, opa);
		}
	}
	if (!p->enabled) {
		return; // The bar alone
	}

	/* Ticks down both sides, in the knob's colour */
	int32_t tick = (int32_t)lroundf(SLIDER_TICK_LEN * pt);
	int32_t along = across ? w : h;
	int ticks = (int)(along / gap) / 4;
	lv_draw_line_dsc_t line;

	lv_draw_line_dsc_init(&line);
	line.color = knob;
	line.width = 1;
	for (int i = 0; ticks > 0 && i <= ticks; i++) {
		int32_t at = (int32_t)lroundf((along - gap * 2) * i / ticks + gap);

		if (across) {
			line.p1 = (lv_point_precise_t){a.x1 + at, a.y1};
			line.p2 = (lv_point_precise_t){a.x1 + at, a.y1 + tick};
			lv_draw_line(layer, &line);
			line.p1 = (lv_point_precise_t){a.x1 + at, a.y2 + 1 - tick};
			line.p2 = (lv_point_precise_t){a.x1 + at, a.y2 + 1};
		} else {
			line.p1 = (lv_point_precise_t){a.x1, a.y1 + at};
			line.p2 = (lv_point_precise_t){a.x1 + tick, a.y1 + at};
			lv_draw_line(layer, &line);
			line.p1 = (lv_point_precise_t){a.x2 + 1 - tick, a.y1 + at};
			line.p2 = (lv_point_precise_t){a.x2 + 1, a.y1 + at};
		}
		lv_draw_line(layer, &line);
	}

	/* The minimum and maximum, at the ends: the maximum at the top, or the right */
	if (p->show_min_max) {
		const lv_font_t *small = dashio_display_font_size((int32_t)(gap - pt));
		char text[24];
		lv_area_t at;

		/*
		 * Across, the app turns them to read down the ends; LVGL's renderer doesn't turn
		 * text this small cleanly, so they're level at the ends, as far in as they need
		 */
		dashio_display_number(text, sizeof(text), p->max, 4);
		at = across ? slider_end_label(&a, text, small, false)
			    : dashio_draw_area(a.x1, a.y1, w, (int32_t)gap);
		dashio_draw_text(layer, &at, text, small, knob, DIAL_FADE_OPA,
				 LV_TEXT_ALIGN_CENTER);
		dashio_display_number(text, sizeof(text), p->min, 4);
		at = across ? slider_end_label(&a, text, small, true)
			    : dashio_draw_area(a.x1, a.y2 + 1 - (int32_t)gap, w, (int32_t)gap);
		dashio_draw_text(layer, &at, text, small, knob, DIAL_FADE_OPA,
				 LV_TEXT_ALIGN_CENTER);
	}

	/* The knob: where the slider is, greyed until the device has said */
	bool has_knob = st->has & BIT(SLIDER_KNOB);
	float f = has_knob ? CLAMP(slider_percent(p, st->values[SLIDER_KNOB]), 0.0f, 100.0f) / 100
			   : 0.0f;
	lv_color_t kc = has_knob ? knob : grey;
	int32_t kl = (int32_t)lroundf(knob_len);
	int32_t r = (int32_t)lroundf(SLIDER_KNOB_R * pt);
	lv_area_t k;

	if (across) {
		int32_t centre = a.x1 + (int32_t)lroundf((w - knob_len) * f + gap);

		k = dashio_draw_area(centre - kl / 2, a.y1, kl, h);
	} else {
		int32_t centre = a.y1 + (int32_t)lroundf((h - knob_len) * (1 - f) + gap);

		k = dashio_draw_area(a.x1, centre - kl / 2, w, kl);
	}
	dashio_draw_rect(layer, &k, r, 0, kc, SLIDER_KNOB_OPA);
	dashio_draw_rect(layer, &k, r, MAX((int32_t)lroundf(SLIDER_KNOB_LINE * pt), 1), kc,
			 LV_OPA_COVER);
	line.color = kc;
	if (across) {
		int32_t x = (k.x1 + k.x2 + 1) / 2;

		line.p1 = (lv_point_precise_t){x, k.y1 + r};
		line.p2 = (lv_point_precise_t){x, k.y2 + 1 - r};
	} else {
		int32_t y = (k.y1 + k.y2 + 1) / 2;

		line.p1 = (lv_point_precise_t){k.x1 + r, y};
		line.p2 = (lv_point_precise_t){k.x2 + 1 - r, y};
	}
	lv_draw_line(layer, &line);
}

/* The slider moved to value, by the user: shown, and its bar with it if it follows */
static void slider_set(const struct dashio_display_widget_ctx *ctx, double value)
{
	const struct dashio_display_slider *p = &ctx->control->params.slider;

	ctx->state->values[SLIDER_KNOB] = CLAMP(value, (double)p->min, (double)p->max);
	ctx->state->has |= BIT(SLIDER_KNOB);
	lv_obj_invalidate(ctx->area);
}

static void slider_send(const struct dashio_display_widget_ctx *ctx)
{
	(void)dashio_display_send_float("SLDR", ctx->control,
					(float)ctx->state->values[SLIDER_KNOB]);
}

/* Touched or dragged: the knob goes to the finger */
static void slider_pressing(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_slider *p = &ctx->control->params.slider;
	float gap = SLIDER_KNOB_LEN * ctx->pt / 2;
	lv_point_t at;
	lv_area_t a;
	float f;

	lv_indev_get_point(lv_indev_active(), &at);
	lv_obj_get_coords(ctx->area, &a);
	if (slider_across(ctx)) {
		f = (at.x - a.x1 - gap) / (lv_area_get_width(&a) - 2 * gap);
	} else {
		f = 1.0f - (at.y - a.y1 - gap) / (lv_area_get_height(&a) - 2 * gap);
	}
	slider_set(ctx, (double)(p->min + CLAMP(f, 0.0f, 1.0f) * (p->max - p->min)));
}

static void slider_released(lv_event_t *e)
{
	slider_send(dashio_display_event_ctx(e));
}

/* Set with keys or an encoder: a step of 5%, sent at each */
static void slider_key(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_slider *p = &ctx->control->params.slider;
	double step = (double)(p->max - p->min) * KEY_STEP;
	double from = (ctx->state->has & BIT(SLIDER_KNOB)) ? ctx->state->values[SLIDER_KNOB]
							   : (double)p->min;

	switch (lv_event_get_key(e)) {
	case LV_KEY_RIGHT:
	case LV_KEY_UP:
		slider_set(ctx, from + step);
		break;
	case LV_KEY_LEFT:
	case LV_KEY_DOWN:
		slider_set(ctx, from - step);
		break;
	default:
		return;
	}
	slider_send(ctx);
}

static void slider_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_t *area = ctx->area;

	lv_obj_add_event_cb(area, slider_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	if (!ctx->control->params.slider.enabled) {
		return;
	}
	lv_obj_add_event_cb(area, slider_pressing, LV_EVENT_PRESSING, (void *)ctx);
	lv_obj_add_event_cb(area, slider_released, LV_EVENT_RELEASED, (void *)ctx);
	lv_obj_add_event_cb(area, slider_key, LV_EVENT_KEY, (void *)ctx);
	dashio_lv_set_clickable(area, true);
	join_group(area);
	dashio_display_focus_style(area);
}

static void slider_update(const struct dashio_display_widget_ctx *ctx,
			  const struct dashio_display_msg *msg)
{
	struct dashio_display_widget_state *st = ctx->state;
	double value;

	if (msg->num_fields < 2) {
		return;
	}
	if (msg->type == DASHIO_CONTROL_BAR) {
		if (dashio_display_parse_double(msg->fields[1], &value)) {
			st->values[SLIDER_BAR1] = value;
			st->has = (st->has | BIT(SLIDER_BAR1)) & ~SLIDER_BAR_NA;
			st->has &= ~BIT(SLIDER_BAR2);
			if (msg->num_fields >= 3 &&
			    dashio_display_parse_double(msg->fields[2], &value)) {
				st->values[SLIDER_BAR2] = value;
				st->has |= BIT(SLIDER_BAR2);
			}
		} else {
			st->has |= SLIDER_BAR_NA; // The last bars, greyed out
		}
	} else if (!held(ctx->area) && dashio_display_parse_double(msg->fields[1], &value)) {
		st->values[SLIDER_KNOB] = value;
		st->has |= BIT(SLIDER_KNOB);
	}
	lv_obj_invalidate(ctx->area);
}

DASHIO_DISPLAY_WIDGET_DEFINE(slider, DASHIO_CONTROL_SLIDER, slider_create, slider_update);
