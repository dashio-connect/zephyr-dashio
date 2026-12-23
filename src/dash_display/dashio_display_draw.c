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
#define ELLIPSE_TRIES 1000 // Dispatches waited for before an ellipse is drawn as a circle

/* A round control's drawing squashed onto the screen: see dashio_draw_squash() */
static struct {
	bool on;
	float cx;
	float cy;
	float sx;
	float sy;
} squash;

void dashio_draw_squash(int32_t cx, int32_t cy, float sx, float sy)
{
	squash.on = (sx != 1.0f || sy != 1.0f);
	squash.cx = (float)cx;
	squash.cy = (float)cy;
	squash.sx = sx;
	squash.sy = sy;
}

void dashio_draw_unsquash(void)
{
	squash.on = false;
}

void dashio_draw_map(float *x, float *y)
{
	if (squash.on) {
		*x = squash.cx + (*x - squash.cx) * squash.sx;
		*y = squash.cy + (*y - squash.cy) * squash.sy;
	}
}

static lv_point_t map_point(lv_point_t p)
{
	float x = (float)p.x;
	float y = (float)p.y;

	dashio_draw_map(&x, &y);
	return (lv_point_t){.x = (int32_t)lroundf(x), .y = (int32_t)lroundf(y)};
}

/* An area moved so that its middle is where it maps to; its size kept */
static lv_area_t map_moved(const lv_area_t *area)
{
	lv_area_t at = *area;

	if (squash.on) {
		float x = (area->x1 + area->x2 + 1) / 2.0f;
		float y = (area->y1 + area->y2 + 1) / 2.0f;
		float mx = x;
		float my = y;

		dashio_draw_map(&mx, &my);
		lv_area_move(&at, (int32_t)lroundf(mx - x), (int32_t)lroundf(my - y));
	}
	return at;
}

void dashio_draw_round_area(const lv_area_t *area, lv_area_t *drawn)
{
	float sx, sy;
	int32_t w = lv_area_get_width(area);
	int32_t h = lv_area_get_height(area);
	int32_t dw = w;
	int32_t dh = h;

	/* As dashio_display_geom.py's Screen.round_area() works it out, for the icons' sizes */
	if (DASHIO_DRAW_PIXEL_ASPECT < 1000) {
		dh = h * 1000 / DASHIO_DRAW_PIXEL_ASPECT;
	} else if (DASHIO_DRAW_PIXEL_ASPECT > 1000) {
		dw = w * DASHIO_DRAW_PIXEL_ASPECT / 1000;
	}
	*drawn = dashio_draw_area(area->x1 - (dw - w) / 2, area->y1 - (dh - h) / 2, dw, dh);
	dashio_draw_pixel_scale(&sx, &sy);
	dashio_draw_squash((area->x1 + area->x2 + 1) / 2, (area->y1 + area->y2 + 1) / 2, sx, sy);
}

/*
 * Ellipses, drawn here: LVGL draws only circles. What's queued for the layer is drawn first,
 * then its pixels are written, as LVGL's canvas does.
 */

/* A ring, disc or slice of an ellipse, in units around its centre, which are sx by sy pixels */
struct ellipse {
	float cx; // The centre, in pixels
	float cy;
	float sx;
	float sy;
	float ri; // Filled from ri (0 for a disc or a slice) to ro
	float ro;
	bool whole;     // All the way round; else from start clockwise to end:
	float s[2];     // the start's direction
	float e[2];     // the end's
	bool wide;      // more than half way round
	float cap_r;    // Rounded ends: discs this large, at the middle of the ring; else 0
	lv_area_t clip; // Where it may draw, in pixels
};

/* a within b: false if none of it is (LVGL's own is named differently from version to version) */
static bool clip_to(lv_area_t *a, const lv_area_t *b)
{
	a->x1 = MAX(a->x1, b->x1);
	a->y1 = MAX(a->y1, b->y1);
	a->x2 = MIN(a->x2, b->x2);
	a->y2 = MIN(a->y2, b->y2);
	return a->x1 <= a->x2 && a->y1 <= a->y2;
}

