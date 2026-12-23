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

/*
 * A widget's values, kept so its drawing can be redone at any time: what the device last sent, and
 * whether each has come
 */
#define DASHIO_DISPLAY_WIDGET_VALUES 3
struct dashio_display_widget_state {
	double values[DASHIO_DISPLAY_WIDGET_VALUES];
	uint8_t has; // A bit for each value the device has sent
	bool na;     // The last message was NA (or not a number): drawn greyed out
};

/* What a widget draws with: the control, its view's colours, and the area for it */
struct dashio_display_widget_ctx {
	const struct dashio_display_control *control;
	const struct dashio_display_view *view;
	lv_obj_t *area;        // The control's area, inside its frame; the widget draws in it
	int32_t width;         // The area's size: LVGL hasn't laid it out yet when a widget's
	int32_t height;        // create() runs
	int32_t title_h;       // The title box's height, 0 for none
	const lv_font_t *font; // For the control's value, fitted to the area
	lv_color_t color;      // The view's control colour (foreground)
	lv_color_t tap;        // What can be tapped: the view's tap colour, else the control colour
	lv_color_t fill;       // The frame's fill, the view's control background
	float pt;              // Pixels to one of the app's points
	struct dashio_display_widget_state *state;
	bool cell; // A row widget drawn as a cell of a ButtonGroup's grid
};

struct dashio_display_widget {
	dashio_controls_t type;
	/* Draw the control in ctx->area */
	void (*create)(const struct dashio_display_widget_ctx *ctx);
	/* Show a message for the control: its type may be the control's second one (KBDL, BAR,
	 * TXTC) */
	void (*update)(const struct dashio_display_widget_ctx *ctx,
		       const struct dashio_display_msg *msg);
	/* A row's height in points (DASHIO_DISPLAY_ROW_DEFINE); NULL for a control in a view */
	float (*row_height)(const struct dashio_display_control *c);
	/* Drawn with circles: kept round on a screen whose pixels aren't square
	 * (CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT), by drawing it larger one way for LVGL to scale
	 * back. Its touch handlers read lv_indev_get_point() through dashio_display_touch_point().
	 */
	bool round;
};

#define DASHIO_DISPLAY_WIDGET_DEFINE(_name, _type, _create, _update)                               \
	static const STRUCT_SECTION_ITERABLE(dashio_display_widget,                                \
					     dashio_display_widget_##_name) = {                    \
		.type = (_type), .create = (_create), .update = (_update)}

/* A widget drawn with circles (see round above) */
#define DASHIO_DISPLAY_ROUND_WIDGET_DEFINE(_name, _type, _create, _update)                         \
	static const STRUCT_SECTION_ITERABLE(dashio_display_widget,                                \
					     dashio_display_widget_##_name) = {                    \
		.type = (_type), .create = (_create), .update = (_update), .round = true}

/*
 * A control as a row of an open Menu or ButtonGroup, as the app's pop-up shows it: _height
 * returns the row's height in the app's points
 */
#define DASHIO_DISPLAY_ROW_DEFINE(_name, _type, _height, _create, _update)                         \
	static const STRUCT_SECTION_ITERABLE(                                                      \
		dashio_display_widget, dashio_display_row_##_name) = {.type = (_type),             \
								      .create = (_create),         \
								      .update = (_update),         \
								      .row_height = (_height)}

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

/* Open a Menu's or ButtonGroup's controls in a pop-up over the view, once LVGL has run */
void dashio_display_open(const struct dashio_display_control *container);

/* Open a Selector's list in a pop-up (over the open Menu, if one is): picking an item sends it */
void dashio_display_choose(const struct dashio_display_control *selector);

/*
 * A control's last message, fields tab separated (the control ID first), or "" for none: slot 0
 * for its own type, 1 for its second (KBDL, BAR, TXTC)
 */
const char *dashio_display_kept(const struct dashio_display_control *c, size_t slot);

/* Replace a kept message, as if the device had sent it: fields tab separated, ID first */
void dashio_display_keep(const struct dashio_display_control *c, size_t slot, const char *fields);

/*
 * Open a TextBox's input: a pop-up with the text and a keyboard, the keys its keyboard type
 * takes. Sent when its Enter key is pressed.
 */
void dashio_display_enter_text(const struct dashio_display_control *text);

/*
 * Keep a Chart line's message in its lines (dashio_display_chart.c): kept whether or not the
 * Chart is shown, as the app keeps them
 */
void dashio_display_chart_store(const struct dashio_display_control *c,
				const struct dashio_display_msg *msg);

/* Keep a Time Graph's points from its message, for when it's drawn */
void dashio_display_time_graph_store(const struct dashio_display_control *c,
				     const struct dashio_display_msg *msg);

