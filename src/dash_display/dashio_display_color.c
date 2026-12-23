/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Colour picker: "\t<id>\tCLR\t<control>\t#rrggbb\n". Drawn as the app's KBGraphs ColourPicker:
 * the control filled with its colour; on it, 15 points in, the wheel (hue around, from the right
 * and clockwise, saturation out from the middle, at the slider's brightness) with the brightness
 * slider beside it, or under it when the control is higher than wide; or the spectrum (PickerStyle
 * SPEC): a row of greys along the top, then a row a hue, darker to the left and lighter to the
 * right, in 140 by 180 cells.
 *
 * A touch picks the colour under the finger, shown in a circle there, and the control takes it;
 * it's sent ("#rrggbb") as the finger moves or, with sendOnlyOnRelease, when it's let go. Moving
 * the slider changes the wheel's brightness, and the colour picked on it. With keys, left and
 * right turn the hue (move along the spectrum), up and down the brightness (move up and down it),
 * 5% a step, each sent. A colour from the device puts the slider at its brightness.
 *
 * The wheel and spectrum are images from LVGL's memory, drawn scaled: the wheel at a pixel a
 * point, as the app draws it, and the spectrum a pixel a cell, which scaled without smoothing
 * shows the app's cells.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include "dashio_display_shared.h"

LOG_MODULE_DECLARE(dashio_display, CONFIG_DASHIO_DISPLAY_LOG_LEVEL);

/* ColourPicker's sizes, in points */
#define EDGE        15.0f // COLOURED_BORDER_WIDTH: the wheel or spectrum in from the sides
#define SLIDER_W    30.0f // The brightness slider's width, and its knob's
#define KNOB_LEN    20.0f // ...its knob's length along it
#define KNOB_LINE   2.0f
#define KNOB_R      6.0f // Also the ticks' length
#define KNOB_OPA    128  // The knob's fill, at 0.5
#define BOX_R       4.0f // The slider's and the spectrum's corners
#define CIRCLE_LINE 2.0f // The picked colour's circle: EDGE across less its line, outlined
#define SPEC_X      140  // The spectrum's cells
#define SPEC_Y      180
#define SPEC_GREYS  14 // Rows of greys: 8% of SPEC_Y
#define PI_F        3.14159265f

/* In the widget's state */
#define CP_COLOR      0      // values[]: the colour, 0xRRGGBB
#define CP_BRIGHT     1      // The wheel's brightness, 0 to 1
#define CP_PICK       2      // Where it was picked: hue and saturation, or the spectrum's x and y
#define HAS_COLOR     BIT(0) // A colour, from the device or picked
#define HAS_BRIGHT    BIT(1)
#define HAS_PICK      BIT(2) // Picked on the wheel or spectrum
#define HAS_CIRCLE    BIT(3) // The circle shown where it was picked
#define MIN_IMAGE     8      // Pixels: smaller than this, no image
#define IMAGE_SHRINKS 3      // Tries at half the size before giving up

/* The wheel's or spectrum's image, kept with its object */
struct cp_image {
	lv_image_dsc_t dsc;
	float brightness; // The wheel's, as drawn
	lv_color32_t px[];
};

/* Where the parts go, in pixels from the area's top left */
struct cp_geom {
	lv_area_t colours; // The wheel's or spectrum's frame
	lv_area_t slider;  // The brightness slider, the wheel's only
	lv_area_t wheel;   // The wheel: a square in the middle of the frame
	bool across;       // The slider across, under the wheel
};

static lv_area_t pt_area(const struct dashio_display_widget_ctx *ctx, float x, float y, float w,
			 float h)
{
	return dashio_draw_area((int32_t)lroundf(x * ctx->pt), (int32_t)lroundf(y * ctx->pt),
				MAX((int32_t)lroundf(w * ctx->pt), 1),
				MAX((int32_t)lroundf(h * ctx->pt), 1));
}

/* ColourPicker.Draw()'s frames */
static struct cp_geom cp_geom(const struct dashio_display_widget_ctx *ctx)
{
	float w = (float)ctx->width / ctx->pt;
	float h = (float)ctx->height / ctx->pt;
	float wider = SLIDER_W + EDGE;
	float excess = fabsf(w - h);
	float gap = (excess < wider) ? wider : wider + (excess - SLIDER_W) / 4.0f;
	float x_slider = 0.0f;
	float y_slider = 0.0f;
	struct cp_geom g = {0};
	float sx, sy;

	if (!ctx->control->params.color_picker.spectrum) {
		if (w > h) {
			x_slider = gap;
			g.slider = pt_area(ctx, w - x_slider, EDGE, SLIDER_W, h - 2 * EDGE);
		} else {
			y_slider = gap;
			g.across = true;
			g.slider = pt_area(ctx, EDGE, h - y_slider, w - 2 * EDGE, SLIDER_W);
		}
	}
	g.colours = pt_area(ctx, EDGE, EDGE, w - x_slider - 2 * EDGE, h - y_slider - 2 * EDGE);

	/* As large as fits, and as wide as high (on a screen whose pixels aren't square, as
	 * many pixels across as down)
	 */
	dashio_draw_pixel_scale(&sx, &sy);

	float units = MIN((float)lv_area_get_width(&g.colours) / sx,
			  (float)lv_area_get_height(&g.colours) / sy);
	int32_t ww = (int32_t)(units * sx);
	int32_t wh = (int32_t)(units * sy);

	g.wheel =
		dashio_draw_area(g.colours.x1 + (lv_area_get_width(&g.colours) - ww) / 2,
				 g.colours.y1 + (lv_area_get_height(&g.colours) - wh) / 2, ww, wh);
	return g;
}

/* HSB to 0xRRGGBB, as UIColor(hue:saturation:brightness:) */
static uint32_t hsb_rgb(float hue, float sat, float bright)
{
	float h = (hue - floorf(hue)) * 6.0f;
	int sector = (int)h;
	float f = h - (float)sector;
	float p = bright * (1.0f - sat);
	float q = bright * (1.0f - sat * f);
	float t = bright * (1.0f - sat * (1.0f - f));
	float r, g, b;

	switch (sector % 6) {
	case 0:
		r = bright, g = t, b = p;
		break;
	case 1:
		r = q, g = bright, b = p;
		break;
	case 2:
		r = p, g = bright, b = t;
		break;
	case 3:
		r = p, g = q, b = bright;
		break;
	case 4:
		r = t, g = p, b = bright;
		break;
	default:
		r = bright, g = p, b = q;
		break;
	}
	/* As toHexString(): each part times 255, cut down to a whole number */
	return ((uint32_t)(CLAMP(r, 0.0f, 1.0f) * 255.0f) << 16) |
	       ((uint32_t)(CLAMP(g, 0.0f, 1.0f) * 255.0f) << 8) |
	       (uint32_t)(CLAMP(b, 0.0f, 1.0f) * 255.0f);
}

/* GetColorWheelValueFromPosition(): hue and saturation at (x, y) of a wheel w by h */
static void wheel_hs(float x, float y, int32_t w, int32_t h, float *hue, float *sat)
{
	float cx = (float)(w / 2);
	float cy = (float)(h / 2);
	float dx = (x - cx) / cx;
	float dy = (y - cy) / cy;
	float d = sqrtf(dx * dx + dy * dy);

	*hue = 0.0f;
	*sat = MIN(d, 1.0f);
	if (d > 0.0f) {
		*hue = acosf(CLAMP(dx / d, -1.0f, 1.0f)) / PI_F / 2.0f;
		if (dy < 0.0f) {
			*hue = 1.0f - *hue;
		}
	}
	*hue = MIN(*hue, 1.0f);
}

/* ColourForRectAt(): the spectrum's cell x, y */
static uint32_t spectrum_rgb(int x, int y)
{
	x = CLAMP(x, 0, SPEC_X - 1);
	y = CLAMP(y, 0, SPEC_Y - 1);
	if (y < SPEC_GREYS) {
		uint32_t grey = (uint32_t)((float)x / (SPEC_X - 1) * 255.0f);

		return (grey << 16) | (grey << 8) | grey;
	}

	float hue = (float)(y - SPEC_GREYS) / SPEC_Y;

	if (x < SPEC_X / 2) { // Darker
		return hsb_rgb(hue, 1.0f, (float)x / (SPEC_X / 2));
	}
	if (x == SPEC_X / 2) {
		return hsb_rgb(hue, 1.0f, 1.0f);
	}
	return hsb_rgb(hue, 1.0f - (float)(x - (SPEC_X / 2 - 1)) / (SPEC_X / 2), 1.0f); // Lighter
}

static lv_color32_t px_of(uint32_t rgb, uint8_t alpha)
{
	return (lv_color32_t){.red = (uint8_t)(rgb >> 16),
			      .green = (uint8_t)(rgb >> 8),
			      .blue = (uint8_t)rgb,
			      .alpha = alpha};
}

/* BuildColorWheelBitmap(): outside the wheel clear, its edge smoothed */
static void wheel_fill(struct cp_image *im, float brightness)
{
	int32_t side = im->dsc.header.w;

	for (int32_t y = 0; y < side; y++) {
		for (int32_t x = 0; x < side; x++) {
			float hue, sat;
			lv_color32_t *px = &im->px[y * side + x];

			wheel_hs((float)x, (float)y, side, side, &hue, &sat);
			if (sat >= 1.0f) {
				*px = px_of(0xFFFFFF, 0);
				continue;
			}
			float a = (sat > 0.99f) ? (1.0f - sat) * 100.0f : 1.0f;

			*px = px_of(hsb_rgb(hue, sat, brightness), (uint8_t)(a * 255.0f));
		}
	}
	im->brightness = brightness;
}

static void spectrum_fill(struct cp_image *im)
{
	int32_t w = im->dsc.header.w;
	int32_t h = im->dsc.header.h;

	for (int32_t y = 0; y < h; y++) {
		for (int32_t x = 0; x < w; x++) {
			im->px[y * w + x] =
				px_of(spectrum_rgb(x * SPEC_X / w, y * SPEC_Y / h), 0xFF);
		}
	}
}

/* An image w by h, or smaller when LVGL's memory runs short; NULL if it has none to spare */
static struct cp_image *image_alloc(int32_t w, int32_t h)
{
	for (int i = 0; i <= IMAGE_SHRINKS && w >= MIN_IMAGE && h >= MIN_IMAGE; i++) {
		struct cp_image *im =
			lv_malloc(sizeof(*im) + (size_t)w * (size_t)h * sizeof(lv_color32_t));

		if (im != NULL) {
			im->dsc = (lv_image_dsc_t){
				.header =
					{
						.magic = LV_IMAGE_HEADER_MAGIC,
						.cf = LV_COLOR_FORMAT_ARGB8888,
						.w = (uint32_t)w,
						.h = (uint32_t)h,
						.stride = (uint32_t)w * sizeof(lv_color32_t),
					},
				.data_size = (uint32_t)(w * h * sizeof(lv_color32_t)),
				.data = (const uint8_t *)im->px,
			};
			if (i > 0) {
				LOG_WRN("Colour picker drawn at 1/%d size: "
					"CONFIG_LV_Z_MEM_POOL_SIZE",
					1 << i);
			}
			return im;
		}
		w /= 2;
		h /= 2;
	}
	LOG_WRN("No memory for a colour picker's image: CONFIG_LV_Z_MEM_POOL_SIZE");
	return NULL;
}

static float brightness(const struct dashio_display_widget_ctx *ctx)
{
	return (ctx->state->has & HAS_BRIGHT) ? (float)ctx->state->values[CP_BRIGHT] : 1.0f;
}

/* The pick, two floats kept in one of the state's values */
static void pick_get(const struct dashio_display_widget_ctx *ctx, float *a, float *b)
{
	float two[2];

	memcpy(two, &ctx->state->values[CP_PICK], sizeof(two));
	*a = two[0];
	*b = two[1];
}

static void pick_set(const struct dashio_display_widget_ctx *ctx, float a, float b)
{
	float two[2] = {a, b};

	BUILD_ASSERT(sizeof(two) <= sizeof(double));
	memcpy(&ctx->state->values[CP_PICK], two, sizeof(two));
	ctx->state->has |= HAS_PICK;
}

/* The picked colour: on the wheel, at its brightness; on the spectrum, its cell's */
static uint32_t picked_rgb(const struct dashio_display_widget_ctx *ctx)
{
	float a, b;

	pick_get(ctx, &a, &b);
	if (ctx->control->params.color_picker.spectrum) {
		return spectrum_rgb((int)(a * SPEC_X), (int)(b * SPEC_Y));
	}
	return hsb_rgb(a, b, brightness(ctx));
}

static void cp_send(const struct dashio_display_widget_ctx *ctx)
{
	char hex[8];

	snprintf(hex, sizeof(hex), "#%06x", (unsigned int)ctx->state->values[CP_COLOR]);
	(void)dashio_display_send_control("CLR", ctx->control, hex);
}

/* A colour picked: the control takes it, the circle shows it, and it's sent unless held back */
static void cp_picked(const struct dashio_display_widget_ctx *ctx, bool ended)
{
	ctx->state->values[CP_COLOR] = picked_rgb(ctx);
	ctx->state->has |= HAS_COLOR | HAS_CIRCLE;
	lv_obj_invalidate(ctx->area);
	if (ended || !ctx->control->params.color_picker.send_on_release) {
		cp_send(ctx);
	}
}

/* Drawing */

static lv_obj_t *colours_obj(const struct dashio_display_widget_ctx *ctx)
{
	return lv_obj_get_child(ctx->area, 0);
}

/* The control filled with its colour */
static void cp_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	lv_area_t a;

	if (ctx->state->has & HAS_COLOR) {
		lv_obj_get_coords(ctx->area, &a);
		dashio_draw_rect(lv_event_get_layer(e), &a, 0, 0,
				 lv_color_hex((uint32_t)ctx->state->values[CP_COLOR]),
				 LV_OPA_COVER);
	}
}