/* The layer's pixels, once what's queued for it is drawn: NULL if they can't be written here */
static lv_draw_buf_t *layer_pixels(lv_layer_t *layer)
{
	for (int i = 0; layer->draw_task_head != NULL; i++) {
		if (i == ELLIPSE_TRIES) {
			return NULL;
		}
		lv_draw_dispatch();
		lv_draw_wait_for_finish();
	}
	if (layer->draw_buf == NULL && lv_draw_layer_alloc_buf(layer) == NULL) {
		return NULL;
	}
	switch (layer->draw_buf->header.cf) {
	case LV_COLOR_FORMAT_RGB565:
	case LV_COLOR_FORMAT_RGB888:
	case LV_COLOR_FORMAT_XRGB8888:
	case LV_COLOR_FORMAT_ARGB8888:
		return layer->draw_buf;
	default:
		return NULL;
	}
}

/* A colour to blend, ready for each format */
struct ink {
	lv_color_t c;
	uint16_t rgb565;
	uint32_t r6, g6, b6; // RGB565's fields, for blending
};

static struct ink ink_of(lv_color_t c)
{
	return (struct ink){.c = c,
			    .rgb565 = lv_color_to_u16(c),
			    .r6 = (uint32_t)c.red >> 3,
			    .g6 = (uint32_t)c.green >> 2,
			    .b6 = (uint32_t)c.blue >> 3};
}

/* ink over the pixel at p, at alpha (0 to 256: shifts, not divisions) */
static inline void blend(uint8_t *p, lv_color_format_t cf, const struct ink *k, uint32_t alpha)
{
	uint32_t na = 256U - alpha;

	if (cf == LV_COLOR_FORMAT_RGB565) {
		uint32_t bg = *(uint16_t *)p;

		if (alpha >= 256U) {
			*(uint16_t *)p = k->rgb565;
			return;
		}
		uint32_t r = (k->r6 * alpha + ((bg >> 11) & 0x1FU) * na) >> 8;
		uint32_t g = (k->g6 * alpha + ((bg >> 5) & 0x3FU) * na) >> 8;
		uint32_t b = (k->b6 * alpha + (bg & 0x1FU) * na) >> 8;

		*(uint16_t *)p = (uint16_t)((r << 11) | (g << 5) | b);
		return;
	}
	if (cf == LV_COLOR_FORMAT_ARGB8888) {
		/* Over what's there, straight (not premultiplied) alpha: only in LVGL's layers */
		uint32_t a8 = alpha - (alpha >> 8);
		uint32_t ba = (p[3] * (255U - a8) + 127U) / 255U;
		uint32_t oa = a8 + ba;

		if (oa == 0U) {
			return;
		}
		p[0] = (uint8_t)((k->c.blue * a8 + p[0] * ba) / oa);
		p[1] = (uint8_t)((k->c.green * a8 + p[1] * ba) / oa);
		p[2] = (uint8_t)((k->c.red * a8 + p[2] * ba) / oa);
		p[3] = (uint8_t)oa;
		return;
	}
	/* RGB888 and XRGB8888: blue, green, red (and the unused byte) */
	p[0] = (uint8_t)((k->c.blue * alpha + p[0] * na) >> 8);
	p[1] = (uint8_t)((k->c.green * alpha + p[1] * na) >> 8);
	p[2] = (uint8_t)((k->c.red * alpha + p[2] * na) >> 8);
}

/* How far inside the start and end (u, v) is, in units: negative outside */
static inline float inside_ends(const struct ellipse *el, float u, float v)
{
	float from_start = el->s[0] * v - el->s[1] * u; // Clockwise of the start
	float to_end = u * el->e[1] - v * el->e[0];     // Anticlockwise of the end

	return el->wide ? MAX(from_start, to_end) : MIN(from_start, to_end);
}

/* How much of the pixel at (u, v) units from the centre, rad from it, is inside: 0 to 1. A pixel
 * is 1 / per_px units.
 */
