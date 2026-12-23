/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Dial: "\t<id>\tDIAL\t<control>\t<value>\n", "nan" or "NA" for no value. Drawn as the app's
 * KBGraphs Dial: its three styles, the number left, right, centred or off, and the minimum and
 * maximum, with the app's angles and proportions. Pie and Pie Inverted: an outlined arc, a wedge
 * filled to the value (red past the red value), a pointer with an arrowhead and a dot at the
 * centre. Bar: a thick arc with round ends, filled to the value in the pointer's colour. Red ticks
 * outside mark the red zone.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_number.h"
#include "dashio_display_shared.h"

#define DIAL_SPACE      0.97f // Of the area's square the dial takes
#define DIAL_SIZE       0.9f  // The radius, of half the square
#define DIAL_SIZE_BAR_C 0.95f // ...for a Bar with the number in the centre
#define DIAL_DOT        (1.0f / 20)
#define DIAL_ARROW      6.0f   // The arrowhead is the radius over this
#define DIAL_RED_TICK   1.125f // The red ticks reach this far out, of the radius
#define DIAL_BAR_WIDTH  8.0f   // A Bar's width is the radius over this
#define DIAL_TRACK_OPA  64     // A Bar's track: the fill colour at 0.25
#define DIAL_THIN_BELOW 150.0f // Points: a smaller dial's lines are 1 point, else 2
#define HALF_SPACE      4.0f   // KBGraphs' spaces and small font, in points
#define STD_SPACE       8.0f

/* Where the dial starts, how far it sweeps, and the sweep its red value is placed on */
struct dial_sweep {
	float min;
	float sweep;
	float red_sweep;
};

/* The app's angles, by style and where the number is */
static struct dial_sweep dial_sweep(uint8_t style, uint8_t number_pos)
{
	float rotate = (style == DASHIO_DISPLAY_DIAL_PIE_INVERTED) ? 180.0f : 0.0f;
	bool bar = style == DASHIO_DISPLAY_DIAL_BAR;

	switch (number_pos) {
	case DASHIO_DISPLAY_NUMBER_OFF:
		/* The app places a Bar's red value on the Pie's longer sweep here, as is */
		return bar ? (struct dial_sweep){155.0f, 230.0f, 270.0f}
			   : (struct dial_sweep){135.0f + rotate, 270.0f, 270.0f};
	case DASHIO_DISPLAY_NUMBER_LEFT:
		if (bar) {
			return (struct dial_sweep){180.0f, 230.0f, 230.0f};
		}
		return (style == DASHIO_DISPLAY_DIAL_PIE_INVERTED)
			       ? (struct dial_sweep){135.0f + rotate, 225.0f, 225.0f}
			       : (struct dial_sweep){180.0f, 225.0f, 225.0f};
	case DASHIO_DISPLAY_NUMBER_RIGHT:
		if (bar) {
			return (struct dial_sweep){130.0f, 230.0f, 230.0f};
		}
		return (style == DASHIO_DISPLAY_DIAL_PIE_INVERTED)
			       ? (struct dial_sweep){180.0f + rotate, 225.0f, 225.0f}
			       : (struct dial_sweep){135.0f, 225.0f, 225.0f};
	default: // Centre
		return bar ? (struct dial_sweep){155.0f, 230.0f, 230.0f}
			   : (struct dial_sweep){135.0f + rotate, 270.0f, 270.0f};
	}
}

/* How far down the square the dial's centre is, of half the square */
static float dial_centre(uint8_t style, bool centre)
{
	switch (style) {
	case DASHIO_DISPLAY_DIAL_PIE_INVERTED:
		return centre ? 0.98f : 0.96f;
	case DASHIO_DISPLAY_DIAL_BAR:
		return centre ? 1.15f : 1.05f;
	default:
		return centre ? 1.07f : 1.14f;
	}
}

