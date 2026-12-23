/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Knob: "\t<id>\tKNOB\t<control>\t<value>\n" for the knob, "\t<id>\tKBDL\t<control>\t<value>\n"
 * for its dial (unless the dial follows the knob). Drawn as the app's KBGraphs Knob: a faint disc,
 * the dial round its edge filled from the start (Normal, red past the red value) or from the top
 * (Pan), and the knob in the middle with a tick pointing at its value. No number.
 *
 * Dragged, it turns as the app's does: by the drag's right and up, 1/130 of the range a point.
 * The value is sent when it's let go; with keys or an encoder, at each step.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_number.h"
#include "dashio_display_shared.h"

#define KNOB_SPACE      0.92f // Of the area's square the knob takes
#define KNOB_MIN_A      135.0f
#define KNOB_CENTRE_A   270.0f
#define KNOB_MAX_A      405.0f
#define KNOB_RING       0.21f        // The dial's ring, of the size
#define KNOB_DIAL_WIDTH 0.7f         // The dial, of the ring
#define KNOB_DIAMETER   0.6f         // The knob, of the size
#define KNOB_DISC_OPA   38           // The disc: the control colour at 0.15
#define KNOB_LABEL_DROP 0.07f        // The minimum and maximum below the ends, of the size
#define KNOB_LABEL_PAD  12.0f        // Points off the labels' width
#define KNOB_SPEED      (1.0f / 130) // Of the range, a point dragged

#define KNOB_VALUE 0
#define KNOB_DIAL  1

static float knob_angle(const struct dashio_display_knob *p, double value)
{
	return CLAMP(KNOB_MIN_A + dial_fraction(value, p->min, p->max) * (KNOB_MAX_A - KNOB_MIN_A),
		     KNOB_MIN_A, KNOB_MAX_A);
}