/* The brightness slider: its box, ticks down both sides and the knob */
static void slider_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			const lv_area_t *box, bool across)
{
	float len = (float)(across ? lv_area_get_width(box) : lv_area_get_height(box)) / ctx->pt;
	float gap = KNOB_LEN / 2.0f; // The ticks' ends
	int ticks = (int)(len / gap) / 4;
	int32_t tick = dashio_display_px(ctx, KNOB_R);
	int32_t line = dashio_display_px(ctx, KNOB_LINE);
	float b = brightness(ctx);

	dashio_draw_rect(layer, box, dashio_display_px(ctx, BOX_R), 0, ctx->fill, LV_OPA_COVER);
	dashio_draw_rect(layer, box, dashio_display_px(ctx, BOX_R),
			 MAX(dashio_display_px(ctx, 1), 1), ctx->color, LV_OPA_COVER);
	for (int i = 0; ticks > 0 && i <= ticks; i++) {
		float at = ((len - 2 * gap) * i / ticks + gap) * ctx->pt;

		if (across) {
			float x = box->x1 + at;

			dashio_draw_line(layer, x, box->y1, x, box->y1 + tick, 1, ctx->color,
					 LV_OPA_COVER, false);
			dashio_draw_line(layer, x, box->y2 + 1 - tick, x, box->y2 + 1, 1,
					 ctx->color, LV_OPA_COVER, false);
		} else {
			float y = box->y1 + at;

			dashio_draw_line(layer, box->x1, y, box->x1 + tick, y, 1, ctx->color,
					 LV_OPA_COVER, false);
			dashio_draw_line(layer, box->x2 + 1 - tick, y, box->x2 + 1, y, 1,
					 ctx->color, LV_OPA_COVER, false);
		}
	}

	/* The knob: brighter up, or to the right */
	int32_t knob_len = dashio_display_px(ctx, KNOB_LEN);
	int32_t knob_w = dashio_display_px(ctx, SLIDER_W);
	lv_area_t k;

	if (across) {
		int32_t x = box->x1 + (int32_t)lroundf((lv_area_get_width(box) - knob_len) * b);

		k = dashio_draw_area(x, box->y1 + (lv_area_get_height(box) - knob_w) / 2, knob_len,
				     knob_w);
	} else {
		int32_t y = box->y1 +
			    (int32_t)lroundf((lv_area_get_height(box) - knob_len) * (1.0f - b));

		k = dashio_draw_area(box->x1 + (lv_area_get_width(box) - knob_w) / 2, y, knob_w,
				     knob_len);
	}
	lv_area_t in = {k.x1 + line / 2, k.y1 + line / 2, k.x2 - line / 2, k.y2 - line / 2};
	int32_t r = dashio_display_px(ctx, KNOB_R);

	dashio_draw_rect(layer, &in, r, 0, ctx->color, KNOB_OPA);
	dashio_draw_rect(layer, &in, r, line, ctx->color, LV_OPA_COVER);
	if (across) {
		float x = (k.x1 + k.x2 + 1) / 2.0f;

		dashio_draw_line(layer, x, k.y1 + r, x, k.y2 + 1 - r, 1, ctx->color, LV_OPA_COVER,
				 false);
	} else {
		float y = (k.y1 + k.y2 + 1) / 2.0f;

		dashio_draw_line(layer, k.x1 + r, y, k.x2 + 1 - r, y, 1, ctx->color, LV_OPA_COVER,
				 false);
	}
}