static float coverage(const struct ellipse *el, float u, float v, float rad, float per_px)
{
	float d = el->ro - rad;

	if (el->ri > 0.0f) {
		d = MIN(d, rad - el->ri);
	}
	if (!el->whole) {
		d = MIN(d, inside_ends(el, u, v));
		if (el->cap_r > 0.0f) {
			float mid = (el->ri + el->ro) / 2.0f;

			for (int i = 0; i < 2; i++) {
				const float *dir = (i == 0) ? el->s : el->e;
				float du = u - dir[0] * mid;
				float dv = v - dir[1] * mid;

				d = MAX(d, el->cap_r - sqrtf(du * du + dv * dv));
			}
		}
	}
	return CLAMP(d * per_px + 0.5f, 0.0f, 1.0f);
}

/* The units' bounds of what el covers, from its ends and the points due east, south, west and
 * north it passes
 */
static void ellipse_bounds(const struct ellipse *el, float start, float sweep, float *u1, float *v1,
			   float *u2, float *v2)
{
	if (el->whole) {
		*u1 = *v1 = -el->ro;
		*u2 = *v2 = el->ro;
		return;
	}
	*u1 = *v1 = el->ri;
	*u2 = *v2 = -el->ri;
	if (el->ri == 0.0f) {
		*u1 = *v1 = *u2 = *v2 = 0.0f; // The centre
	}
	for (int i = 0; i < 2 + 4; i++) {
		float a;

		if (i < 2) {
			a = start + ((i == 0) ? 0.0f : sweep);
		} else {
			/* Each quarter past the start, within the sweep */
			float q = (float)(i - 2) * 90.0f;
			float past = fmodf(q - start + 720.0f, 360.0f);

			if (past > sweep) {
				continue;
			}
			a = q;
		}
		float cu = cosf(a * DEG_TO_RAD);
		float cv = sinf(a * DEG_TO_RAD);

		for (int j = 0; j < 2; j++) {
			float r = (j == 0) ? el->ri : el->ro;

			*u1 = MIN(*u1, cu * r);
			*u2 = MAX(*u2, cu * r);
			*v1 = MIN(*v1, cv * r);
			*v2 = MAX(*v2, cv * r);
		}
	}
	*u1 -= el->cap_r;
	*v1 -= el->cap_r;
	*u2 += el->cap_r;
	*v2 += el->cap_r;
}

/* What ellipse_draw() draws with */
struct pen {
	const struct ellipse *el;
	uint8_t *row; // The row's first pixel in the buffer
	int32_t x0;   // Its x
	uint32_t bpp;
	lv_color_format_t cf;
	struct ink ink;
	uint32_t opa; // 0 to 256
	float v;      // The row's units down from the centre
	float per_px; // Pixels a unit
	float hole;   // |u| within which the row is the ring's hole
};

/* Pixels x1 to x2 of the row, wholly inside the ring's edges: the ends' blur only, if any */
static void run_inside(const struct pen *pen, int32_t x1, int32_t x2)
{
	const struct ellipse *el = pen->el;
	uint8_t *p = pen->row + (size_t)(x1 - pen->x0) * pen->bpp;

	if (el->whole) {
		if (pen->cf == LV_COLOR_FORMAT_RGB565) {
			uint16_t *q = (uint16_t *)p;
			uint32_t a = pen->opa;
			uint32_t na = 256U - a;
			uint32_t fr = pen->ink.r6 * a;
			uint32_t fg = pen->ink.g6 * a;
			uint32_t fb = pen->ink.b6 * a;

			for (int32_t x = x1; x <= x2; x++, q++) {
				uint32_t bg = *q;

				*q = (a >= 256U)
					     ? pen->ink.rgb565
					     : (uint16_t)((((fr + ((bg >> 11) & 0x1FU) * na) >> 8)
							   << 11) |
							  (((fg + ((bg >> 5) & 0x3FU) * na) >> 8)
							   << 5) |
							  ((fb + (bg & 0x1FU) * na) >> 8));
			}
			return;
		}
		for (int32_t x = x1; x <= x2; x++, p += pen->bpp) {
			blend(p, pen->cf, &pen->ink, pen->opa);
		}
		return;
	}
	float mid = (el->ri + el->ro) / 2.0f;
	float iu = 1.0f / el->sx;
	float margin = 0.5f / pen->per_px; // Half a pixel, in units

	for (int32_t x = x1; x <= x2; x++, p += pen->bpp) {
		float u = ((float)x - el->cx) * iu;
		float in = inside_ends(el, u, pen->v);

		if (in >= margin) {
			blend(p, pen->cf, &pen->ink, pen->opa); // Well within both ends
			continue;
		}
		if (in <= -margin && el->cap_r == 0.0f) {
			continue;
		}
		float cov = coverage(el, u, pen->v, mid, pen->per_px);

		if (cov > 0.0f) {
			blend(p, pen->cf, &pen->ink, (uint32_t)(cov * (float)pen->opa));
		}
	}
}