/* Drawn in its round area, squashed onto the screen: see dial_draw() */
static void dial_draw_round(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_dial *p = &ctx->control->params.dial;
	const struct dashio_display_widget_state *st = ctx->state;
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t a;

	lv_area_t real;

	lv_obj_get_coords(ctx->area, &real);
	dashio_draw_round_area(&real, &a);

	bool bar = p->style == DASHIO_DISPLAY_DIAL_BAR;
	bool inverted = p->style == DASHIO_DISPLAY_DIAL_PIE_INVERTED;
	bool centre = p->number_pos == DASHIO_DISPLAY_NUMBER_CENTER;
	float pt = ctx->pt;
	float size = MIN(lv_area_get_width(&a), lv_area_get_height(&a)) * DIAL_SPACE;
	float ox = a.x1 + (lv_area_get_width(&a) - size) / 2;
	float oy = a.y1 + (lv_area_get_height(&a) - size) / 2;
	float r = size / 2 * ((bar && centre) ? DIAL_SIZE_BAR_C : DIAL_SIZE);
	int32_t lw = MAX((int32_t)lroundf(((size / pt < DIAL_THIN_BELOW) ? 1.0f : 2.0f) * pt), 1);
	int32_t cx = (int32_t)(ox + size / 2);
	int32_t cy = (int32_t)(oy + size / 2 * dial_centre(p->style, centre));
	float ind_r = r - lw / 2.0f;
	float bar_w = ind_r / DIAL_BAR_WIDTH;
	float arrow = r / DIAL_ARROW;
	struct dial_sweep sw = dial_sweep(p->style, p->number_pos);
	float min_a = sw.min;
	float max_a = sw.min + sw.sweep;
	float red_a = sw.min +
		      CLAMP(dial_fraction(p->red_value, p->min, p->max), 0.0f, 1.0f) * sw.red_sweep;
	lv_color_t grey = dashio_display_contrast(ctx->fill);
	lv_color_t pointer = dashio_display_color(p->pointer_color, ctx->color);
	lv_color_t fill = dashio_display_color(p->fill_color, ctx->color);
	lv_color_t red = lv_palette_main(LV_PALETTE_RED);

	/* The dial */
	if (bar) {
		dashio_draw_arc(layer, cx, cy, ind_r - bar_w / 2, (int32_t)bar_w, min_a, max_a,
				fill, DIAL_TRACK_OPA, true);
	} else {
		dashio_draw_arc(layer, cx, cy, r, lw, min_a, max_a, ctx->color, LV_OPA_COVER,
				false);
	}
	if (red_a < max_a) {
		float red_r = r + lw * 2;

		dashio_draw_spoke(layer, cx, cy, red_r, r * DIAL_RED_TICK, red_a, lw, red, false);
		dashio_draw_spoke(layer, cx, cy, red_r, r * DIAL_RED_TICK, max_a, lw, red, false);
		dashio_draw_arc(layer, cx, cy, red_r, lw, red_a, max_a, red, LV_OPA_COVER, false);
	}

	/* The value: none until the device sends one, then greyed out while it's NA */
	if (st->has & BIT(0)) {
		float at = min_a + dial_fraction(st->values[0], p->min, p->max) * (max_a - min_a);
		float to = CLAMP(at, min_a, max_a);
		float upto = MIN(to, red_a);
		lv_opa_t opa = st->na ? GREY_OPA : LV_OPA_COVER;

		if (bar) {
			float br = ind_r - bar_w / 2;

			if (!st->na && to > upto) {
				dashio_draw_arc(layer, cx, cy, br, (int32_t)bar_w, red_a, to, red,
						LV_OPA_COVER, true);
			}
			dashio_draw_arc(layer, cx, cy, br, (int32_t)bar_w, min_a,
					st->na ? to : upto, st->na ? grey : pointer, opa, true);
		} else {
			dashio_draw_wedge(layer, cx, cy, ind_r, min_a, upto, st->na ? grey : fill,
					  opa);
			if (to > upto) {
				dashio_draw_wedge(layer, cx, cy, ind_r, red_a, to,
						  st->na ? grey : red, opa);
			}
			dashio_draw_spoke(layer, cx, cy, 0, r, min_a, lw, ctx->color, false);
			dashio_draw_spoke(layer, cx, cy, 0, r - arrow / 2, to, lw,
					  st->na ? grey : pointer, true);
			dashio_draw_dot(layer, cx, cy, r * DIAL_DOT, ctx->color, LV_OPA_COVER);
			if (at >= min_a && at <= max_a) {
				/* The arrowhead, its tip at the dial */
				float base = r - lw - arrow;
				lv_point_t tip = dashio_draw_polar(cx, cy, r - lw, to);
				lv_point_t mid = dashio_draw_polar(cx, cy, base, to);
				lv_point_t side = dashio_draw_polar(0, 0, arrow / 2, to + 90.0f);

				dashio_draw_triangle(layer, tip,
						     (lv_point_t){mid.x + side.x, mid.y + side.y},
						     (lv_point_t){mid.x - side.x, mid.y - side.y},
						     st->na ? grey : pointer);
			}
		}
	} else if (!bar) {
		dashio_draw_spoke(layer, cx, cy, 0, r, min_a, lw, ctx->color, false);
		dashio_draw_dot(layer, cx, cy, r * DIAL_DOT, ctx->color, LV_OPA_COVER);
	}

	/* The minimum and maximum, faded, beside the dial's ends */
	if (p->show_min_max) {
		const lv_font_t *small = dashio_display_font_size((int32_t)(SMALL_FONT * pt));
		float sh = SMALL_FONT * pt;
		float half = HALF_SPACE * pt;
		float std = STD_SPACE * pt;
		lv_point_t mn = dashio_draw_polar(cx, cy, r, min_a);
		lv_point_t mx = dashio_draw_polar(cx, cy, r, max_a);
		float mnx = mn.x, mny = mn.y, mxx = mx.x, mxy = mx.y;
		lv_text_align_t mn_al = LV_TEXT_ALIGN_CENTER, mx_al = LV_TEXT_ALIGN_CENTER;
		char text[24];

		switch (p->number_pos) {
		case DASHIO_DISPLAY_NUMBER_LEFT:
			if (bar) {
				mn_al = LV_TEXT_ALIGN_LEFT;
				mnx += r / 2 + bar_w + half;
				mxx -= bar_w / 2 + half;
				mxy += sh;
			} else if (inverted) {
				mn_al = LV_TEXT_ALIGN_RIGHT;
				mnx -= r / 2 + half + arrow / 2;
				mxy -= sh / 2 + arrow / 2;
			} else {
				mny += sh / 2 + arrow / 2;
				mx_al = LV_TEXT_ALIGN_RIGHT;
				mxx -= r / 2 + half;
			}
			break;
		case DASHIO_DISPLAY_NUMBER_RIGHT:
			if (bar) {
				mnx += bar_w / 2 + half;
				mny += sh;
				mx_al = LV_TEXT_ALIGN_RIGHT;
				mxx -= r / 2 + bar_w + half;
			} else if (inverted) {
				mny -= sh / 2 + arrow / 2;
				mx_al = LV_TEXT_ALIGN_LEFT;
				mxx += r / 2 + half + arrow / 2;
			} else {
				mn_al = LV_TEXT_ALIGN_LEFT;
				mnx += r / 2 + half + arrow;
				mxy += sh / 2 + arrow / 2;
			}
			break;
		case DASHIO_DISPLAY_NUMBER_CENTER:
			if (bar) {
				mnx += bar_w / 2;
				mny += sh + bar_w / 2;
				mxx -= bar_w / 2;
				mxy += sh + bar_w / 2;
			} else if (inverted) {
				mn_al = LV_TEXT_ALIGN_LEFT;
				mnx += r / 2;
				mny -= sh;
				mx_al = LV_TEXT_ALIGN_RIGHT;
				mxx -= r / 2;
				mxy -= sh;
			} else {
				mn_al = LV_TEXT_ALIGN_RIGHT;
				mnx -= r / 2;
				mny += sh;
				mx_al = LV_TEXT_ALIGN_LEFT;
				mxx += r / 2;
				mxy += sh;
			}
			break;
		default: // Off
			if (bar) {
				mnx += bar_w / 2;
				mny += sh + bar_w / 2;
				mxx -= bar_w / 2;
				mxy += sh + bar_w / 2;
			} else {
				mn_al = LV_TEXT_ALIGN_LEFT;
				mnx += r / 2 + std + half;
				mx_al = LV_TEXT_ALIGN_RIGHT;
				mxx -= r / 2 + std + half;
			}
			break;
		}
		dashio_display_number(text, sizeof(text), p->min, p->precision);
		dial_label(layer, mnx, mny, r, sh, text, small, ctx->color, DIAL_FADE_OPA, mn_al);
		dashio_display_number(text, sizeof(text), p->max, p->precision);
		dial_label(layer, mxx, mxy, r, sh, text, small, ctx->color, DIAL_FADE_OPA, mx_al);
	}

	/* The number, with its units smaller and raised */
	if (p->number_pos == DASHIO_DISPLAY_NUMBER_OFF || !(st->has & BIT(0))) {
		return;
	}
	float vh = bar ? r / 1.8f : r / 2.5f;
	float vw = r;
	float vx;
	float vy;
	lv_text_align_t align = LV_TEXT_ALIGN_CENTER;
	float minmax = p->show_min_max ? STD_SPACE * pt : 0.0f;

	if (bar) {
		vw = 2 * r - 4 * bar_w;
		vy = cy + HALF_SPACE * pt + minmax;
		if (p->number_pos == DASHIO_DISPLAY_NUMBER_LEFT) {
			vx = ox + size / 2 - r;
			align = LV_TEXT_ALIGN_LEFT;
		} else if (p->number_pos == DASHIO_DISPLAY_NUMBER_RIGHT) {
			vx = ox + size / 2 + r - vw;
			align = LV_TEXT_ALIGN_RIGHT;
		} else {
			vx = ox + (size - vw) / 2;
			vy = cy - vh / 3;
		}
	} else if (inverted) {
		vy = cy - vh - STD_SPACE * pt - (p->show_min_max ? minmax + arrow / 2 : 0);
		if (p->number_pos == DASHIO_DISPLAY_NUMBER_LEFT) {
			vx = ox + size / 2 - r;
		} else if (p->number_pos == DASHIO_DISPLAY_NUMBER_RIGHT) {
			vx = ox + size / 2;
		} else {
			vx = ox + (size - r) / 2;
			vy = cy - r * 0.95f;
		}
	} else {
		vy = cy + HALF_SPACE * pt + (p->show_min_max ? minmax + arrow / 2 : 0);
		if (p->number_pos == DASHIO_DISPLAY_NUMBER_LEFT) {
			vx = ox + size / 2 - r;
		} else if (p->number_pos == DASHIO_DISPLAY_NUMBER_RIGHT) {
			vx = ox + size / 2;
		} else {
			vx = ox + (size - r) / 2;
			vy = cy - vh + r * 0.95f;
		}
	}
	char text[24];
	lv_area_t box = dashio_draw_area((int32_t)vx, (int32_t)vy, (int32_t)vw, (int32_t)vh);
	const lv_font_t *font;
	const lv_font_t *units_font;

	dashio_display_number(text, sizeof(text), st->values[0], p->precision);

	/* Smaller until it fits the label's width, as the app's label shrinks its text to fit */
	for (int32_t h = (int32_t)vh;; h--) {
		font = dashio_display_font_size(h);
		units_font = dashio_display_font_size((int32_t)(h * UNITS_SIZE));
		int32_t w =
			dashio_draw_text_width(text, font) +
			((p->units[0] != '\0') ? dashio_draw_text_width(p->units, units_font) : 0);

		if (w <= (int32_t)vw || h <= 1) {
			break;
		}
	}
	dashio_draw_value(layer, &box, text, p->units, font, units_font, st->na ? grey : ctx->color,
			  st->na ? GREY_OPA : LV_OPA_COVER, align);
}

static void dial_draw(lv_event_t *e)
{
	dial_draw_round(e);
	dashio_draw_unsquash();
}

static void dial_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_add_event_cb(ctx->area, dial_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
}

static void dial_update(const struct dashio_display_widget_ctx *ctx,
			const struct dashio_display_msg *msg)
{
	double value;

	if (msg->num_fields < 2) {
		return;
	}
	if (dashio_display_parse_double(msg->fields[1], &value)) {
		ctx->state->values[0] = value;
		ctx->state->has |= BIT(0);
		ctx->state->na = false;
	} else {
		ctx->state->na = true; // The last value, greyed out
	}
	lv_obj_invalidate(ctx->area);
}

DASHIO_DISPLAY_WIDGET_DEFINE(dial, DASHIO_CONTROL_DIAL, dial_create, dial_update);
