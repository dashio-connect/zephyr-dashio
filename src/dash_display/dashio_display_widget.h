/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The screen's widgets: one for each control type it draws, registered with
 * DASHIO_DISPLAY_WIDGET_DEFINE(). The view draws each control's frame (background, border, title)
 * and gives the widget the area inside it; the widget draws the control there, and shows each
 * message for it. A widget owns what its control's messages mean.
 */

#ifndef DASHIO_DISPLAY_WIDGET_H
#define DASHIO_DISPLAY_WIDGET_H

#include <lvgl.h>
#include <zephyr/sys/iterable_sections.h>

#include "dashio_display_layout.h"
#include "dashio_display_msg.h"

/* What a widget draws with: the control, its view's colours, and the area for it */
struct dashio_display_widget_ctx {
	const struct dashio_display_control *control;
	const struct dashio_display_view *view;
	lv_obj_t *area;        // The control's area, inside its frame; the widget draws in it
	int32_t width;         // The area's size: LVGL hasn't laid it out yet when a widget's
	int32_t height;        // create() runs
	const lv_font_t *font; // For the control's value, fitted to the area
	lv_color_t color;      // The view's control colour (foreground)
};

struct dashio_display_widget {
	dashio_controls_t type;
	/* Draw the control in ctx->area */
	void (*create)(const struct dashio_display_widget_ctx *ctx);
	/* Show a message for the control: its type may be the control's second one (KBDL, BAR,
	 * TXTC) */
	void (*update)(const struct dashio_display_widget_ctx *ctx,
		       const struct dashio_display_msg *msg);
};

#define DASHIO_DISPLAY_WIDGET_DEFINE(_name, _type, _create, _update)                               \
	static const STRUCT_SECTION_ITERABLE(dashio_display_widget,                                \
					     dashio_display_widget_##_name) = {                    \
		.type = (_type), .create = (_create), .update = (_update)}

/*
 * LVGL 9.6 replaced lv_obj_add_flag() and lv_obj_remove_flag() with a setter for each flag; NCS's
 * LVGL (9.5) has only the old calls
 */
#if LVGL_VERSION_MAJOR > 9 || (LVGL_VERSION_MAJOR == 9 && LVGL_VERSION_MINOR >= 6)
#define dashio_lv_set_hidden(obj, en)     lv_obj_set_hidden(obj, en)
#define dashio_lv_set_clickable(obj, en)  lv_obj_set_clickable(obj, en)
#define dashio_lv_set_scrollable(obj, en) lv_obj_set_scrollable(obj, en)
#else
static inline void dashio_lv_set_flag(lv_obj_t *obj, lv_obj_flag_t flag, bool en)
{
	if (en) {
		lv_obj_add_flag(obj, flag);
	} else {
		lv_obj_remove_flag(obj, flag);
	}
}
#define dashio_lv_set_hidden(obj, en)     dashio_lv_set_flag(obj, LV_OBJ_FLAG_HIDDEN, en)
#define dashio_lv_set_clickable(obj, en)  dashio_lv_set_flag(obj, LV_OBJ_FLAG_CLICKABLE, en)
#define dashio_lv_set_scrollable(obj, en) dashio_lv_set_flag(obj, LV_OBJ_FLAG_SCROLLABLE, en)
#endif

/*
 * Send the device a message from the screen, as the Dash app would: "<type>\t<id>" and, if value
 * isn't NULL, "\t<value>". The device's reply comes back as a message like any other.
 */
int dashio_display_send_control(const char *type_name, const struct dashio_display_control *c,
				const char *value);

/* Send a float value: "SLDR\t<id>\t42.5" */
int dashio_display_send_float(const char *type_name, const struct dashio_display_control *c,
			      float value);

/* Open a Menu's or ButtonGroup's controls in a panel over the view, once LVGL has run */
void dashio_display_open(const struct dashio_display_control *container);

/* The widget a control's event is for: the ctx given as the event's user data */
static inline const struct dashio_display_widget_ctx *dashio_display_event_ctx(lv_event_t *e)
{
	return lv_event_get_user_data(e);
}

/* Outline obj when keys or an encoder focus it, for an object without LVGL's theme */
void dashio_display_focus_style(lv_obj_t *obj);

/* The Dash app's colour for a palette index, or fallback for none or a bad index */
lv_color_t dashio_display_color(dashio_display_color_t color, lv_color_t fallback);

/* The colour a message gives by its palette index ("44"), or fallback */
lv_color_t dashio_display_msg_color(const char *index, lv_color_t fallback);

/* The largest of the screen's fonts no taller than height pixels (the smallest if none is) */
const lv_font_t *dashio_display_font(int32_t height);

/* value, parsed: false for "na" or anything not a number */
bool dashio_display_parse_float(const char *text, float *value);

/* value with precision decimals (0 to 6), and units after it if there are any */
void dashio_display_format(char *buf, size_t size, float value, uint8_t precision,
			   const char *units);

#endif /* DASHIO_DISPLAY_WIDGET_H */