/* Pixels x1 to x2 of the row, on the ring's edges (none in its hole) */
static void run_edge_part(const struct pen *pen, int32_t x1, int32_t x2)
{
	const struct ellipse *el = pen->el;
	uint8_t *p = pen->row + (size_t)(x1 - pen->x0) * pen->bpp;
	float iu = 1.0f / el->sx;
	float vv = pen->v * pen->v;

	for (int32_t x = x1; x <= x2; x++, p += pen->bpp) {
		float u = ((float)x - el->cx) * iu;
		float cov = coverage(el, u, pen->v, sqrtf(u * u + vv), pen->per_px);

		if (cov > 0.0f) {
			blend(p, pen->cf, &pen->ink, (uint32_t)(cov * (float)pen->opa));
		}
	}
}

/* Pixels x1 to x2 of the row, on the ring's edges or in its hole, which is skipped */
static void run_edge(const struct pen *pen, int32_t x1, int32_t x2)
{
	if (pen->hole > 0.0f) {
		const struct ellipse *el = pen->el;
		int32_t h1 = (int32_t)ceilf(el->cx - pen->hole * el->sx);
		int32_t h2 = (int32_t)floorf(el->cx + pen->hole * el->sx);

		if (h1 <= h2 && h1 <= x2 && h2 >= x1) {
			run_edge_part(pen, x1, h1 - 1);
			run_edge_part(pen, h2 + 1, x2);
			return;
		}
	}
	run_edge_part(pen, x1, x2);
}

