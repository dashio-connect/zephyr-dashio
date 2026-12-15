/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * What the files of the controls the screen draws share (dashio_display_dial.c and the others):
 * the app's proportions and colours they have in common, and small helpers. Each control type
 * is in a file of its own, built when its CONFIG_DASHIO_DISPLAY_<type> option is on.
 */

#ifndef DASHIO_DISPLAY_SHARED_H
#define DASHIO_DISPLAY_SHARED_H

#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_widget.h"

#define KEY_STEP 0.05 // A key or an encoder's click: 5% of the range

/* Being dragged: the device's values wait until it's let go */
static inline bool held(lv_obj_t *obj)
{
	return lv_obj_has_state(obj, LV_STATE_PRESSED);
}

/* Join the group keys and encoders move between, if not in it already */
static inline void join_group(lv_obj_t *obj)
{
	if (lv_group_get_default() != NULL && lv_obj_get_group(obj) == NULL) {
		lv_group_add_obj(lv_group_get_default(), obj);
	}
}

#define DIAL_FADE_OPA 153 // The minimum and maximum's colour, at 0.6
#define GREY_OPA      77  // No value: the fill's contrasting colour at 0.3
#define SMALL_FONT    10.0f
#define UNITS_SIZE    0.6f // Units' size, of the value's
#define TEXT_SCALE    0.8f // Text's height and width, of the border's (TEXT_*_SCALE_FACTOR)
#define BORDER_PT     2.0f // The frame's border, in points
#define TAP_MIN_FONT  8.0f // Points: the smallest text the app draws in a control

/* The fraction of the way from min to max, unclamped */
static inline float dial_fraction(double value, float min, float max)
{
	return (max > min) ? (float)((value - (double)min) / ((double)max - (double)min)) : 0.0f;
}

/* A label centred on (x, y), w wide and h high, aligned in it */
static inline void dial_label(lv_layer_t *layer, float x, float y, float w, float h,
			      const char *text, const lv_font_t *font, lv_color_t color,
			      lv_opa_t opa, lv_text_align_t align)
{
	lv_area_t at = dashio_draw_area((int32_t)(x - w / 2), (int32_t)(y - h / 2), (int32_t)w,
					(int32_t)h);

	dashio_draw_text(layer, &at, text, font, color, opa, align);
}

/*
 * The app's border, which its text is sized by: the area, the border round it and the title box.
 * The view's grid cells (xGridSize, yGridSize) limit text against the border.
 */
static inline float border_w(const struct dashio_display_widget_ctx *ctx)
{
	return (float)ctx->width + 2.0f * BORDER_PT * ctx->pt;
}

static inline float border_h(const struct dashio_display_widget_ctx *ctx)
{
	return (float)ctx->height + 2.0f * BORDER_PT * ctx->pt + (float)ctx->title_h;
}

/* The view's area: the frame's parent, the area's grandparent */
static inline lv_obj_t *view_of(const struct dashio_display_widget_ctx *ctx)
{
	return lv_obj_get_parent(lv_obj_get_parent(ctx->area));
}

/* GetDrawingTextWidth: 0.8 of the border, at least half a grid cell in from it */
static inline float text_width(const struct dashio_display_widget_ctx *ctx)
{
	float bw = border_w(ctx);
	float grid = (float)lv_obj_get_content_width(view_of(ctx)) /
		     (float)MAX(ctx->view->grid_columns, 1);

	return MIN(bw * TEXT_SCALE, bw - grid / 2.0f);
}

/* GetDrawingTextHeight: the same upright, less the title box */
static inline float text_height(const struct dashio_display_widget_ctx *ctx)
{
	float bh = border_h(ctx);
	float grid = (float)lv_obj_get_content_height(view_of(ctx)) /
		     (float)MAX(ctx->view->grid_rows, 1);

	return MIN(bh * TEXT_SCALE, bh - grid / 2.0f) - (float)ctx->title_h;
}

/* The largest font the view allows (ctrlMaxFontSize), in pixels */
static inline float max_font(const struct dashio_display_widget_ctx *ctx)
{
	return (float)ctx->view->ctrl_max_font_size * ctx->pt;
}

/* A kept message's fields after the control ID: the first in buf, the second's start, or NULL */
static inline const char *kept_field(const char *kept, char *buf, size_t size)
{
	const char *field = strchr(kept, '\t');
	const char *next;

	buf[0] = '\0';
	if (field == NULL) {
		return NULL;
	}
	field++;
	snprintf(buf, size, "%.*s", (int)strcspn(field, "\t"), field);
	next = strchr(field, '\t');
	return (next != NULL) ? next + 1 : NULL;
}

static inline lv_text_align_t text_align(uint8_t align)
{
	switch (align) {
	case DASHIO_DISPLAY_ALIGN_LEFT:
		return LV_TEXT_ALIGN_LEFT;
	case DASHIO_DISPLAY_ALIGN_RIGHT:
		return LV_TEXT_ALIGN_RIGHT;
	default:
		return LV_TEXT_ALIGN_CENTER;
	}
}

/* Button, Menu and ButtonGroup: drawn as the app draws them (dashio_display_tap.c) */

enum tap_icon {
	TAP_ICON_NONE,
	TAP_ICON_SWITCH, // Drawn as a switch
	TAP_ICON_DOT,    // Drawn, but the text stays centred, as the app does
	TAP_ICON_SHOWN,
};

struct tappable {
	int icon; // dashio_display_icon_find()
	const char *text;
	lv_color_t color; // Basic: the icon and text; highlight: the shape
	lv_opa_t opa;
	lv_color_t ink; // Highlight: the icon and text
	bool highlight;
	bool outline;                   // The highlight outlined, not filled
	lv_color_t on_color, off_color; // A switch's track and knob
	bool on;
};

/* A Button, Menu or ButtonGroup, t, in a: its icon, text and highlight */
void dashio_display_tappable_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
				  const lv_area_t *a, const struct tappable *t);

/* Draw with draw, send with clicked, and join the keys' group */
void dashio_display_tappable_create(const struct dashio_display_widget_ctx *ctx, lv_event_cb_t draw,
				    lv_event_cb_t clicked);

#endif /* DASHIO_DISPLAY_SHARED_H */