/* The circle where the colour was picked, filled with it */
static void circle_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			const struct cp_geom *g, const lv_area_t *a)
{
	float pa, pb;
	float x, y;

	pick_get(ctx, &pa, &pb);
	if (ctx->control->params.color_picker.spectrum) {
		x = g->colours.x1 + CLAMP(pa, 0.0f, 1.0f) * lv_area_get_width(&g->colours);
		y = g->colours.y1 + CLAMP(pb, 0.0f, 1.0f) * lv_area_get_height(&g->colours);
	} else {
		float rw = lv_area_get_width(&g->wheel) / 2.0f;
		float rh = lv_area_get_height(&g->wheel) / 2.0f;

		x = g->wheel.x1 + rw + pb * rw * cosf(2.0f * PI_F * pa);
		y = g->wheel.y1 + rh + pb * rh * sinf(2.0f * PI_F * pa);
	}

	float radius = (EDGE - CIRCLE_LINE) * ctx->pt;
	float sx, sy;

	dashio_draw_pixel_scale(&sx, &sy);
	dashio_draw_ellipse(layer, a->x1 + x, a->y1 + y, radius * sx, radius * sy, 0,
			    lv_color_hex((uint32_t)ctx->state->values[CP_COLOR]), LV_OPA_COVER);
	dashio_draw_ellipse(layer, a->x1 + x, a->y1 + y, radius * sx, radius * sy,
			    dashio_display_px(ctx, CIRCLE_LINE), ctx->color, LV_OPA_COVER);
}