/* el's pixels, written into the layer: false if they can't be */
static bool ellipse_draw(lv_layer_t *layer, struct ellipse *el, float start, float sweep,
			 lv_color_t color, lv_opa_t opa)
{
	float u1, v1, u2, v2;
	float px = (el->sx + el->sy) / 2.0f; // A pixel, in units, near enough for the edges' blur
	float edge = 0.5f / px;
	lv_area_t box;

	if (opa <= LV_OPA_MIN || el->ro <= 0.0f) {
		return true;
	}
	ellipse_bounds(el, start, sweep, &u1, &v1, &u2, &v2);
	box.x1 = (int32_t)floorf(el->cx + (u1 - 1.0f) * el->sx);
	box.x2 = (int32_t)ceilf(el->cx + (u2 + 1.0f) * el->sx);
	box.y1 = (int32_t)floorf(el->cy + (v1 - 1.0f) * el->sy);
	box.y2 = (int32_t)ceilf(el->cy + (v2 + 1.0f) * el->sy);
	if (!clip_to(&box, &el->clip) || !clip_to(&box, &layer->buf_area)) {
		return true;
	}

	lv_draw_buf_t *buf = layer_pixels(layer);

	if (buf == NULL) {
		return false;
	}

	struct pen pen = {
		.el = el,
		.x0 = box.x1,
		.cf = buf->header.cf,
		.bpp = lv_color_format_get_size(buf->header.cf),
		.ink = ink_of(color),
		.opa = (opa >= LV_OPA_MAX) ? 256U : (uint32_t)opa,
		.per_px = px,
	};
	float iv = 1.0f / el->sy;
	float out = el->ro + edge;
	float ro_full = el->ro - edge; // Within these, the ring's edges are whole pixels
	float ri_full = (el->ri > 0.0f) ? el->ri + edge : 0.0f;
	float ri_none = el->ri - edge; // Within this, its hole: none of it

	for (int32_t y = box.y1; y <= box.y2; y++) {
		float v = ((float)y - el->cy) * iv;
		float av = fabsf(v);

		if (av >= out) {
			continue;
		}
		pen.v = v;
		pen.hole = (ri_none > av) ? sqrtf(ri_none * ri_none - v * v) : -1.0f;
		pen.row = lv_draw_buf_goto_xy(buf, (uint32_t)(box.x1 - layer->buf_area.x1),
					      (uint32_t)(y - layer->buf_area.y1));

		float half = sqrtf(out * out - v * v);
		int32_t x1 = MAX(box.x1, (int32_t)floorf(el->cx - half * el->sx));
		int32_t x2 = MIN(box.x2, (int32_t)ceilf(el->cx + half * el->sx));

		if (ro_full <= av) {
			run_edge(&pen, x1, x2); // No pixel wholly inside on this row
			continue;
		}
		/* Wholly inside between |u| of a and b: pixels l1 to l2 left, r1 to r2 right */
		float a = (ri_full > av) ? sqrtf(ri_full * ri_full - v * v) : 0.0f;
		float b = sqrtf(ro_full * ro_full - v * v);
		int32_t l1 = MAX(x1, (int32_t)ceilf(el->cx - b * el->sx));
		int32_t l2 = MIN(x2, (int32_t)floorf(el->cx - a * el->sx));
		int32_t r1 = MAX(x1, (int32_t)ceilf(el->cx + a * el->sx));
		int32_t r2 = MIN(x2, (int32_t)floorf(el->cx + b * el->sx));

		if (l2 >= r1 - 1) { // One run across the middle (a disc's)
			l2 = r2;
			r1 = r2 + 1;
		}
		run_edge(&pen, x1, MIN(l1 - 1, x2));
		if (l1 <= l2) {
			run_inside(&pen, l1, l2);
		}
		if (r1 <= r2) {
			run_edge(&pen, MAX(l2 + 1, x1), r1 - 1);
			run_inside(&pen, r1, r2);
			run_edge(&pen, r2 + 1, x2);
		} else {
			run_edge(&pen, MAX(l2 + 1, x1), x2);
		}
	}
	return true;
}

/*
 * From ri to ro units around (cx, cy) pixels, whose units are sx by sy pixels: from start
 * clockwise to end (degrees), or all the way round for a sweep of 360; its ends rounded
 */
static bool ellipse(lv_layer_t *layer, float cx, float cy, float sx, float sy, float ri, float ro,
		    float start, float end, bool rounded, lv_color_t color, lv_opa_t opa)
{
	float sweep = end - start;
	struct ellipse el = {
		.cx = cx,
		.cy = cy,
		.sx = sx,
		.sy = sy,
		.ri = MAX(ri, 0.0f),
		.ro = ro,
		.whole = sweep >= 360.0f,
		.s = {cosf(start * DEG_TO_RAD), sinf(start * DEG_TO_RAD)},
		.e = {cosf(end * DEG_TO_RAD), sinf(end * DEG_TO_RAD)},
		.wide = sweep > 180.0f,
		.cap_r = (rounded && ri > 0.0f) ? (ro - ri) / 2.0f : 0.0f,
		.clip = layer->_clip_area,
	};

	return ellipse_draw(layer, &el, start, MIN(sweep, 360.0f), color, opa);
}

