/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <math.h>
#include <stdlib.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"

#define DEG_TO_RAD (3.14159265f / 180.0f)

lv_point_t dashio_draw_polar(int32_t cx, int32_t cy, float r, float angle)
{
	return (lv_point_t){.x = cx + (int32_t)lroundf(cosf(angle * DEG_TO_RAD) * r),
			    .y = cy + (int32_t)lroundf(sinf(angle * DEG_TO_RAD) * r)};
}

/* angle brought into 0 to 360 */
static float wrap(float angle)
{
	float a = fmodf(angle, 360.0f);

	return (a < 0) ? a + 360.0f : a;
}

void dashio_draw_arc(lv_layer_t *layer, int32_t cx, int32_t cy, float r, int32_t width, float start,
		     float end, lv_color_t color, lv_opa_t opa, bool rounded)
{
	lv_draw_arc_dsc_t dsc;
	float sweep = end - start;

	if (sweep < 0.5f || r < 1.0f || width < 1) {
		return;
	}
	lv_draw_arc_dsc_init(&dsc);
	dsc.center.x = cx;
	dsc.center.y = cy;
	/* LVGL's radius is the arc's outside; the app strokes along the middle */
	dsc.radius = (uint16_t)lroundf(r + width / 2.0f);
	dsc.width = width;
	dsc.color = color;
	dsc.opa = opa;
	dsc.rounded = rounded;
	if (sweep >= 360.0f) {
		dsc.start_angle = 0;
		dsc.end_angle = 360;
	} else {
		dsc.start_angle = (lv_value_precise_t)lroundf(wrap(start));
		dsc.end_angle = (lv_value_precise_t)lroundf(wrap(end));
		if (dsc.start_angle == dsc.end_angle) {
			return;
		}
	}
	lv_draw_arc(layer, &dsc);
}

void dashio_draw_wedge(lv_layer_t *layer, int32_t cx, int32_t cy, float r, float start, float end,
		       lv_color_t color, lv_opa_t opa)
{
	int32_t radius = (int32_t)lroundf(r);

	/* An arc as wide as its radius reaches the centre */
	dashio_draw_arc(layer, cx, cy, radius / 2.0f, radius, start, end, color, opa, false);
}

void dashio_draw_spoke(lv_layer_t *layer, int32_t cx, int32_t cy, float r_in, float r_out,
		       float angle, int32_t width, lv_color_t color, bool rounded)
{
	lv_draw_line_dsc_t dsc;
	lv_point_t a = dashio_draw_polar(cx, cy, r_in, angle);
	lv_point_t b = dashio_draw_polar(cx, cy, r_out, angle);

	lv_draw_line_dsc_init(&dsc);
	dsc.p1.x = a.x;
	dsc.p1.y = a.y;
	dsc.p2.x = b.x;
	dsc.p2.y = b.y;
	dsc.width = MAX(width, 1);
	dsc.color = color;
	dsc.round_start = rounded;
	dsc.round_end = rounded;
	lv_draw_line(layer, &dsc);
}

void dashio_draw_dot(lv_layer_t *layer, int32_t cx, int32_t cy, float r, lv_color_t color,
		     lv_opa_t opa)
{
	int32_t radius = MAX((int32_t)lroundf(r), 1);
	lv_area_t area = {cx - radius, cy - radius, cx + radius, cy + radius};

	dashio_draw_rect(layer, &area, LV_RADIUS_CIRCLE, 0, color, opa);
}

void dashio_draw_triangle(lv_layer_t *layer, lv_point_t a, lv_point_t b, lv_point_t c,
			  lv_color_t color)
{
	lv_draw_triangle_dsc_t dsc;

	lv_draw_triangle_dsc_init(&dsc);
	dsc.p[0].x = a.x;
	dsc.p[0].y = a.y;
	dsc.p[1].x = b.x;
	dsc.p[1].y = b.y;
	dsc.p[2].x = c.x;
	dsc.p[2].y = c.y;
	dsc.color = color;
	dsc.opa = LV_OPA_COVER;
	lv_draw_triangle(layer, &dsc);
}

void dashio_draw_rect(lv_layer_t *layer, const lv_area_t *area, int32_t radius, int32_t border,
		      lv_color_t color, lv_opa_t opa)
{
	lv_draw_rect_dsc_t dsc;

	lv_draw_rect_dsc_init(&dsc);
	dsc.radius = radius;
	if (border > 0) {
		dsc.bg_opa = LV_OPA_TRANSP;
		dsc.border_width = border;
		dsc.border_color = color;
		dsc.border_opa = opa;
	} else {
		dsc.bg_color = color;
		dsc.bg_opa = opa;
	}
	lv_draw_rect(layer, &dsc, area);
}

