/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * What the screen draws controls with, in the Dash app's terms (its Core Graphics drawing): arcs,
 * wedges, spokes, dots and text, onto an object's layer in its draw event. Angles are in degrees,
 * clockwise from three o'clock, as the app's are (y grows downwards on both), and any value: they
 * are brought into 0 to 360 here. Points are the layer's (absolute) coordinates.
 */

#ifndef DASHIO_DISPLAY_DRAW_H
#define DASHIO_DISPLAY_DRAW_H

#include <lvgl.h>

/*
 * A pixel's width over its height on the screen as it's mounted, in thousandths
 * (CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT): turned 90 or 270 degrees, the display's columns are the
 * screen's rows
 */
#if (CONFIG_DASHIO_DISPLAY_ROTATION % 180) == 0
#define DASHIO_DRAW_PIXEL_ASPECT CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT
#else
#define DASHIO_DRAW_PIXEL_ASPECT (1000000 / CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT)
#endif

/* How many pixels across and down a unit of length is, on such a screen: the larger 1 */
static inline void dashio_draw_pixel_scale(float *sx, float *sy)
{
	*sx = (DASHIO_DRAW_PIXEL_ASPECT > 1000) ? 1000.0f / DASHIO_DRAW_PIXEL_ASPECT : 1.0f;
	*sy = (DASHIO_DRAW_PIXEL_ASPECT < 1000) ? DASHIO_DRAW_PIXEL_ASPECT / 1000.0f : 1.0f;
}

/*
 * Until dashio_draw_unsquash(), what's drawn is squashed by sx across and sy down about (cx, cy),
 * so that a round control's circles are round on a screen whose pixels aren't square: its
 * points are mapped, its circles and arcs drawn as ellipses, its text and icons moved (not
 * scaled). With sx and sy both 1, nothing is.
 */
void dashio_draw_squash(int32_t cx, int32_t cy, float sx, float sy);
void dashio_draw_unsquash(void);

/* A point, squashed if drawing is */
void dashio_draw_map(float *x, float *y);

/*
 * What a round control draws in: its area made larger one way, about its middle, as many units
 * as the area is wide and high; and drawing squashed to fit it back in the area, until
 * dashio_draw_unsquash()
 */
void dashio_draw_round_area(const lv_area_t *area, lv_area_t *drawn);

/*
 * An ellipse rx across and ry down around (cx, cy) (each its outside), filled (border 0) or
 * outlined border wide; not squashed
 */
void dashio_draw_ellipse(lv_layer_t *layer, float cx, float cy, float rx, float ry, int32_t border,
			 lv_color_t color, lv_opa_t opa);

/* A point on a circle of radius r around (cx, cy), at angle degrees */
lv_point_t dashio_draw_polar(int32_t cx, int32_t cy, float r, float angle);

/* An arc of radius r (its middle), width wide, from start clockwise to end */
void dashio_draw_arc(lv_layer_t *layer, int32_t cx, int32_t cy, float r, int32_t width, float start,
		     float end, lv_color_t color, lv_opa_t opa, bool rounded);

/* A wedge of a circle (a pie's slice), filled, from start clockwise to end */
void dashio_draw_wedge(lv_layer_t *layer, int32_t cx, int32_t cy, float r, float start, float end,
		       lv_color_t color, lv_opa_t opa);

/* A line out from (cx, cy) at angle, from radius r_in to r_out */
void dashio_draw_spoke(lv_layer_t *layer, int32_t cx, int32_t cy, float r_in, float r_out,
		       float angle, int32_t width, lv_color_t color, bool rounded);

/* A line from (x1, y1) to (x2, y2), its ends rounded or square */
void dashio_draw_line(lv_layer_t *layer, float x1, float y1, float x2, float y2, int32_t width,
		      lv_color_t color, lv_opa_t opa, bool rounded);

/*
 * A bar in r (KBGraphs' GraphBarVert and GraphBarHoriz), filled to percent from the bottom (or the
 * left, across), red past red_percent: solid, or in segments space apart with corners of radius
 */
void dashio_draw_bar(lv_layer_t *layer, const lv_area_t *r, bool across, float percent,
		     float red_percent, int segments, float space, int32_t radius, lv_color_t color,
		     lv_opa_t opa);

/* A filled circle */
void dashio_draw_dot(lv_layer_t *layer, int32_t cx, int32_t cy, float r, lv_color_t color,
		     lv_opa_t opa);

/* A filled triangle */
void dashio_draw_triangle(lv_layer_t *layer, lv_point_t a, lv_point_t b, lv_point_t c,
			  lv_color_t color);

/* A rectangle, filled (border 0) or outlined, its corners rounded by radius */
void dashio_draw_rect(lv_layer_t *layer, const lv_area_t *area, int32_t radius, int32_t border,
		      lv_color_t color, lv_opa_t opa);

/* Text in area, one line, aligned in it and centred upright */
void dashio_draw_text(lv_layer_t *layer, const lv_area_t *area, const char *text,
		      const lv_font_t *font, lv_color_t color, lv_opa_t opa, lv_text_align_t align);

/* The width of one line of text in font */
int32_t dashio_draw_text_width(const char *text, const lv_font_t *font);

/* The height of text in font, wrapped at width */
int32_t dashio_draw_text_height(const char *text, const lv_font_t *font, int32_t width);

/* Text from the area's top left, wrapped at its width and cut off at its bottom */
void dashio_draw_text_wrapped(lv_layer_t *layer, const lv_area_t *area, const char *text,
			      const lv_font_t *font, lv_color_t color, lv_opa_t opa);

/*
 * A value with its units after it, smaller and raised, as the app shows a Dial's: in area,
 * aligned in it, the value in font and the units in units_font
 */
void dashio_draw_value(lv_layer_t *layer, const lv_area_t *area, const char *value,
		       const char *units, const lv_font_t *font, const lv_font_t *units_font,
		       lv_color_t color, lv_opa_t opa, lv_text_align_t align);

/* An area x, y, w by h */
static inline lv_area_t dashio_draw_area(int32_t x, int32_t y, int32_t w, int32_t h)
{
	return (lv_area_t){.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
}

#endif /* DASHIO_DISPLAY_DRAW_H */