/* Drawn in its round area, squashed onto the screen: see knob_draw() */
static void knob_draw_round(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_knob *p = &ctx->control->params.knob;
	const struct dashio_display_widget_state *st = ctx->state;
	lv_layer_t *layer = lv_event_get_layer(e);
	float pt = ctx->pt;
	lv_area_t a;

	lv_area_t real;

	lv_obj_get_coords(ctx->area, &real);
	dashio_draw_round_area(&real, &a);

	float size = MIN(lv_area_get_width(&a), lv_area_get_height(&a)) * KNOB_SPACE;
	int32_t cx = a.x1 + lv_area_get_width(&a) / 2;
	int32_t cy = a.y1 + lv_area_get_height(&a) / 2;
	float ring = size * KNOB_RING;
	float inner = size / 2 * (1.0f - KNOB_RING);
	int32_t lw = MAX((int32_t)lroundf(((size / pt > 150.0f) ? 2.0f : 1.0f) * pt), 1);
	float red_a = KNOB_MIN_A +
		      dial_fraction(p->red_value, p->min, p->max) * (KNOB_MAX_A - KNOB_MIN_A);
	lv_color_t grey = dashio_display_contrast(ctx->fill);
	lv_color_t red = lv_palette_main(LV_PALETTE_RED);

	/* The disc, and the ticks at the ends (and the top for Pan, or the red zone) */
	dashio_draw_dot(layer, cx, cy, size / 2, ctx->color, KNOB_DISC_OPA);
	dashio_draw_spoke(layer, cx, cy, inner, size / 2, KNOB_MIN_A, lw, ctx->color, false);
	if (p->pan) {
		dashio_draw_spoke(layer, cx, cy, inner, size / 2, KNOB_CENTRE_A, lw, ctx->color,
				  false);
	} else if (red_a < KNOB_MAX_A) {
		dashio_draw_arc(layer, cx, cy, inner, lw, red_a, KNOB_MAX_A, red, LV_OPA_COVER,
				false);
		dashio_draw_spoke(layer, cx, cy, inner, size / 2, red_a, lw, red, false);
	}
	/* Red too after a red zone, as the app's is */
	dashio_draw_spoke(layer, cx, cy, inner, size / 2, KNOB_MAX_A, lw,
			  (!p->pan && red_a < KNOB_MAX_A) ? red : ctx->color, false);

	/* The dial: the knob's value or its own */
	int dial = p->dial_follows ? KNOB_VALUE : KNOB_DIAL;

	if (st->has & BIT(dial)) {
		float at = knob_angle(p, st->values[dial]);
		float r = (size - ring) / 2;
		int32_t w = (int32_t)(ring * KNOB_DIAL_WIDTH);
		bool grey_dial = st->na;
		lv_color_t color =
			grey_dial ? grey : dashio_display_color(p->dial_color, ctx->color);
		lv_opa_t opa = grey_dial ? GREY_OPA : LV_OPA_COVER;

		if (p->pan) {
			dashio_draw_arc(layer, cx, cy, r, w, MIN(at, KNOB_CENTRE_A),
					MAX(at, KNOB_CENTRE_A), color, opa, false);
		} else {
			dashio_draw_arc(layer, cx, cy, r, w, KNOB_MIN_A, MIN(at, red_a), color, opa,
					false);
			if (at > red_a) {
				dashio_draw_arc(layer, cx, cy, r, w, red_a, at,
						grey_dial ? grey : red, opa, false);
			}
		}
	}

	/* The minimum and maximum (L and R for Pan), below the ends, with ticks down to them */
	if (p->show_min_max) {
		lv_point_t mn = dashio_draw_polar(cx, cy, size / 2, KNOB_MIN_A);
		lv_point_t mx = dashio_draw_polar(cx, cy, size / 2, KNOB_MAX_A);
		float tick = size * KNOB_LABEL_DROP / 2;
		float sh = SMALL_FONT * pt;
		float lw_label = size / 2 - KNOB_LABEL_PAD * pt;
		const lv_font_t *small = dashio_display_font_size((int32_t)sh);
		char text[24];

		dashio_draw_spoke(layer, mn.x, mn.y, 0, tick, 90.0f, lw, ctx->color, false);
		dashio_draw_spoke(layer, mx.x, mx.y, 0, tick, 90.0f, lw, ctx->color, false);
		if (p->pan) {
			strcpy(text, "L");
		} else {
			dashio_display_number(text, sizeof(text), p->min, 4);
		}
		dial_label(layer, mn.x, mn.y + sh / 2 + size * KNOB_LABEL_DROP, lw_label, sh, text,
			   small, ctx->color, DIAL_FADE_OPA, LV_TEXT_ALIGN_CENTER);
		if (p->pan) {
			strcpy(text, "R");
		} else {
			dashio_display_number(text, sizeof(text), p->max, 4);
		}
		dial_label(layer, mx.x, mx.y + sh / 2 + size * KNOB_LABEL_DROP, lw_label, sh, text,
			   small, ctx->color, DIAL_FADE_OPA, LV_TEXT_ALIGN_CENTER);
	}

	/* The knob: filled, outlined, a tick at its value */
	float d = size * KNOB_DIAMETER;
	float klw = ((d / pt < 60.0f) ? 2.0f : 3.0f) * pt;
	float tick_w = klw * 1.5f;
	bool has_knob = st->has & BIT(KNOB_VALUE);
	float at = has_knob ? knob_angle(p, st->values[KNOB_VALUE]) : KNOB_MIN_A;

	dashio_draw_dot(layer, cx, cy, (d - tick_w) / 2,
			has_knob ? dashio_display_color(p->knob_color, ctx->color) : grey,
			has_knob ? LV_OPA_COVER : GREY_OPA);
	dashio_draw_arc(layer, cx, cy, (d - tick_w) / 2, MAX((int32_t)lroundf(klw), 1), 0, 360,
			ctx->color, LV_OPA_COVER, false);
	dashio_draw_spoke(layer, cx, cy, d / 4, d / 2 - tick_w, at,
			  MAX((int32_t)lroundf(tick_w), 1), ctx->color, true);
}

