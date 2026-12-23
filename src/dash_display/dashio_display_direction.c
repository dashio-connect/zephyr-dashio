/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Direction: "\t<id>\tDIR\t<control>\t<direction>[\t<text>]\n", "na" for none. Drawn as the app's
 * KBGraphs Direction: a rose of spokes, every few longer and thicker, in the control colour, and
 * its labels faded (N, E, S, W; every 30 degrees; or 0 to 180 each way, port and starboard, with
 * a red and a green arc either side of the bow and the bow drawn faded). The app's pointer icon
 * sits just outside the rose, turned to the direction (plus the layout's calibration). The text,
 * a number at the layout's precision or as it came, and the units under it, inside the rose.
 * scripts/dashio_display_geom.py works out the pointer's and bow's sizes as this does.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_number.h"
#include "dashio_display_shared.h"

#define DIR_SPACE       0.92f // Of the area's square the direction takes
#define DIR_POINTER     9.0f  // The rose is this many pointers across...
#define DIR_POINTER_GAP 1.1f  // ...with this many between it and a pointer
#define DIR_INNER       0.9f  // A spoke's inner end, of the radius
#define DIR_MAJOR_INNER 0.95f // ...and a long spoke's, of that
#define DIR_LABEL       0.9f  // The labels' radius, of a long spoke's inner end
#define DIR_MAJOR_W     3.0f  // Points
#define DIR_MINOR_W     1.0f
#define DIR_FEW_BELOW   60.0f // Points: a smaller rose has half the spokes
#define DIR_FADE_OPA    153   // The labels and bow: the control colour at 0.6
#define DIR_ARC_STEP    2.0f  // Degrees: the port and starboard arcs' gradient steps
#define DIR_DEG_TO_RAD  (3.14159265f / 180.0f)

struct rose {
	float size;  // The direction's square
	float r;     // The rose's radius
	float label; // The labels' radius
	int32_t cx, cy;
};

static struct rose rose_of(const struct dashio_display_widget_ctx *ctx, const lv_area_t *a)
{
	struct rose r;
	float th = (float)ctx->title_h;

	/* GetMaxSquareSizeAvailable: the area with its title, the title then taken off upright */
	r.size = MIN((float)lv_area_get_width(a) * DIR_SPACE,
		     (float)(lv_area_get_height(a) + ctx->title_h) * DIR_SPACE - th);
	r.r = r.size * DIR_POINTER / (DIR_POINTER + DIR_POINTER_GAP + 1.0f) / 2.0f;
	r.label = r.r * DIR_INNER * DIR_MAJOR_INNER * DIR_LABEL;
	r.cx = (a->x1 + a->x2 + 1) / 2;
	r.cy = (a->y1 + a->y2 + 1) / 2;
	return r;
}

/* A label of size (pixels), centred at (x, y) */
static void dir_label(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx, int32_t x,
		      int32_t y, const char *text, const lv_font_t *font)
{
	int32_t w = dashio_draw_text_width(text, font) + 2;
	int32_t h = lv_font_get_line_height(font);
	lv_area_t at = dashio_draw_area(x - w / 2, y - h / 2, w, h);

	dashio_draw_text(layer, &at, text, font, ctx->color, DIR_FADE_OPA, LV_TEXT_ALIGN_CENTER);
}

/* An arc either side of the bow: its colour at the rose's edge, the control colour at the centre */
static void dir_side_arc(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			 const struct rose *r, float start, float end, lv_color_t edge)
{
	float mid_r = r->r * (1.0f + DIR_INNER) / 2.0f;
	int32_t width = MAX((int32_t)(r->r * (1.0f - DIR_INNER)), 1);

	for (float s = start; s < end; s += DIR_ARC_STEP) {
		float m = (s + DIR_ARC_STEP / 2.0f) * DIR_DEG_TO_RAD;
		/* How far across, from the rose's edge (0) to the centre (1) */
		float t = 1.0f - fabsf(cosf(m)) * mid_r / r->r;
		uint8_t mix = (uint8_t)(CLAMP(t, 0.0f, 1.0f) * 255.0f);

		dashio_draw_arc(layer, r->cx, r->cy, mid_r, width, s,
				MIN(s + DIR_ARC_STEP + 0.5f, end),
				lv_color_mix(ctx->color, edge, mix), LV_OPA_COVER, false);
	}
}

/* Drawn in its round area, squashed onto the screen: see dir_draw() */
static void dir_draw_round(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_direction *p = &ctx->control->params.direction;
	const struct dashio_display_widget_state *st = ctx->state;
	lv_layer_t *layer = lv_event_get_layer(e);
	float pt = ctx->pt;
	lv_area_t a;

	lv_area_t real;

	lv_obj_get_coords(ctx->area, &real);
	dashio_draw_round_area(&real, &a);

	struct rose r = rose_of(ctx, &a);
	bool deg = p->style == DASHIO_DISPLAY_DIRECTION_DEG;
	bool ps = p->style == DASHIO_DISPLAY_DIRECTION_DEGPS;
	int spokes = (p->style == DASHIO_DISPLAY_DIRECTION_NSEW) ? 64 : 36;
	int major = (p->style == DASHIO_DISPLAY_DIRECTION_NSEW) ? 4 : 3;
	char value[DASHIO_DISPLAY_STATE_SIZE];
	const char *text = kept_field(dashio_display_kept(ctx->control, 0), value, sizeof(value));
	bool has_text = text != NULL;

	if (r.r < 2.0f) {
		return;
	}
	if (r.r / pt < DIR_FEW_BELOW) {
		spokes /= 2;
	}
	if (ps) {
		/* The bow, faded, its foot at the centre */
		int32_t bow = (int32_t)(r.r + 0.5f); // Half the rose across

		(void)dashio_display_icon_draw(layer, dashio_display_icon_find("Yacht bow"), r.cx,
					       r.cy - bow / 2, bow, ctx->color, DIR_FADE_OPA);
		dir_side_arc(layer, ctx, &r, 210.0f, 250.0f, lv_color_make(255, 0, 0));
		dir_side_arc(layer, ctx, &r, 290.0f, 330.0f, lv_color_make(0, 255, 0));
	}
	for (int i = ps ? 2 : 0; i < spokes - (ps ? 1 : 0); i++) {
		bool long_spoke = i % major == 0;
		float w = long_spoke ? DIR_MAJOR_W : DIR_MINOR_W;
		float inner = r.r * DIR_INNER * (long_spoke ? DIR_MAJOR_INNER : 1.0f);

		dashio_draw_spoke(layer, r.cx, r.cy, inner, r.r - w * pt / 2.0f,
				  (float)i * 360.0f / (float)spokes - 90.0f,
				  MAX((int32_t)(w * pt + 0.5f), 1), ctx->color, true);
	}

	/* The labels */
	if (p->style == DASHIO_DISPLAY_DIRECTION_NSEW) {
		static const char *const names[] = {"N", "E", "S", "W"};
		const lv_font_t *font = dashio_display_font_size((int32_t)(r.label / 3.0f));
		int32_t h = lv_font_get_line_height(font);

		for (int i = 0; i < 4; i++) {
			int32_t w = dashio_draw_text_width(names[i], font);
			int32_t in_x = (int32_t)r.label - w / 2;
			int32_t in_y = (int32_t)r.label - h / 2;
			int32_t dx = (i == 1) ? in_x : ((i == 3) ? -in_x : 0);
			int32_t dy = (i == 0) ? -in_y : ((i == 2) ? in_y : 0);

			dir_label(layer, ctx, r.cx + dx, r.cy + dy, names[i], font);
		}
	} else {
		const lv_font_t *font =
			dashio_display_font_size((int32_t)(r.label / (deg ? 5.0f : 4.5f)));
		float x_height = (float)lv_font_get_line_height(font) * 0.44f;
		/*
		 * Every 30 degrees, or fewer where the screen's smallest font is too wide for the
		 * space between them
		 */
		float widest = (float)dashio_draw_text_width(ps ? "150" : "330", font);
		int every = 1;

		while (every < 3 &&
		       widest > 2.0f * r.label * sinf((float)every * 15.0f * DIR_DEG_TO_RAD)) {
			every++;
		}

		for (int i = 0; i < 12; i += every) {
			unsigned int degrees = (unsigned int)i * 30U;
			char label[12];

			/* Port and starboard: none at the bow and stern, nor where the text is */
			if (ps && (i == 0 || i == 6 ||
				   (has_text && (i == 4 || i == 5 || i == 7 || i == 8)))) {
				continue;
			}
			snprintf(label, sizeof(label), "%u",
				 (ps && degrees > 180U) ? 360U - degrees : degrees);

			float rad = (float)degrees * DIR_DEG_TO_RAD;
			float w = (float)dashio_draw_text_width(label, font);

			dir_label(layer, ctx,
				  r.cx + (int32_t)lroundf(sinf(rad) * (r.label - w / 2.0f)),
				  r.cy - (int32_t)lroundf(cosf(rad) * (r.label - x_height / 2.0f)),
				  label, font);
		}
	}

	/* No direction (NA): the pointer and text greyed out, as the app shows them */
	bool valid = (st->has & BIT(0)) != 0;
	lv_color_t ink = valid ? ctx->color : dashio_display_contrast(ctx->fill);
	lv_opa_t ink_opa = valid ? LV_OPA_COVER : GREY_OPA;

	/* The text and units, in the direction's square */
	if (has_text) {
		float size = r.size;
		float vw = size / 2.0f;
		float vh = size / 5.0f;
		float vy = size / 2.0f;
		double number;
		char shown[DASHIO_DISPLAY_STATE_SIZE];

		if (deg) {
			vw *= 0.9f;
			vh *= 0.95f;
			vy -= vh * 2.0f / 3.0f;
		} else if (ps) {
			vw *= 1.1f;
			vy -= vh / 8.0f;
		} else {
			vh *= 0.9f;
			vy -= vh;
		}
		snprintf(shown, sizeof(shown), "%.*s", (int)strcspn(text, "\t"), text);
		if (dashio_display_parse_double(shown, &number)) {
			dashio_display_number(shown, sizeof(shown), number, p->precision);
		}

		int32_t top = r.cy - (int32_t)(size / 2.0f);
		lv_area_t at = dashio_draw_area(r.cx - (int32_t)(vw / 2.0f), top + (int32_t)vy,
						(int32_t)vw, (int32_t)vh);

		dashio_draw_text(layer, &at, shown, dashio_display_fit_font(shown, vh, (int32_t)vw),
				 ink, ink_opa, LV_TEXT_ALIGN_CENTER);
		if (p->units[0] != '\0') {
			float uw = vw * 3.0f / 4.0f;
			float uh = vh * UNITS_SIZE;
			lv_area_t u = dashio_draw_area(r.cx - (int32_t)(uw / 2.0f), at.y2 + 1,
						       (int32_t)uw, (int32_t)uh);

			dashio_draw_text(layer, &u, p->units,
					 dashio_display_fit_font(p->units, uh, (int32_t)uw), ink,
					 ink_opa, LV_TEXT_ALIGN_CENTER);
		}
	}

	/* The pointer: just outside the rose, turned to the direction (its last one, greyed, for
	 * NA) */
	{
		float pointer = r.r * 2.0f / DIR_POINTER;
		long turned = (lround(st->values[0]) + p->cal_angle) % 360;
		float angle = (float)((turned < 0) ? turned + 360 : turned);
		float rad = angle * DIR_DEG_TO_RAD;
		float dist = pointer * (DIR_POINTER / 2.0f + DIR_POINTER_GAP - 0.5f);

		(void)dashio_display_icon_draw_turned(
			layer, dashio_display_icon_find("Direction"),
			r.cx + (int32_t)lroundf(sinf(rad) * dist),
			r.cy - (int32_t)lroundf(cosf(rad) * dist), (int32_t)(pointer + 0.5f), angle,
			valid ? dashio_display_color(p->pointer_color,
						     lv_palette_main(LV_PALETTE_GREY))
			      : ink,
			ink_opa);
	}
}

static void dir_draw(lv_event_t *e)
{
	dir_draw_round(e);
	dashio_draw_unsquash();
}

static void dir_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_add_event_cb(ctx->area, dir_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
}

static void dir_update(const struct dashio_display_widget_ctx *ctx,
		       const struct dashio_display_msg *msg)
{
	double value;

	if (msg->num_fields >= 2 && dashio_display_parse_double(msg->fields[1], &value)) {
		ctx->state->values[0] = value;
		ctx->state->has |= BIT(0);
	} else {
		ctx->state->has &= ~BIT(0); // NA: greyed out where it was
	}
	lv_obj_invalidate(ctx->area);
}

DASHIO_DISPLAY_WIDGET_DEFINE(direction, DASHIO_CONTROL_DIRECTION, dir_create, dir_update);