/* A label's draw descriptor, one line */
static void label_dsc(lv_draw_label_dsc_t *dsc, const char *text, const lv_font_t *font,
		      lv_color_t color, lv_opa_t opa, lv_text_align_t align)
{
	lv_draw_label_dsc_init(dsc);
	dsc->text = text;
	dsc->font = font;
	dsc->color = color;
	dsc->opa = opa;
	dsc->align = align;
	dsc->flag = LV_TEXT_FLAG_EXPAND; // One line, never wrapped
}

/* The width of text in font */
int32_t dashio_draw_text_width(const char *text, const lv_font_t *font)
{
	lv_point_t size;

	lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	return size.x;
}

void dashio_draw_text(lv_layer_t *layer, const lv_area_t *area, const char *text,
		      const lv_font_t *font, lv_color_t color, lv_opa_t opa, lv_text_align_t align)
{
	lv_draw_label_dsc_t dsc;
	int32_t line_h = lv_font_get_line_height(font);
	lv_area_t at = *area;

	if (text == NULL || text[0] == '\0') {
		return;
	}
	label_dsc(&dsc, text, font, color, opa, align);
	/* Centred upright in the area, clipped to it */
	at.y1 = area->y1 + (lv_area_get_height(area) - line_h) / 2;
	at.y2 = at.y1 + line_h - 1;
	lv_draw_label(layer, &dsc, &at);
}

int32_t dashio_draw_text_height(const char *text, const lv_font_t *font, int32_t width)
{
	lv_point_t size;

	lv_text_get_size(&size, text, font, 0, 0, width, LV_TEXT_FLAG_NONE);
	return size.y;
}

void dashio_draw_text_wrapped(lv_layer_t *layer, const lv_area_t *area, const char *text,
			      const lv_font_t *font, lv_color_t color, lv_opa_t opa)
{
	lv_draw_label_dsc_t dsc;

	if (text == NULL || text[0] == '\0') {
		return;
	}
	label_dsc(&dsc, text, font, color, opa, LV_TEXT_ALIGN_LEFT);
	dsc.flag = LV_TEXT_FLAG_NONE; // Wrapped at the area's width
	lv_draw_label(layer, &dsc, area);
}

void dashio_draw_value(lv_layer_t *layer, const lv_area_t *area, const char *value,
		       const char *units, const lv_font_t *font, const lv_font_t *units_font,
		       lv_color_t color, lv_opa_t opa, lv_text_align_t align)
{
	lv_draw_label_dsc_t dsc;
	int32_t value_w = dashio_draw_text_width(value, font);
	int32_t units_w = (units[0] != '\0') ? dashio_draw_text_width(units, units_font) : 0;
	int32_t width = lv_area_get_width(area);
	int32_t line_h = lv_font_get_line_height(font);
	int32_t x;

	switch (align) {
	case LV_TEXT_ALIGN_LEFT:
		x = area->x1;
		break;
	case LV_TEXT_ALIGN_RIGHT:
		x = area->x2 + 1 - value_w - units_w;
		break;
	default:
		x = area->x1 + (width - value_w - units_w) / 2;
		break;
	}
	x = MAX(x, area->x1);

	int32_t y = area->y1 + (lv_area_get_height(area) - line_h) / 2;
	lv_area_t at = dashio_draw_area(x, y, value_w + 1, line_h);

	label_dsc(&dsc, value, font, color, opa, LV_TEXT_ALIGN_LEFT);
	lv_draw_label(layer, &dsc, &at);
	if (units_w > 0) {
		/*
		 * The units' baseline raised above the value's, as the app does: by 7/12 of the
		 * difference in size (units at 0.6 of the value's), about a quarter of the value's
		 * size
		 */
		int32_t baseline = y + line_h - (int32_t)font->base_line;
		int32_t raise = line_h * 7 / 30;
		int32_t units_h = lv_font_get_line_height(units_font);
		lv_area_t u = dashio_draw_area(
			x + value_w, baseline - raise - (units_h - (int32_t)units_font->base_line),
			units_w + 1, units_h);

		label_dsc(&dsc, units, units_font, color, opa, LV_TEXT_ALIGN_LEFT);
		lv_draw_label(layer, &dsc, &u);
	}
}

void dashio_draw_bar(lv_layer_t *layer, const lv_area_t *r, bool across, float percent,
		     float red_percent, int segments, float space, int32_t radius, lv_color_t color,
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

void dashio_draw_line(lv_layer_t *layer, float x1, float y1, float x2, float y2, int32_t width,
		      lv_color_t color, lv_opa_t opa, bool rounded)
{
	lv_draw_line_dsc_t dsc;

	lv_draw_line_dsc_init(&dsc);
	dsc.p1.x = (lv_value_precise_t)x1;
	dsc.p1.y = (lv_value_precise_t)y1;
	dsc.p2.x = (lv_value_precise_t)x2;
	dsc.p2.y = (lv_value_precise_t)y2;
	dsc.width = MAX(width, 1);
	dsc.color = color;
	dsc.opa = opa;
	dsc.round_start = rounded;
	dsc.round_end = rounded;
	lv_draw_line(layer, &dsc);
}