/* Over the wheel or spectrum: the slider and the circle */
static void cp_draw_post(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	struct cp_geom g = cp_geom(ctx);
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);
	if (!ctx->control->params.color_picker.spectrum) {
		lv_area_t box = g.slider;

		lv_area_move(&box, a.x1, a.y1);
		slider_draw(layer, ctx, &box, g.across);
	}
	if (ctx->state->has & HAS_CIRCLE) {
		circle_draw(layer, ctx, &g, &a);
	}
}

/* The wheel and its outline, or the spectrum, in the colours' object */
static void colours_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	lv_obj_t *obj = lv_event_get_target_obj(e);
	struct cp_image *im = lv_obj_get_user_data(obj);
	lv_layer_t *layer = lv_event_get_layer(e);
	bool spectrum = ctx->control->params.color_picker.spectrum;
	struct cp_geom g = cp_geom(ctx);
	lv_draw_image_dsc_t dsc;
	lv_area_t a;
	lv_area_t at;

	lv_obj_get_coords(obj, &a);
	if (spectrum) {
		at = a;
	} else {
		at = dashio_draw_area(a.x1 + g.wheel.x1 - g.colours.x1,
				      a.y1 + g.wheel.y1 - g.colours.y1, lv_area_get_width(&g.wheel),
				      lv_area_get_height(&g.wheel));
	}
	if (im != NULL) {
		if (!spectrum && im->brightness != brightness(ctx)) {
			wheel_fill(im, brightness(ctx));
		}
		lv_draw_image_dsc_init(&dsc);
		dsc.src = &im->dsc;
		dsc.scale_x = lv_area_get_width(&at) * LV_SCALE_NONE / (int32_t)im->dsc.header.w;
		dsc.scale_y = lv_area_get_height(&at) * LV_SCALE_NONE / (int32_t)im->dsc.header.h;
		dsc.pivot.x = 0;
		dsc.pivot.y = 0;
		dsc.antialias = !spectrum; // The spectrum's cells sharp, as the app's
		if (spectrum) {
			dsc.clip_radius = dashio_display_px(ctx, BOX_R);
		}
		lv_area_t src = {.x1 = at.x1,
				 .y1 = at.y1,
				 .x2 = at.x1 + (int32_t)im->dsc.header.w - 1,
				 .y2 = at.y1 + (int32_t)im->dsc.header.h - 1};

		lv_draw_image(layer, &dsc, &src);
	}
	if (!spectrum) { // DrawWheelBorder()
		dashio_draw_ellipse(layer, (at.x1 + at.x2 + 1) / 2.0f, (at.y1 + at.y2 + 1) / 2.0f,
				    lv_area_get_width(&at) / 2.0f, lv_area_get_height(&at) / 2.0f,
				    MAX(dashio_display_px(ctx, 1), 1), ctx->color, LV_OPA_COVER);
	}
}