void dashio_draw_ellipse(lv_layer_t *layer, float cx, float cy, float rx, float ry, int32_t border,
			 lv_color_t color, lv_opa_t opa)
{
	if (rx <= 0.0f || ry <= 0.0f) {
		return;
	}
	if (fabsf(rx - ry) < 0.5f ||
	    !ellipse(layer, cx, cy, 1.0f, ry / rx, (border > 0) ? rx - (float)border : 0.0f, rx,
		     0.0f, 360.0f, false, color, opa)) {
		lv_area_t c = {(int32_t)lroundf(cx - rx), (int32_t)lroundf(cy - ry),
			       (int32_t)lroundf(cx + rx) - 1, (int32_t)lroundf(cy + ry) - 1};

		dashio_draw_rect(layer, &c, LV_RADIUS_CIRCLE, border, color, opa);
	}
}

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
	/* LVGL's radius is the arc's outside; the app strokes along the middle */
	float outside = (float)lroundf(r + width / 2.0f);

	if (squash.on) {
		float x = (float)cx;
		float y = (float)cy;

		dashio_draw_map(&x, &y);
		if (ellipse(layer, x, y, squash.sx, squash.sy, outside - (float)width, outside,
			    start, end, rounded, color, opa)) {
			return;
		}
		cx = (int32_t)lroundf(x);
		cy = (int32_t)lroundf(y);
	}
	lv_draw_arc_dsc_init(&dsc);
	dsc.center.x = cx;
	dsc.center.y = cy;
	dsc.radius = (uint16_t)outside;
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

	if (squash.on) {
		float x = (float)cx;
		float y = (float)cy;

		dashio_draw_map(&x, &y);
		if (end - start < 0.5f || ellipse(layer, x, y, squash.sx, squash.sy, 0.0f,
						  (float)radius, start, end, false, color, opa)) {
			return;
		}
	}
	/* An arc as wide as its radius reaches the centre */
	dashio_draw_arc(layer, cx, cy, radius / 2.0f, radius, start, end, color, opa, false);
}

void dashio_draw_spoke(lv_layer_t *layer, int32_t cx, int32_t cy, float r_in, float r_out,
		       float angle, int32_t width, lv_color_t color, bool rounded)
{
	lv_draw_line_dsc_t dsc;
	lv_point_t a = map_point(dashio_draw_polar(cx, cy, r_in, angle));
	lv_point_t b = map_point(dashio_draw_polar(cx, cy, r_out, angle));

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

	if (squash.on) {
		float x = (float)cx;
		float y = (float)cy;

		dashio_draw_map(&x, &y);
		if (ellipse(layer, x, y, squash.sx, squash.sy, 0.0f, (float)radius + 0.5f, 0.0f,
			    360.0f, false, color, opa)) {
			return;
		}
		area = map_moved(&area);
	}
	dashio_draw_rect(layer, &area, LV_RADIUS_CIRCLE, 0, color, opa);
}

void dashio_draw_triangle(lv_layer_t *layer, lv_point_t a, lv_point_t b, lv_point_t c,
			  lv_color_t color)
{
	lv_draw_triangle_dsc_t dsc;

	a = map_point(a);
	b = map_point(b);
	c = map_point(c);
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

	lv_area_t at = *area;

	if (squash.on) {
		float x1 = (float)area->x1;
		float y1 = (float)area->y1;
		float x2 = (float)area->x2 + 1.0f;
		float y2 = (float)area->y2 + 1.0f;

		dashio_draw_map(&x1, &y1);
		dashio_draw_map(&x2, &y2);
		at = (lv_area_t){(int32_t)lroundf(x1), (int32_t)lroundf(y1),
				 (int32_t)lroundf(x2) - 1, (int32_t)lroundf(y2) - 1};
	}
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
	lv_draw_rect(layer, &dsc, &at);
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
	lv_area_t at = map_moved(area);

	if (text == NULL || text[0] == '\0') {
		return;
	}
	label_dsc(&dsc, text, font, color, opa, align);
	/* Centred upright in the area, clipped to it */
	at.y1 = at.y1 + (lv_area_get_height(area) - line_h) / 2;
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
	lv_area_t at = map_moved(area);

	label_dsc(&dsc, text, font, color, opa, LV_TEXT_ALIGN_LEFT);
	dsc.flag = LV_TEXT_FLAG_NONE; // Wrapped at the area's width
	lv_draw_label(layer, &dsc, &at);
}

void dashio_draw_value(lv_layer_t *layer, const lv_area_t *area_in, const char *value,
		       const char *units, const lv_font_t *font, const lv_font_t *units_font,
		       lv_color_t color, lv_opa_t opa, lv_text_align_t align)
{
	lv_area_t moved = map_moved(area_in);
	const lv_area_t *area = &moved;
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

	dashio_draw_map(&x1, &y1);
	dashio_draw_map(&x2, &y2);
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