static void knob_draw(lv_event_t *e)
{
	knob_draw_round(e);
	dashio_draw_unsquash();
}

/* The knob's value moved to value: shown, and the dial with it if it follows */
static void knob_set(const struct dashio_display_widget_ctx *ctx, double value)
{
	const struct dashio_display_knob *p = &ctx->control->params.knob;

	ctx->state->values[KNOB_VALUE] = CLAMP(value, (double)p->min, (double)p->max);
	ctx->state->has |= BIT(KNOB_VALUE);
	ctx->state->na = false;
	lv_obj_invalidate(ctx->area);
}

static void knob_send(const struct dashio_display_widget_ctx *ctx)
{
	(void)dashio_display_send_float("KNOB", ctx->control,
					(float)ctx->state->values[KNOB_VALUE]);
}

/* Dragged: right and up turn it up */
static void knob_pressing(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_knob *p = &ctx->control->params.knob;
	lv_point_t moved;

	lv_indev_get_vect(lv_indev_active(), &moved);
	if (moved.x == 0 && moved.y == 0) {
		return;
	}
	double from = (ctx->state->has & BIT(KNOB_VALUE)) ? ctx->state->values[KNOB_VALUE]
							  : (double)p->min;
	float points = (moved.x - moved.y) / 2.0f / ctx->pt;

	knob_set(ctx, from + (double)(points * (p->max - p->min) * KNOB_SPEED));
}

static void knob_released(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);

	if (ctx->state->has & BIT(KNOB_VALUE)) {
		knob_send(ctx);
	}
}

/* Set with keys or an encoder: a step of 5%, sent at each */
static void knob_key(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_knob *p = &ctx->control->params.knob;
	double step = (double)(p->max - p->min) * KEY_STEP;
	double from = (ctx->state->has & BIT(KNOB_VALUE)) ? ctx->state->values[KNOB_VALUE]
							  : (double)p->min;

	switch (lv_event_get_key(e)) {
	case LV_KEY_RIGHT:
	case LV_KEY_UP:
		knob_set(ctx, from + step);
		break;
	case LV_KEY_LEFT:
	case LV_KEY_DOWN:
		knob_set(ctx, from - step);
		break;
	default:
		return;
	}
	knob_send(ctx);
}

static void knob_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_t *area = ctx->area;

	lv_obj_add_event_cb(area, knob_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	lv_obj_add_event_cb(area, knob_pressing, LV_EVENT_PRESSING, (void *)ctx);
	lv_obj_add_event_cb(area, knob_released, LV_EVENT_RELEASED, (void *)ctx);
	lv_obj_add_event_cb(area, knob_key, LV_EVENT_KEY, (void *)ctx);
	dashio_lv_set_clickable(area, true);
	join_group(area);
	dashio_display_focus_style(area);
}

static void knob_update(const struct dashio_display_widget_ctx *ctx,
			const struct dashio_display_msg *msg)
{
	int which = (msg->type == DASHIO_CONTROL_KNOB_DIAL) ? KNOB_DIAL : KNOB_VALUE;
	double value;

	if (msg->num_fields < 2) {
		return;
	}
	if (which == KNOB_VALUE && held(ctx->area)) {
		return; // Being turned: the device's values wait until it's let go
	}
	if (dashio_display_parse_double(msg->fields[1], &value)) {
		ctx->state->values[which] = value;
		ctx->state->has |= BIT(which);
		ctx->state->na = false;
	} else {
		ctx->state->na = true;
	}
	lv_obj_invalidate(ctx->area);
}

DASHIO_DISPLAY_WIDGET_DEFINE(knob, DASHIO_CONTROL_KNOB, knob_create, knob_update);