/* Touch */

/* On the wheel or spectrum: the colour under the finger */
static void colours_touched(const struct dashio_display_widget_ctx *ctx, bool ended)
{
	struct cp_geom g = cp_geom(ctx);
	lv_point_t p;
	lv_area_t a;

	lv_indev_get_point(lv_indev_active(), &p);
	lv_obj_get_coords(colours_obj(ctx), &a);
	if (ctx->control->params.color_picker.spectrum) {
		pick_set(ctx, CLAMP((float)(p.x - a.x1) / lv_area_get_width(&a), 0.0f, 0.9999f),
			 CLAMP((float)(p.y - a.y1) / lv_area_get_height(&a), 0.0f, 0.9999f));
	} else {
		float hue, sat;

		wheel_hs((float)(p.x - a.x1 - (g.wheel.x1 - g.colours.x1)),
			 (float)(p.y - a.y1 - (g.wheel.y1 - g.colours.y1)),
			 lv_area_get_width(&g.wheel), lv_area_get_height(&g.wheel), &hue, &sat);
		pick_set(ctx, hue, sat);
	}
	cp_picked(ctx, ended);
}

static void colours_pressing(lv_event_t *e)
{
	colours_touched(dashio_display_event_ctx(e), false);
}

static void colours_released(lv_event_t *e)
{
	colours_touched(dashio_display_event_ctx(e), true);
}