/* Keep an Event Log's event from its message, for when it's drawn (dashio_display_event_log.c) */
void dashio_display_event_log_store(const struct dashio_display_control *c,
				    const struct dashio_display_msg *msg);

/* A Table's rows as the layout's row headings: at start, and when the device clears them */
void dashio_display_table_reset(const struct dashio_display_control *c);

/* Keep a Table's row from its message, or clear it or them all (dashio_display_table.c) */
void dashio_display_table_store(const struct dashio_display_control *c,
				const struct dashio_display_msg *msg);

/*
 * An event's text, as an Event Log's card shows it, from the top of a, wrapped at its width:
 * "Time: ...", "Device: ..." and its first line in font, its other lines in body. Returns how high
 * it is; layer NULL only measures it.
 */
int32_t dashio_display_event_draw(lv_layer_t *layer, const lv_area_t *a,
				  const struct dashio_display_event *ev, const lv_font_t *font,
				  const lv_font_t *body, lv_color_t color);

/* Open an Event Log's events in the app's Events pop-up, once LVGL is done with the tap */
void dashio_display_event_list(const struct dashio_display_control *log);

/* The widget a control's event is for: the ctx given as the event's user data */
static inline const struct dashio_display_widget_ctx *dashio_display_event_ctx(lv_event_t *e)
{
	return lv_event_get_user_data(e);
}

/*
 * Where the finger is, in obj's own coordinates before LVGL scales a round widget's area
 * (CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT): what lv_indev_get_point() gives, for a round widget
 */
void dashio_display_touch_point(const lv_obj_t *obj, lv_point_t *p);

/* Outline obj when keys or an encoder focus it, for an object without LVGL's theme */
void dashio_display_focus_style(lv_obj_t *obj);

/* The Dash app's colour for a palette index, or fallback for none or a bad index */
lv_color_t dashio_display_color(dashio_display_color_t color, lv_color_t fallback);

/*
 * The colour a message gives, as the app's FindColour() reads it: "#RRGGBB", a palette name
 * ("Orange Red", any case, spaces and "grey" allowed) or a palette index ("44"); else fallback
 */
lv_color_t dashio_display_msg_color(const char *color, lv_color_t fallback);

/* The largest of the screen's fonts no taller than height pixels (the smallest if none is) */
const lv_font_t *dashio_display_font(int32_t height);

/*
 * The largest of the screen's fonts no larger than size pixels, as the app sizes its fonts (the
 * smallest if none is)
 */
const lv_font_t *dashio_display_font_size(int32_t size);

/*
 * The font of size (pixels), or of a smaller size to fit text in width, scaled as the app's
 * adjustsFontSizeToFitWidth does
 */
const lv_font_t *dashio_display_fit_font(const char *text, float size, int32_t width);

/* The app's points in pixels */
static inline int32_t dashio_display_px(const struct dashio_display_widget_ctx *ctx, float points)
{
	return (int32_t)(points * ctx->pt + 0.5f);
}

/* A colour that stands out on c, black or white, as the app's getBWContrastingColour() */
lv_color_t dashio_display_contrast(lv_color_t c);

#define DASHIO_DISPLAY_NO_ICON      (-1) // "None" or ""
#define DASHIO_DISPLAY_UNKNOWN_ICON (-2) // A name the app doesn't know

/*
 * The app's icon a name means, its index in dashio_display_icon_names[]: matched without spaces
 * or case, or by the index itself
 */
int dashio_display_icon_find(const char *name);

/*
 * An icon, size pixels across, centred on (cx, cy), in color. The build made it at the size
 * it's drawn; at another size (an icon the device names) the nearest is scaled. Returns false if
 * the build didn't make the icon.
 */
bool dashio_display_icon_draw(lv_layer_t *layer, int icon, int32_t cx, int32_t cy, int32_t size,
			      lv_color_t color, lv_opa_t opa);

/* The same, turned degrees clockwise about its centre */
bool dashio_display_icon_draw_turned(lv_layer_t *layer, int icon, int32_t cx, int32_t cy,
				     int32_t size, float degrees, lv_color_t color, lv_opa_t opa);

/* value, parsed: false for "na" or anything not a number */
bool dashio_display_parse_float(const char *text, float *value);

/* The same as a double, for a value shown as a number: the app shows the text's own digits */
bool dashio_display_parse_double(const char *text, double *value);

/* value with precision decimals (0 to 6), and units after it if there are any */
void dashio_display_format(char *buf, size_t size, float value, uint8_t precision,
			   const char *units);

#endif /* DASHIO_DISPLAY_WIDGET_H */