/* A new brightness: the wheel redrawn, and the colour picked on it changed */
static void bright_set(const struct dashio_display_widget_ctx *ctx, float b, bool ended)
{
	ctx->state->values[CP_BRIGHT] = CLAMP(b, 0.0f, 1.0f);
	ctx->state->has |= HAS_BRIGHT;
	lv_obj_invalidate(ctx->area);
	if (ctx->state->has & HAS_PICK) {
		cp_picked(ctx, ended);
	}
}

/* On the slider: the knob to the finger */
static void slider_touched(const struct dashio_display_widget_ctx *ctx, lv_obj_t *obj, bool ended)
{
	struct cp_geom g = cp_geom(ctx);
	float knob = KNOB_LEN * ctx->pt;
	lv_point_t p;
	lv_area_t a;
	float b;

	lv_indev_get_point(lv_indev_active(), &p);
	lv_obj_get_coords(obj, &a);
	if (g.across) {
		b = (p.x - a.x1 - knob / 2) / (lv_area_get_width(&a) - knob);
	} else {
		b = 1.0f - (p.y - a.y1 - knob / 2) / (lv_area_get_height(&a) - knob);
	}
	bright_set(ctx, b, ended);
}

static void slider_pressing(lv_event_t *e)
{
	slider_touched(dashio_display_event_ctx(e), lv_event_get_target_obj(e), false);
}

static void slider_released(lv_event_t *e)
{
	slider_touched(dashio_display_event_ctx(e), lv_event_get_target_obj(e), true);
}

/* Keys: left and right the hue (along the spectrum), up and down the brightness (up it) */
static void cp_key(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	bool spectrum = ctx->control->params.color_picker.spectrum;
	uint32_t key = lv_event_get_key(e);
	float a = spectrum ? 0.5f : 0.0f;
	float b = spectrum ? 0.5f : 1.0f;
	float step = (float)KEY_STEP;

	if (ctx->state->has & HAS_PICK) {
		pick_get(ctx, &a, &b);
	}
	switch (key) {
	case LV_KEY_RIGHT:
	case LV_KEY_LEFT:
		a += (key == LV_KEY_RIGHT) ? step : -step;
		a = spectrum ? CLAMP(a, 0.0f, 0.9999f) : a - floorf(a);
		break;
	case LV_KEY_UP:
	case LV_KEY_DOWN:
		if (!spectrum) {
			if (!(ctx->state->has & HAS_PICK)) {
				pick_set(ctx, a, b);
			}
			bright_set(ctx, brightness(ctx) + ((key == LV_KEY_UP) ? step : -step),
				   true);
			return;
		}
		b = CLAMP(b + ((key == LV_KEY_DOWN) ? step : -step), 0.0f, 0.9999f);
		break;
	default:
		return;
	}
	pick_set(ctx, a, b);
	cp_picked(ctx, true);
}

static void colours_deleted(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_target_obj(e);

	lv_free(lv_obj_get_user_data(obj));
	lv_obj_set_user_data(obj, NULL);
}

static lv_obj_t *part_create(const struct dashio_display_widget_ctx *ctx, const lv_area_t *at,
			     lv_event_cb_t pressing, lv_event_cb_t released)
{
	lv_obj_t *obj = lv_obj_create(ctx->area);

	lv_obj_remove_style_all(obj);
	lv_obj_set_pos(obj, at->x1, at->y1);
	lv_obj_set_size(obj, lv_area_get_width(at), lv_area_get_height(at));
	dashio_lv_set_scrollable(obj, false);
	dashio_lv_set_clickable(obj, true);
	lv_obj_add_event_cb(obj, pressing, LV_EVENT_PRESSED, (void *)ctx);
	lv_obj_add_event_cb(obj, pressing, LV_EVENT_PRESSING, (void *)ctx);
	lv_obj_add_event_cb(obj, released, LV_EVENT_RELEASED, (void *)ctx);
	return obj;
}

static void cp_create(const struct dashio_display_widget_ctx *ctx)
{
	bool spectrum = ctx->control->params.color_picker.spectrum;
	struct cp_geom g = cp_geom(ctx);
	lv_obj_t *colours = part_create(ctx, &g.colours, colours_pressing, colours_released);
	struct cp_image *im;

	/* The wheel a pixel a point, as the app draws it (no more than the screen's pixels); the
	 * spectrum a pixel a cell
	 */
	if (spectrum) {
		im = image_alloc(SPEC_X, SPEC_Y);
		if (im != NULL) {
			spectrum_fill(im);
		}
	} else {
		int32_t side = lv_area_get_width(&g.wheel);

		side = (ctx->pt > 1.0f) ? (int32_t)((float)side / ctx->pt) : side;
		im = image_alloc(side, side);
		if (im != NULL) {
			wheel_fill(im, brightness(ctx));
		}
	}
	lv_obj_set_user_data(colours, im);
	lv_obj_add_event_cb(colours, colours_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	lv_obj_add_event_cb(colours, colours_deleted, LV_EVENT_DELETE, NULL);
	if (!spectrum) {
		(void)part_create(ctx, &g.slider, slider_pressing, slider_released);
	}

	lv_obj_add_event_cb(ctx->area, cp_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	lv_obj_add_event_cb(ctx->area, cp_draw_post, LV_EVENT_DRAW_POST, (void *)ctx);
	lv_obj_add_event_cb(ctx->area, cp_key, LV_EVENT_KEY, (void *)ctx);
	join_group(ctx->area);
	dashio_display_focus_style(ctx->area);
}

/* The device's colour: the control takes it, and the slider its brightness */
static void cp_update(const struct dashio_display_widget_ctx *ctx,
		      const struct dashio_display_msg *msg)
{
	struct dashio_display_widget_state *st = ctx->state;
	lv_obj_t *colours = colours_obj(ctx);
	lv_color32_t c;

	if (msg->num_fields < 2 || (colours != NULL && held(colours))) {
		return;
	}
	c = lv_color_to_32(dashio_display_msg_color(msg->fields[1], lv_color_black()), 0xFF);
	if (!lv_color_eq(dashio_display_msg_color(msg->fields[1], lv_color_white()),
			 lv_color_make(c.red, c.green, c.blue))) {
		st->has &= ~(HAS_COLOR | HAS_CIRCLE); // Not a colour: clear, as the app shows it
		lv_obj_invalidate(ctx->area);
		return;
	}
	st->values[CP_COLOR] = ((uint32_t)c.red << 16) | ((uint32_t)c.green << 8) | c.blue;
	st->values[CP_BRIGHT] = MAX(c.red, MAX(c.green, c.blue)) / 255.0;
	st->has = (st->has | HAS_COLOR | HAS_BRIGHT) & ~HAS_CIRCLE;
	lv_obj_invalidate(ctx->area);
}

DASHIO_DISPLAY_WIDGET_DEFINE(color_picker, DASHIO_CONTROL_COLOR, cp_create, cp_update);
