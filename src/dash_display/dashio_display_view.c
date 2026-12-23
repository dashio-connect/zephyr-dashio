/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The screen's views, drawn with LVGL from the layout's tables. One view is on the screen at a
 * time: a header with its title, then its controls, each in a frame (background, border, title)
 * with its widget inside. A Menu's or ButtonGroup's controls open in a panel over the view. Only
 * the screen's thread calls these, so nothing else touches LVGL.
 *
 * A tap that changes what's on the screen (the header, a Menu) asks for it, and it's done once
 * LVGL has finished with the tap: an event's callback never deletes the objects LVGL is in.
 *
 * Keys and encoders (zephyr,lvgl-keypad-input, zephyr,lvgl-encoder-input) move between the header
 * and the controls a user can set, in an LVGL group: the view's, or an open panel's. While the
 * screen is off they have a group of their own, with just the cover that wakes it.
 *
 * A mini device view (CONFIG_DASHIO_DISPLAY_MINI) is drawn as the app's Cards screen draws it,
 * stretched to fill the screen: a title bar with the device's name, then its controls, display
 * only.
 *
 * LVGL's objects come from its pool (CONFIG_LV_Z_MEM_POOL_SIZE), whose use is logged once each
 * view or pop-up is drawn, with a warning when it nears full: LVGL can't draw without it.
 */

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/printk.h>

#include <dashio.h>
#include <dashio_display_conn.h>

#if defined(CONFIG_LV_Z_MEM_POOL_SYS_HEAP) && defined(CONFIG_SYS_HEAP_RUNTIME_STATS)
#include <lvgl_mem.h>
#define POOL_WATCHED 1
#endif

#include "dashio_display_draw.h"
#include "dashio_display_view.h"
#include "dashio_display_widget.h"

LOG_MODULE_DECLARE(dashio_display, CONFIG_DASHIO_DISPLAY_LOG_LEVEL);

#define HEADER_HEIGHT 24

#define VIEWS_ACROSS_MAX 4 // CONFIG_DASHIO_DISPLAY_VIEWS_ACROSS's range

/*
 * The app's frame around each control (CommonControl), in its points: the space between controls,
 * the border's width and corner radius, and the title box's height beyond its font
 */
#define VIEW_POINTS   390.0f // A view's width in the app on a phone (iPhone 12 to 16), upright
#define CONTROL_SPACE 6.0f
#define BORDER_WIDTH  2.0f
#define CORNER_RADIUS 6.0f
#define TITLE_EXTRA   4.2f // The title box is its font's size and this high

/* A mini device view (MiniDeviceViewSet), in its points */
#define MINI_POINTS     360.0f // A square this wide and high, title included
#define MINI_TITLE      44.0f  // Its title bar
#define MINI_TITLE_FONT 33.0f  // The device's name: LARGE_FONT_SIZE * 1.5, smaller to fit
#define MINI_TITLE_SIDE 8.0f   // ...in from the sides
#define MINI_SAME_COLOR 51     // The name's colour too near the background's (20%): contrasted

#define POOL_FULL_PERCENT 75 // LVGL's pool's most used, past which it warns: LVGL fails without it

/* A control on the screen */
struct shown {
	const struct dashio_display_widget *widget; // NULL for a type the screen doesn't draw
	struct dashio_display_widget_ctx ctx;
	struct dashio_display_widget_state state;
};

static const struct dashio_display_layout *layout = &dashio_display_layout;
static struct shown shown[CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS];
static size_t num_shown;
static size_t num_in_view; // shown[] before an open pop-up's controls

static void popups_close(void);
static uint16_t current_view; // The first view on the screen
static bool pool_report; // A view or pop-up shown: LVGL's pool's use logged once it's drawn
static lv_obj_t *mini_title; // A mini device view's title bar

/* The views on the screen side by side, from current_view on: each one's column, and its title */
static lv_obj_t *view_cols[VIEWS_ACROSS_MAX];
static lv_obj_t *header_titles[VIEWS_ACROSS_MAX];
static uint8_t num_cols = 1;
static uint16_t pop_view;    // The view of the control whose pop-ups are open
static lv_obj_t *wake_cover; // Over everything while the screen is off: the waking tap stops here

/* What keys and encoders move between: the header and the view's controls, or a pop-up's */
static lv_group_t *view_group;
static lv_group_t *sleep_group; // While the screen is off: the cover

/* What a tap asked for, done once LVGL returns */
static struct {
	int step;                                    // Views on (header)
	const struct dashio_display_control *open;   // A container to open
	bool close;                                  // The pop-up's Close button, or an item
	const struct dashio_display_control *choose; // A Selector's list to open
	const struct dashio_display_control *enter;  // A TextBox's input to open
	const struct dashio_display_control *events; // An Event Log's events to open
} pending;
static bool screen_off;
static bool covered; // wake_cover is showing

/* Give the keypads and encoders a group */
static void keys_use(lv_group_t *group)
{
	for (lv_indev_t *indev = lv_indev_get_next(NULL); indev != NULL;
	     indev = lv_indev_get_next(indev)) {
		lv_indev_type_t type = lv_indev_get_type(indev);

		if (type == LV_INDEV_TYPE_KEYPAD || type == LV_INDEV_TYPE_ENCODER) {
			lv_indev_set_group(indev, group);
		}
	}
}

/* Controls made from now on join group (the widgets that take input join the default group) */
static void group_use(lv_group_t *group)
{
	lv_group_set_default(group);
	keys_use(group);
}

/* The screen's fonts, smallest first, with their sizes (their line is about 1.1 times that) */
static const struct {
	const lv_font_t *font;
	int32_t size;
} fonts[] = {
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_8)
	{&lv_font_montserrat_8, 8},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_10)
	{&lv_font_montserrat_10, 10},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_12)
	{&lv_font_montserrat_12, 12},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_14)
	{&lv_font_montserrat_14, 14},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_16)
	{&lv_font_montserrat_16, 16},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_18)
	{&lv_font_montserrat_18, 18},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_20)
	{&lv_font_montserrat_20, 20},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_22)
	{&lv_font_montserrat_22, 22},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_24)
	{&lv_font_montserrat_24, 24},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_26)
	{&lv_font_montserrat_26, 26},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_28)
	{&lv_font_montserrat_28, 28},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_30)
	{&lv_font_montserrat_30, 30},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_32)
	{&lv_font_montserrat_32, 32},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_34)
	{&lv_font_montserrat_34, 34},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_36)
	{&lv_font_montserrat_36, 36},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_38)
	{&lv_font_montserrat_38, 38},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_40)
	{&lv_font_montserrat_40, 40},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_42)
	{&lv_font_montserrat_42, 42},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_44)
	{&lv_font_montserrat_44, 44},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_46)
	{&lv_font_montserrat_46, 46},
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_48)
	{&lv_font_montserrat_48, 48},
#endif
	{LV_FONT_DEFAULT, 0}, /* Its size from its line */
};

static int32_t font_size_of(size_t i)
{
	return (fonts[i].size != 0) ? fonts[i].size
				    : lv_font_get_line_height(fonts[i].font) * 10 / 11;
}

const lv_font_t *dashio_display_font(int32_t height)
{
	const lv_font_t *best = NULL;

	for (size_t i = 0; i < ARRAY_SIZE(fonts); i++) {
		int32_t line = lv_font_get_line_height(fonts[i].font);

		if (line <= height && (best == NULL || line > lv_font_get_line_height(best))) {
			best = fonts[i].font;
		}
	}
	return (best != NULL) ? best : fonts[0].font;
}

const lv_font_t *dashio_display_font_size(int32_t size)
{
	/*
	 * By size, as the app's are: a Montserrat's capitals are as tall as the app's system
	 * font's of the same size (its letters a little wider)
	 */
	size_t best = 0;
	size_t smallest = 0;
	int32_t best_size = -1;

	for (size_t i = 0; i < ARRAY_SIZE(fonts); i++) {
		int32_t s = font_size_of(i);

		if (s <= size && s > best_size) {
			best = i;
			best_size = s;
		}
		if (s < font_size_of(smallest)) {
			smallest = i;
		}
	}
	return fonts[(best_size < 0) ? smallest : best].font;
}

const lv_font_t *dashio_display_fit_font(const char *text, float size, int32_t width)
{
	const lv_font_t *font = dashio_display_font_size((int32_t)size);
	int32_t w = dashio_draw_text_width(text, font);

	if (w > width && w > 0) {
		/* Scaled by the ratio, then smaller until it fits */
		for (int32_t h = (int32_t)(size * (float)width / (float)w); h > 1; h--) {
			font = dashio_display_font_size(h);
			if (dashio_draw_text_width(text, font) <= width) {
				break;
			}
		}
	}
	return font;
}

lv_color_t dashio_display_contrast(lv_color_t c)
{
	return ((c.red + c.green + c.blue) / 3 > 255 * 3 / 10) ? lv_color_black()
							       : lv_color_white();
}

lv_color_t dashio_display_color(dashio_display_color_t color, lv_color_t fallback)
{
	return (color == DASHIO_DISPLAY_COLOR_NONE) ? fallback : lv_color_hex(color);
}

lv_color_t dashio_display_msg_color(const char *color, lv_color_t fallback)
{
	char name[32];
	size_t n = 0;
	char *end;
	unsigned long i;

	if (color == NULL || *color == '\0') {
		return fallback;
	}
	if (color[0] == '#' && strlen(color) == 7 &&
	    strspn(&color[1], "0123456789abcdefABCDEF") == 6) {
		return lv_color_hex(strtoul(&color[1], NULL, 16));
	}
	/* A name, as the palette's: upper case, without spaces, GREY as GRAY */
	for (const char *s = color; *s != '\0' && n < sizeof(name) - 1; s++) {
		if (*s != ' ') {
			name[n++] = (char)toupper((unsigned char)*s);
		}
	}
	name[n] = '\0';
	for (char *grey = strstr(name, "GREY"); grey != NULL; grey = strstr(grey, "GREY")) {
		grey[2] = 'A';
	}
	for (i = 0; i < dashio_display_palette_size; i++) {
		if (strcmp(name, dashio_display_palette_names[i]) == 0) {
			return lv_color_hex(dashio_display_palette[i]);
		}
	}
	i = strtoul(color, &end, 10);
	if (*end != '\0' || i >= dashio_display_palette_size) {
		return fallback;
	}
	return lv_color_hex(dashio_display_palette[i]);
}

bool dashio_display_parse_float(const char *text, float *value)
{
	char *end;

	if (text == NULL || *text == '\0') {
		return false;
	}
	*value = strtof(text, &end);
	return *end == '\0' && isfinite(*value);
}

bool dashio_display_parse_double(const char *text, double *value)
{
	char *end;

	if (text == NULL || *text == '\0') {
		return false;
	}
	*value = strtod(text, &end);
	return *end == '\0' && isfinite(*value);
}

void dashio_display_format(char *buf, size_t size, float value, uint8_t precision,
			   const char *units)
{
	static const uint32_t scale[] = {1, 10, 100, 1000, 10000, 100000, 1000000};
	uint8_t p = MIN(precision, ARRAY_SIZE(scale) - 1);
	double scaled = fabs((double)value) * scale[p] + 0.5;

	if (scaled >= (double)UINT32_MAX * scale[p]) {
		snprintk(buf, size, "%s%s", (value < 0) ? "-" : "", "####");
		return;
	}
	uint64_t n = (uint64_t)scaled;
	uint32_t whole = (uint32_t)(n / scale[p]);
	uint32_t frac = (uint32_t)(n % scale[p]);
	const char *sign = (value < 0 && n != 0) ? "-" : "";

	units = (units != NULL) ? units : "";
	if (p == 0) {
		snprintk(buf, size, "%s%u%s", sign, whole, units);
	} else {
		snprintk(buf, size, "%s%u.%0*u%s", sign, whole, p, frac, units);
	}
}

static const struct dashio_display_widget *find_widget(dashio_controls_t type)
{
	STRUCT_SECTION_FOREACH(dashio_display_widget, w) {
		if (w->type == type && w->row_height == NULL) {
			return w;
		}
	}
	return NULL;
}

/* An object with no style of its own, for frames and areas */
static lv_obj_t *plain_obj(lv_obj_t *parent)
{
	lv_obj_t *obj = lv_obj_create(parent);

	lv_obj_remove_style_all(obj);
	dashio_lv_set_scrollable(obj, false);
	return obj;
}

/* Opacity from a transparency of 0 (opaque) to 100 */
static lv_opa_t opacity(uint8_t transparency)
{
	return (lv_opa_t)(LV_OPA_COVER * (100 - MIN(transparency, 100)) / 100);
}

/*
 * Pixels to one of the app's points, in the view's area. A mini device view is stretched to fill
 * the screen, its points as large as fit both ways.
 */
static float view_pt(void)
{
	if (layout->mini) {
		return (float)MIN(lv_display_get_horizontal_resolution(NULL),
				  lv_display_get_vertical_resolution(NULL)) /
		       MINI_POINTS;
	}
	return (float)lv_obj_get_content_width(view_cols[0]) / VIEW_POINTS;
}

/* The view is one of those on the screen */
static bool view_on_screen(uint16_t view)
{
	return layout->num_views > 0 &&
	       (uint16_t)((view + layout->num_views - current_view) % layout->num_views) < num_cols;
}

/* A mini device view's title bar's height, its share of the screen's */
static int32_t mini_title_height(void)
{
	return (int32_t)((float)lv_display_get_vertical_resolution(NULL) *
				 (MINI_TITLE / MINI_POINTS) +
			 0.5f);
}

/* Display only: neither touches nor keys reach obj or what's in it */
static void display_only(lv_obj_t *obj)
{
	dashio_lv_set_clickable(obj, false);
	lv_group_remove_obj(obj);
	for (uint32_t i = 0; i < lv_obj_get_child_count(obj); i++) {
		display_only(lv_obj_get_child(obj, (int32_t)i));
	}
}

static int32_t px(float pt, float points)
{
	return (int32_t)(points * pt + 0.5f);
}

/* A Basic or Border label shows its title as its text, not in a title box */
static bool label_text(const struct dashio_display_control *c)
{
	return c->type == DASHIO_CONTROL_LABEL &&
	       (c->params.label.style == DASHIO_DISPLAY_LABEL_BASIC ||
		c->params.label.style == DASHIO_DISPLAY_LABEL_BORDER);
}

static bool has_title(const struct dashio_display_control *c)
{
	return c->title_pos != DASHIO_DISPLAY_TITLE_NONE && c->title[0] != '\0' && !label_text(c);
}

/* The title box's height: its font's size and a little */
static int32_t title_height(const struct dashio_display_view *v, float pt)
{
	return px(pt, v->ctrl_title_font_size + TITLE_EXTRA);
}

/*
 * A control's frame, as the app draws it: inside the space between controls, a rounded box
 * filled with the view's control background, with a border (BORDERS views), and the title in a box
 * of its own along the top or bottom, in the border's colour
 */
static void frame_draw(lv_event_t *e)
{
	const struct shown *s = lv_event_get_user_data(e);
	const struct dashio_display_control *c = s->ctx.control;
	const struct dashio_display_view *v = s->ctx.view;
	lv_layer_t *layer = lv_event_get_layer(e);
	float pt = s->ctx.pt;
	lv_color_t border = dashio_display_color(v->ctrl_border_color, lv_color_white());
	int32_t space = px(pt, CONTROL_SPACE / 2);
	int32_t bw = MAX(px(pt, BORDER_WIDTH), 1);
	lv_area_t box;

	/*
	 * A Label: its colour for the border and title, its background clear (filled in its
	 * colour for Fill, the title then in the control colour), its border as its style says
	 */
	bool label = c->type == DASHIO_CONTROL_LABEL;
	uint8_t style = label ? c->params.label.style : 0;
	bool show_border = label ? style != DASHIO_DISPLAY_LABEL_BASIC : v->borders;
	lv_color_t title_color = border;
	bool title_box = !label;

	if (label) {
		border = dashio_display_color(c->params.label.color, lv_color_white());
		title_color = (style == DASHIO_DISPLAY_LABEL_FILL) ? s->ctx.color : border;
	}

	lv_obj_get_coords(lv_event_get_target_obj(e), &box);
	lv_area_increase(&box, -space, -space);
	if (!label) {
		dashio_draw_rect(layer, &box, px(pt, CORNER_RADIUS), 0, s->ctx.fill,
				 opacity(v->ctrl_bkgnd_transparency));
	} else if (style == DASHIO_DISPLAY_LABEL_FILL) {
		dashio_draw_rect(layer, &box, px(pt, CORNER_RADIUS), 0, border, LV_OPA_COVER);
	}
	if (show_border) {
		dashio_draw_rect(layer, &box, px(pt, CORNER_RADIUS), bw, border, LV_OPA_COVER);
	}
	if (!has_title(c)) {
		return;
	}
	/* The title box, inside the border, its outer corners rounded */
	int32_t th = title_height(v, pt);
	int32_t radius = px(pt, CORNER_RADIUS - BORDER_WIDTH);
	bool bottom = c->title_pos == DASHIO_DISPLAY_TITLE_BOTTOM;
	lv_area_t title = {.x1 = box.x1 + bw, .x2 = box.x2 - bw};

	title.y1 = bottom ? box.y2 - bw - th + 1 : box.y1 + bw;
	title.y2 = title.y1 + th - 1;
	if (title_box && v->ctrl_title_box_color != DASHIO_DISPLAY_COLOR_NONE &&
	    v->ctrl_title_box_transparency < 100) {
		/* Drawn taller, towards the inside, and clipped: only its outer corners are round
		 */
		lv_area_t clip = layer->_clip_area;
		lv_area_t tall = title;

		layer->_clip_area.x1 = MAX(clip.x1, title.x1);
		layer->_clip_area.y1 = MAX(clip.y1, title.y1);
		layer->_clip_area.x2 = MIN(clip.x2, title.x2);
		layer->_clip_area.y2 = MIN(clip.y2, title.y2);
		if (layer->_clip_area.x1 <= layer->_clip_area.x2 &&
		    layer->_clip_area.y1 <= layer->_clip_area.y2) {
			if (bottom) {
				tall.y1 -= radius;
			} else {
				tall.y2 += radius;
			}
			dashio_draw_rect(layer, &tall, radius, 0,
					 lv_color_hex(v->ctrl_title_box_color),
					 opacity(v->ctrl_title_box_transparency));
		}
		layer->_clip_area = clip;
	}
	/* The title's text, a quarter of the box's height in from the left when there */
	int32_t pad = th / 4;
	lv_area_t text = {
		.x1 = title.x1 + pad, .x2 = title.x2 - pad, .y1 = title.y1, .y2 = title.y2};

	dashio_draw_text(layer, &text, c->title,
			 dashio_display_font_size(px(pt, v->ctrl_title_font_size)), title_color,
			 LV_OPA_COVER,
			 (c->title_pos == DASHIO_DISPLAY_TITLE_TOP_LEFT) ? LV_TEXT_ALIGN_LEFT
									 : LV_TEXT_ALIGN_CENTER);
}

/*
 * A pixel's width over its height on the screen as it's mounted, in thousandths: turned 90 or
 * 270 degrees, the display's columns are the screen's rows
 */
#if (CONFIG_DASHIO_DISPLAY_ROTATION % 180) == 0
#define PIXEL_ASPECT CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT
#else
#define PIXEL_ASPECT (1000000 / CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT)
#endif

#if CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT != 1000 && defined(CONFIG_LV_Z_MEM_POOL_SYS_HEAP)
/*
 * LVGL draws a scaled area through a layer at 4 bytes a pixel, as large as the part of the
 * area a refresh covers, at most its draw buffer (CONFIG_LV_Z_VDB_SIZE percent of the screen)
 * and a little: it must fit in LVGL's pool beside everything else. (With the C library's heap,
 * CONFIG_LV_Z_MEM_POOL_HEAP_LIB_C, LVGL's pool has no size to check.)
 */
#define SCREEN_PIXELS                                                                              \
	(DT_PROP(DT_CHOSEN(zephyr_display), width) * DT_PROP(DT_CHOSEN(zephyr_display), height))
BUILD_ASSERT(2 * 4 * (SCREEN_PIXELS * CONFIG_LV_Z_VDB_SIZE / 100) * 11 / 10 <=
		     CONFIG_LV_Z_MEM_POOL_SIZE,
	     "CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT needs a larger CONFIG_LV_Z_MEM_POOL_SIZE");
#endif

/*
 * A round widget's area, x, y, w by h in its frame, made larger one way and scaled back by
 * LVGL, so that its circles are round on a screen whose pixels aren't square: w and h become
 * the size it draws in
 */
static void round_area(lv_obj_t *area, int32_t x, int32_t y, int32_t *w, int32_t *h)
{
	if (PIXEL_ASPECT < 1000) {
		/* Pixels taller than wide: drawn taller, and squeezed back */
		int32_t tall = *h * 1000 / PIXEL_ASPECT;

		lv_obj_set_pos(area, x, y - (tall - *h) / 2);
		lv_obj_set_size(area, *w, tall);
		lv_obj_set_style_transform_scale_y(area, LV_SCALE_NONE * PIXEL_ASPECT / 1000, 0);
		*h = tall;
	} else if (PIXEL_ASPECT > 1000) {
		int32_t wide = *w * PIXEL_ASPECT / 1000;

		lv_obj_set_pos(area, x - (wide - *w) / 2, y);
		lv_obj_set_size(area, wide, *h);
		lv_obj_set_style_transform_scale_x(area, LV_SCALE_NONE * 1000 / PIXEL_ASPECT, 0);
		*w = wide;
	} else {
		return;
	}
	lv_obj_set_style_transform_pivot_x(area, LV_PCT(50), 0);
	lv_obj_set_style_transform_pivot_y(area, LV_PCT(50), 0);
}

void dashio_display_touch_point(const lv_obj_t *obj, lv_point_t *p)
{
	lv_indev_get_point(lv_indev_active(), p);
	if (PIXEL_ASPECT != 1000) {
		lv_obj_transform_point(obj, p, LV_OBJ_POINT_TRANSFORM_FLAG_INVERSE_RECURSIVE);
	}
}

/* A control in a frame at fx, fy, fw by fh in parent: returns its place in shown[], or NULL */
static struct shown *show_control_at(const struct dashio_display_control *c,
				     const struct dashio_display_view *v, lv_obj_t *parent,
				     int32_t fx, int32_t fy, int32_t fw, int32_t fh)
{
	float pt = view_pt();

	if (num_shown == ARRAY_SIZE(shown)) {
		LOG_WRN("%s not shown: CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS is %d", c->id,
			CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS);
		return NULL;
	}
	struct shown *s = &shown[num_shown++];
	lv_obj_t *frame = plain_obj(parent);

	lv_obj_set_pos(frame, fx, fy);
	lv_obj_set_size(frame, fw, fh);
	lv_obj_add_event_cb(frame, frame_draw, LV_EVENT_DRAW_MAIN, s);

	/* The widget's area: inside the space, the border and the title */
	int32_t inset = px(pt, CONTROL_SPACE / 2 + BORDER_WIDTH);
	int32_t th = has_title(c) ? title_height(v, pt) : 0;
	int32_t area_y = inset + ((c->title_pos == DASHIO_DISPLAY_TITLE_BOTTOM) ? 0 : th);
	int32_t area_w = MAX(fw - 2 * inset, 4);
	int32_t area_h = MAX(fh - 2 * inset - th, 4);
	lv_obj_t *area = plain_obj(frame);

	lv_obj_set_pos(area, inset, area_y);
	lv_obj_set_size(area, area_w, area_h);

	s->widget = find_widget(c->type);
	if (s->widget != NULL && s->widget->round) {
		round_area(area, inset, area_y, &area_w, &area_h);
	}
	s->state = (struct dashio_display_widget_state){0};
	s->ctx = (struct dashio_display_widget_ctx){
		.control = c,
		.view = v,
		.area = area,
		.width = area_w,
		.height = area_h,
		.title_h = th,
		.font = dashio_display_font(area_h / 2),
		.color = dashio_display_color(v->ctrl_color, lv_color_white()),
		.tap = dashio_display_color(v->ctrl_tap_color,
					    dashio_display_color(v->ctrl_color, lv_color_white())),
		.fill = dashio_display_color(v->ctrl_bkgnd_color, lv_color_black()),
		.pt = pt,
		.state = &s->state,
	};
	if (s->widget != NULL) {
		s->widget->create(&s->ctx);
	}
	if (layout->mini) {
		display_only(frame);
	}
	return s;
}

/* A control placed in its view, in the view's column, where the layout puts it */
static void show_control(const struct dashio_display_control *c,
			 const struct dashio_display_view *v, lv_obj_t *col)
{
	int32_t w = lv_obj_get_content_width(col);
	int32_t h = lv_obj_get_content_height(col);

	(void)show_control_at(c, v, col, c->x * w / DASHIO_DISPLAY_RATIO_ONE,
			      c->y * h / DASHIO_DISPLAY_RATIO_ONE,
			      MAX(c->width * w / DASHIO_DISPLAY_RATIO_ONE, 8),
			      MAX(c->height * h / DASHIO_DISPLAY_RATIO_ONE, 8));
}

/* A control's state slots: its own type's last message, then its second type's */
static char *state_slot(const struct dashio_display_control *c, size_t slot)
{
	return layout->states[(c - layout->controls) * DASHIO_DISPLAY_STATE_SLOTS + slot];
}

/*
 * A Log TextBox's new line, "<text>\t<colour>\n", unless it's the same as the last (a STATUS
 * reply sends it again); the oldest lines go to make room
 */
static void log_add(const struct dashio_display_control *c, const struct dashio_display_msg *msg)
{
	char *log = c->params.text.log;
	char line[DASHIO_DISPLAY_STATE_SIZE];
	size_t used = strlen(log);
	int n = snprintk(line, sizeof(line), "%s\t%s\n", msg->fields[1],
			 (msg->num_fields > 2) ? msg->fields[2] : "");

	if (n < 0 || (size_t)n >= sizeof(line) || (size_t)n >= DASHIO_DISPLAY_TEXT_LOG_SIZE) {
		return;
	}
	if (used >= (size_t)n && strcmp(&log[used - n], line) == 0 &&
	    (used == (size_t)n || log[used - n - 1] == '\n')) {
		return;
	}
	while (used + n >= DASHIO_DISPLAY_TEXT_LOG_SIZE) {
		size_t first = strcspn(log, "\n") + 1;

		memmove(log, &log[first], used - first + 1);
		used -= first;
	}
	memcpy(&log[used], line, n + 1);
}

/* Keep a message's fields, tab separated, for when its control's view is shown again */
static void store(const struct dashio_display_control *c, const struct dashio_display_msg *msg)
{
	char *state = state_slot(c, (msg->type == c->type) ? 0 : 1);
	size_t len = 0;

#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_CHART)
	if (c->type == DASHIO_CONTROL_CHART) {
		dashio_display_chart_store(c, msg); // Its lines, kept apart: too long for a slot
		return;
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_EVENT_LOG)
	if (c->type == DASHIO_CONTROL_LOG) {
		dashio_display_event_log_store(c, msg);
		return;
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_TIME_GRAPH)
	if (c->type == DASHIO_CONTROL_TIME_GRAPH) {
		dashio_display_time_graph_store(c, msg);
		return;
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_TABLE)
	if (c->type == DASHIO_CONTROL_TABLE) {
		dashio_display_table_store(c, msg); // A row a message
		return;
	}
#endif
	if (IS_ENABLED(CONFIG_DASHIO_DISPLAY_TEXT_BOX) && c->type == DASHIO_CONTROL_TEXT &&
	    msg->type == c->type && c->params.text.log != NULL && msg->num_fields > 1) {
		log_add(c, msg);
	}

	for (size_t i = 0; i < msg->num_fields; i++) {
		size_t n = strlen(msg->fields[i]);

		if (len + (i > 0) + n >= DASHIO_DISPLAY_STATE_SIZE) {
			LOG_DBG("%s's value too long to keep", c->id);
			state[0] = '\0';
			return;
		}
		if (i > 0) {
			state[len++] = '\t';
		}
		memcpy(&state[len], msg->fields[i], n);
		len += n;
	}
	state[len] = '\0';
}

/* Show a control's kept messages */
static void replay(struct shown *s)
{
	const struct dashio_display_control *c = s->ctx.control;
	dashio_controls_t types[DASHIO_DISPLAY_STATE_SLOTS] = {c->type,
							       dashio_display_second_type(c->type)};

	if (s->widget == NULL) {
		return;
	}
	for (size_t slot = 0; slot < DASHIO_DISPLAY_STATE_SLOTS; slot++) {
		char copy[DASHIO_DISPLAY_STATE_SIZE];
		struct dashio_display_msg msg = {.type = types[slot]};
		char *next = copy;

		if (types[slot] == DASHIO_CONTROL_INVALID || state_slot(c, slot)[0] == '\0') {
			continue;
		}
		strcpy(copy, state_slot(c, slot));
		while (next != NULL && msg.num_fields < ARRAY_SIZE(msg.fields)) {
			msg.fields[msg.num_fields++] = next;
			next = strchr(next, '\t');
			if (next != NULL) {
				*next++ = '\0';
			}
		}
		s->widget->update(&s->ctx, &msg);
	}
}

void dashio_display_view_show(uint16_t index)
{
	if (layout->num_views == 0) {
		return;
	}
	index %= layout->num_views;
	current_view = index;
	popups_close();
	pool_report = true;
	num_shown = 0;
	lv_obj_set_style_bg_color(
		lv_screen_active(),
		dashio_display_color(layout->views[index].color, lv_color_black()), 0);
	if (layout->mini) {
		lv_obj_invalidate(mini_title); // The device's name, which the app may have changed
	}

	/* The views side by side, from index on */
	for (uint8_t col = 0; col < num_cols; col++) {
		uint16_t vi = (index + col) % layout->num_views;
		const struct dashio_display_view *v = &layout->views[vi];

		LOG_INF("View %u: %s", vi, layout->mini ? "the mini device view" : v->title);
		lv_obj_clean(view_cols[col]);
		lv_obj_set_style_bg_color(view_cols[col],
					  dashio_display_color(v->color, lv_color_black()), 0);
		if (!layout->mini) {
			lv_label_set_text_fmt(header_titles[col], "%s  %u/%u", v->title, vi + 1,
					      layout->num_views);
		}
		for (uint16_t i = 0; i < v->num_controls; i++) {
			const struct dashio_display_control *c =
				&layout->controls[v->first_control + i];

			if (c->container == DASHIO_DISPLAY_NO_CONTAINER) {
				show_control(c, v, view_cols[col]);
			}
		}
	}
	num_in_view = num_shown;
	/* The values the controls had: each control's last message, then its second type's */
	for (size_t i = 0; i < num_shown; i++) {
		replay(&shown[i]);
	}
}

/*
 * An open Menu or ButtonGroup: the app's pop-up (KBSettings' popUpCenter). A shade over the
 * screen; a window 16 points narrower than it (500 points at most), its corners rounded 24
 * points, its border the view's; a 38 point title bar; the controls a row each, sorted by control
 * ID, or a ButtonGroup's buttons in a grid of cells up to 80 points across; and the floating
 * footer with its Close button. A Selector's list opens in a second pop-up over it.
 */

#define POP_SIDE      16.0f
#define POP_MAX_W     500.0f
#define POP_RADIUS    24.0f
#define POP_BORDER    2.0f
#define POP_NAV       38.0f
#define POP_FOOT      54.0f // The footer: a 30 point button, 8 above and below, 8 for its label
#define POP_FOOT_GAP  12.0f // Below the footer
#define POP_FOOT_W    110.0f
#define POP_FOOT_BTN  30.0f
#define POP_CELL      80.0f
#define POP_ROW       44.0f
#define POP_FONT      17.0f
#define POP_SMALL     10.0f
#define POP_SHADE_OPA 166 // HEAVY_SHADOW: grey at 0.65 (black at 0.75 over a light view)
#define POP_DARK_OPA  191
#define POP_BG_OPA    242 // The window, at 0.95
#define POP_FOOT_OPA  217
#define POP_FOOT_FILL 0x252525
#define POP_DARK_GREY 0x555555
#define POP_BLUE      0x007AFF // The app's icon blue
#define POP_MAX_ITEMS 32

struct popup {
	lv_obj_t *shade; // NULL when closed
	const char *title;
	lv_color_t bg, nav, border;
	lv_group_t *group; // What keys move between while it's open
	lv_group_t *under; // ...and after it closes
};

static struct popup menu_pop; // A Menu's or ButtonGroup's controls
static struct popup over_pop; // A Selector's list or a TextBox's input, over the view or menu_pop

/* What's on the screen: the top pop-up's title, or the view's */
static const char *on_screen(void)
{
	if (over_pop.shade != NULL) {
		return over_pop.title;
	}
	if (menu_pop.shade != NULL) {
		return menu_pop.title;
	}
	return layout->mini ? "the mini device view" : layout->views[current_view].title;
}

/*
 * LVGL's pool after a refresh: its use logged once a view or pop-up is drawn, and a warning the
 * first time its most used passes POOL_FULL_PERCENT, naming what was on the screen
 */
static void pool_check(void)
{
#ifdef POOL_WATCHED
	static bool warned;
	struct sys_memory_stats st = {0};

	/* Its result is an int on Zephyr main, void on older trees; the stats are 0 if it fails */
	(void)lvgl_heap_stats(&st);
	if (pool_report) {
		pool_report = false;
		LOG_INF("%s: LVGL's pool has %zu bytes in use; the most so far, %zu of %u",
			on_screen(), st.allocated_bytes, st.max_allocated_bytes,
			CONFIG_LV_Z_MEM_POOL_SIZE);
	}
	if (!warned && st.max_allocated_bytes * 100U >=
			       (size_t)CONFIG_LV_Z_MEM_POOL_SIZE * POOL_FULL_PERCENT) {
		warned = true;
		LOG_WRN("LVGL's pool had %zu of %u bytes in use, showing %s: raise "
			"CONFIG_LV_Z_MEM_POOL_SIZE",
			st.max_allocated_bytes, CONFIG_LV_Z_MEM_POOL_SIZE, on_screen());
	}
#else
	pool_report = false;
#endif
}

static const struct dashio_display_widget *find_row(dashio_controls_t type)
{
	STRUCT_SECTION_FOREACH(dashio_display_widget, w) {
		if (w->type == type && w->row_height != NULL) {
			return w;
		}
	}
	return NULL;
}

static void popup_draw(lv_event_t *e)
{
	const struct popup *pp = lv_event_get_user_data(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	float pt = view_pt();
	int32_t radius = px(pt, POP_RADIUS);
	int32_t bw = MAX(px(pt, POP_BORDER), 1);
	int32_t nav = px(pt, POP_NAV);
	lv_area_t box;

	lv_obj_get_coords(lv_event_get_target_obj(e), &box);
	dashio_draw_rect(layer, &box, radius, 0, pp->bg, POP_BG_OPA);

	/* The title bar, its top corners rounded: a rounded bar, its lower half squared off */
	lv_area_t bar = {.x1 = box.x1, .x2 = box.x2, .y1 = box.y1, .y2 = box.y1 + nav - 1};
	lv_area_t lower = {.x1 = box.x1, .x2 = box.x2, .y1 = box.y1 + nav / 2, .y2 = bar.y2};

	dashio_draw_rect(layer, &bar, MIN(radius, nav / 2), 0, pp->nav, LV_OPA_COVER);
	dashio_draw_rect(layer, &lower, 0, 0, pp->nav, LV_OPA_COVER);
	dashio_draw_rect(layer, &box, radius, bw, pp->border, LV_OPA_COVER);

	lv_area_t title = {
		.x1 = box.x1 + radius, .x2 = box.x2 - radius, .y1 = bar.y1, .y2 = bar.y2};

	dashio_draw_text(layer, &title, pp->title, dashio_display_font_size(px(pt, POP_FONT)),
			 pp->border, LV_OPA_COVER, LV_TEXT_ALIGN_CENTER);
}

/* The floating footer: a pill, its Close button an x over its label */
static void footer_draw(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);
	float pt = view_pt();
	lv_area_t a;

	lv_obj_get_coords(lv_event_get_target_obj(e), &a);
	dashio_draw_rect(layer, &a, LV_RADIUS_CIRCLE, 0, lv_color_hex(POP_FOOT_FILL), POP_FOOT_OPA);
	dashio_draw_rect(layer, &a, LV_RADIUS_CIRCLE, 1, lv_color_hex(POP_DARK_GREY), LV_OPA_COVER);

	int32_t cx = (a.x1 + a.x2 + 1) / 2;
	int32_t cy = a.y1 + px(pt, 8.0f + POP_FOOT_BTN / 2);
	float arm = px(pt, 7.0f) * 1.414f;
	int32_t lw = MAX(px(pt, 2.0f), 1);
	lv_color_t blue = lv_color_hex(POP_BLUE);

	for (int k = 0; k < 4; k++) {
		dashio_draw_spoke(layer, cx, cy, 0, arm, 45.0f + 90.0f * k, lw, blue, true);
	}

	lv_area_t label = {.x1 = a.x1,
			   .x2 = a.x2,
			   .y1 = a.y1 + px(pt, 8.0f + POP_FOOT_BTN),
			   .y2 = a.y2 - px(pt, 4.0f)};

	dashio_draw_text(layer, &label, "Close", dashio_display_font_size(px(pt, POP_SMALL)),
			 lv_color_hex(0xD0D0D0), LV_OPA_COVER, LV_TEXT_ALIGN_CENTER);
}

static void popup_close_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);
	pending.close = true;
}

/* The view's colours for a pop-up, as the app's VCColours */
static void popup_colors(struct popup *pp, const struct dashio_display_view *v)
{
	lv_color_t view_bg = dashio_display_color(v->color, lv_color_black());
	lv_color_t fill = dashio_display_color(v->ctrl_bkgnd_color, lv_color_black());

	pp->bg = lv_color_mix(fill, view_bg, opacity(v->ctrl_bkgnd_transparency));
	pp->nav = lv_color_mix(dashio_display_color(v->ctrl_title_box_color, pp->bg), pp->bg,
			       opacity(v->ctrl_title_box_transparency));
	pp->border = dashio_display_color(v->ctrl_border_color, lv_color_white());
}

/*
 * A pop-up's shade and window, content_h high inside (scrolling if the screen is shorter):
 * returns the object its rows go in
 */
static lv_obj_t *popup_frame(struct popup *pp, const struct dashio_display_view *v,
			     const char *title, int32_t content_h)
{
	float pt = view_pt();
	int32_t w = lv_display_get_horizontal_resolution(NULL);
	int32_t h = lv_display_get_vertical_resolution(NULL);
	int32_t pw = MIN(w - px(pt, POP_SIDE), px(pt, POP_MAX_W));
	int32_t bw = MAX(px(pt, POP_BORDER), 1);
	int32_t nav = px(pt, POP_NAV);
	int32_t foot = px(pt, POP_FOOT + POP_FOOT_GAP) - px(pt, 4.0f);
	int32_t ph = MIN(nav + content_h + foot, h - px(pt, POP_SIDE));
	lv_color_t view_bg = dashio_display_color(v->color, lv_color_black());
	bool light = lv_color_eq(dashio_display_contrast(view_bg), lv_color_black());

	popup_colors(pp, v);
	pp->title = title;
	/* Keys move between the pop-up's controls and its Close button only */
	pp->under = lv_group_get_default();
	pp->group = lv_group_create();
	group_use(pp->group);
	pp->shade = plain_obj(lv_screen_active());
	pool_report = true;
	lv_obj_set_size(pp->shade, w, h);
	lv_obj_set_style_bg_color(pp->shade,
				  light ? lv_color_black() : lv_color_make(128, 128, 128), 0);
	lv_obj_set_style_bg_opa(pp->shade, light ? POP_DARK_OPA : POP_SHADE_OPA, 0);
	dashio_lv_set_clickable(pp->shade, true); // Taps stop here, not on the view underneath

	lv_obj_t *box = plain_obj(pp->shade);

	lv_obj_set_size(box, pw, ph);
	lv_obj_center(box);
	lv_obj_add_event_cb(box, popup_draw, LV_EVENT_DRAW_MAIN, pp);
	dashio_lv_set_clickable(box, true);

	lv_obj_t *rows = plain_obj(box);

	lv_obj_set_pos(rows, bw, nav);
	lv_obj_set_size(rows, pw - 2 * bw, ph - nav - foot);
	dashio_lv_set_scrollable(rows, content_h > ph - nav - foot);

	lv_obj_t *footer = plain_obj(box);

	lv_obj_set_size(footer, px(pt, POP_FOOT_W), px(pt, POP_FOOT));
	lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, -px(pt, POP_FOOT_GAP));
	lv_obj_add_event_cb(footer, footer_draw, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_add_event_cb(footer, popup_close_clicked, LV_EVENT_CLICKED, NULL);
	dashio_lv_set_clickable(footer, true);
	lv_group_add_obj(pp->group, footer);
	dashio_display_focus_style(footer);
	return rows;
}

/* A control as a row (or a grid's cell) in parent */
static struct shown *show_row_at(const struct dashio_display_control *c,
				 const struct dashio_display_view *v, const struct popup *pp,
				 lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
				 bool cell)
{
	if (num_shown == ARRAY_SIZE(shown)) {
		LOG_WRN("%s not shown: CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS is %d", c->id,
			CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS);
		return NULL;
	}
	struct shown *s = &shown[num_shown++];
	lv_obj_t *area = plain_obj(parent);

	lv_obj_set_pos(area, x, y);
	lv_obj_set_size(area, w, h);
	s->widget = find_row(c->type);
	s->state = (struct dashio_display_widget_state){0};
	s->ctx = (struct dashio_display_widget_ctx){
		.control = c,
		.view = v,
		.area = area,
		.width = w,
		.height = h,
		.font = dashio_display_font(h / 2),
		.color = dashio_display_color(v->ctrl_color, lv_color_white()),
		.tap = dashio_display_color(v->ctrl_tap_color,
					    dashio_display_color(v->ctrl_color, lv_color_white())),
		.fill = pp->bg,
		.pt = view_pt(),
		.state = &s->state,
		.cell = cell,
	};
	s->widget->create(&s->ctx);
	return s;
}

static void popup_delete(struct popup *pp)
{
	if (pp->shade != NULL) {
		lv_obj_delete(pp->shade);
		pp->shade = NULL;
		group_use(pp->under);
		lv_group_delete(pp->group);
		pp->group = NULL;
	}
}

/* The top pop-up closed: a list or input first, then a Menu's */
static void panel_close(void)
{
	if (over_pop.shade != NULL) {
		popup_delete(&over_pop);
		return;
	}
	if (menu_pop.shade != NULL) {
		popup_delete(&menu_pop);
		num_shown = num_in_view;
	}
}

static void popups_close(void)
{
	while (menu_pop.shade != NULL || over_pop.shade != NULL) {
		panel_close();
	}
}

/* Whether a Menu or ButtonGroup shows a control of this type: the app's do only these */
static bool popup_shows(const struct dashio_display_control *container, dashio_controls_t type)
{
	if (container->type == DASHIO_CONTROL_BUTTON_GROUP) {
		return type == DASHIO_CONTROL_BUTTON;
	}
	return find_row(type) != NULL;
}

/* A Menu's or ButtonGroup's controls in the app's pop-up over the view */
static void panel_open(const struct dashio_display_control *container)
{
	pop_view = container->view;

	const struct dashio_display_view *v = &layout->views[pop_view];
	uint16_t index = container - layout->controls;
	const struct dashio_display_control *list[CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS];
	bool grid =
		container->type == DASHIO_CONTROL_BUTTON_GROUP && container->params.container.grid;
	float pt = view_pt();
	size_t n = 0;

	popups_close();
	/* Its controls, sorted by control ID as the app sorts them */
	for (uint16_t i = 0; i < v->num_controls && n < ARRAY_SIZE(list); i++) {
		const struct dashio_display_control *c = &layout->controls[v->first_control + i];
		size_t at = n;

		if (c->container != index || !popup_shows(container, c->type)) {
			continue;
		}
		while (at > 0 && strcmp(list[at - 1]->id, c->id) > 0) {
			list[at] = list[at - 1];
			at--;
		}
		list[at] = c;
		n++;
	}
	LOG_INF("Open %s: %u controls", container->id, (unsigned int)n);

	int32_t w = MIN(lv_display_get_horizontal_resolution(NULL) - px(pt, POP_SIDE),
			px(pt, POP_MAX_W)) -
		    2 * MAX(px(pt, POP_BORDER), 1);
	int32_t per_row = MAX(w / px(pt, POP_CELL), 1);
	int32_t cell = w / per_row;
	int32_t content = 0;

	if (grid) {
		content = (int32_t)DIV_ROUND_UP(n, per_row) * cell;
	} else {
		for (size_t i = 0; i < n; i++) {
			content += px(pt, find_row(list[i]->type)->row_height(list[i]));
		}
	}

	lv_obj_t *rows = popup_frame(
		&menu_pop, v, (container->title[0] != '\0') ? container->title : container->id,
		content);
	int32_t y = 0;

	for (size_t i = 0; i < n; i++) {
		struct shown *s;

		if (grid) {
			/* A line's cells spread across it, as a flow layout lays them out */
			size_t line = i / per_row;
			size_t in_line = MIN((size_t)per_row, n - line * per_row);
			size_t col = i % per_row;
			int32_t gap = (in_line > 1) ? (w - (int32_t)in_line * cell) /
							      (int32_t)(in_line - 1)
						    : 0;
			int32_t x = (in_line > 1) ? (int32_t)col * (cell + gap) : (w - cell) / 2;

			s = show_row_at(list[i], v, &menu_pop, rows, x, (int32_t)line * cell, cell,
					cell, true);
		} else {
			int32_t h = px(pt, find_row(list[i]->type)->row_height(list[i]));

			s = show_row_at(list[i], v, &menu_pop, rows, 0, y, w, h, false);
			y += h;
		}
		if (s != NULL) {
			replay(s);
		}
	}
}

void dashio_display_open(const struct dashio_display_control *container)
{
	pending.open = container;
}

const char *dashio_display_kept(const struct dashio_display_control *c, size_t slot)
{
	return state_slot(c, MIN(slot, DASHIO_DISPLAY_STATE_SLOTS - 1));
}

void dashio_display_keep(const struct dashio_display_control *c, size_t slot, const char *fields)
{
	char *state = state_slot(c, MIN(slot, DASHIO_DISPLAY_STATE_SLOTS - 1));

	if (strlen(fields) < DASHIO_DISPLAY_STATE_SIZE) {
		strcpy(state, fields);
	}
}

/*
 * What the screen sent, kept and shown greyed out until the device replies, as the app shows it:
 * in the view's widget and the open pop-up's row, if they're shown
 */
static __maybe_unused void sent(const struct dashio_display_control *c, size_t slot,
				const char *fields)
{
	dashio_display_keep(c, slot, fields);
	for (size_t i = 0; i < num_shown; i++) {
		if (shown[i].ctx.control == c && shown[i].widget != NULL) {
			shown[i].state.na = true;
			lv_obj_invalidate(shown[i].ctx.area);
		}
	}
}

#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_SELECTOR)
static const struct dashio_display_control *choice_for;
static char choice_buf[DASHIO_DISPLAY_STATE_SIZE];
static const char *choice_items[POP_MAX_ITEMS];
static uint16_t choice_count;
static uint16_t choice_index;

/* A Selector's list: its items, a row each, the chosen one ticked */
static void choice_draw(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_target_obj(e);
	uint16_t i = (uint16_t)(uintptr_t)lv_obj_get_user_data(obj);
	lv_layer_t *layer = lv_event_get_layer(e);
	const struct dashio_display_view *v = &layout->views[pop_view];
	lv_color_t color = dashio_display_color(v->ctrl_color, lv_color_white());
	float pt = view_pt();
	int32_t lw = MAX(px(pt, 2.0f), 1);
	lv_area_t a;

	lv_obj_get_coords(obj, &a);

	lv_area_t text = {
		.x1 = a.x1 + px(pt, 20.0f), .x2 = a.x2 - px(pt, 40.0f), .y1 = a.y1, .y2 = a.y2};

	dashio_draw_text(layer, &text, choice_items[i], dashio_display_font_size(px(pt, POP_FONT)),
			 color, LV_OPA_COVER, LV_TEXT_ALIGN_LEFT);
	if (i == choice_index) {
		int32_t x = a.x2 - px(pt, 24.0f);
		int32_t y = (a.y1 + a.y2) / 2 + px(pt, 4.0f);
		lv_color_t blue = lv_color_hex(POP_BLUE);

		dashio_draw_spoke(layer, x, y, 0, px(pt, 7.0f), 225.0f, lw, blue, true);
		dashio_draw_spoke(layer, x, y, 0, px(pt, 14.0f), 300.0f, lw, blue, true);
	}

	lv_area_t line = {.x1 = a.x1 + px(pt, 16.0f), .x2 = a.x2, .y1 = a.y2, .y2 = a.y2};

	dashio_draw_rect(layer, &line, 0, 0, lv_color_hex(0x545458), 153);
}

static void choice_clicked(lv_event_t *e)
{
	uint16_t i = (uint16_t)(uintptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e));
	char text[8];

	char fields[DASHIO_DISPLAY_STATE_SIZE];
	const char *items = strchr(dashio_display_kept(choice_for, 0), '\t');

	snprintk(text, sizeof(text), "%u", i);
	(void)dashio_display_send_control("SLCTR", choice_for, text);
	/* Its items kept, the index the one picked */
	if (items != NULL) {
		items = strchr(items + 1, '\t');
	}
	snprintk(fields, sizeof(fields), "%s\t%u%s", choice_for->id, i,
		 (items != NULL) ? items : "");
	sent(choice_for, 0, fields);
	pending.close = true;
}

/* The selector's items and index: from its last message, else the layout's items */
static void choice_load(const struct dashio_display_control *c)
{
	const struct dashio_display_selector *p = &c->params.selector;
	char *field;
	char *end;

	choice_count = 0;
	choice_index = UINT16_MAX;
	strncpy(choice_buf, dashio_display_kept(c, 0), sizeof(choice_buf) - 1);
	choice_buf[sizeof(choice_buf) - 1] = '\0';
	field = strchr(choice_buf, '\t'); // After the control ID: the index, then any items
	if (field != NULL) {
		unsigned long index = strtoul(field + 1, &end, 10);

		if (end != field + 1) {
			choice_index = (uint16_t)MIN(index, UINT16_MAX);
		}
		while (*end == '\t' && choice_count < POP_MAX_ITEMS) {
			*end++ = '\0';
			choice_items[choice_count++] = end;
			end += strcspn(end, "\t");
		}
		if (*end == '\t') {
			*end = '\0';
		}
	}
	if (choice_count == 0) {
		for (uint8_t i = 0; i < p->num_items && choice_count < POP_MAX_ITEMS; i++) {
			choice_items[choice_count++] = p->items[i];
		}
	}
}

static void choice_open(const struct dashio_display_control *c)
{
	pop_view = c->view;

	const struct dashio_display_view *v = &layout->views[pop_view];
	float pt = view_pt();
	int32_t row = px(pt, POP_ROW);

	if (over_pop.shade != NULL) {
		return;
	}
	choice_for = c;
	choice_load(c);
	if (choice_count == 0) {
		return; // The app says there's nothing to select
	}

	lv_obj_t *rows = popup_frame(&over_pop, v, c->title, choice_count * row);

	lv_obj_update_layout(rows); // Its width, for the items'

	for (uint16_t i = 0; i < choice_count; i++) {
		lv_obj_t *item = plain_obj(rows);

		lv_obj_set_pos(item, 0, i * row);
		lv_obj_set_size(item, lv_obj_get_width(rows), row);
		lv_obj_set_user_data(item, (void *)(uintptr_t)i);
		lv_obj_add_event_cb(item, choice_draw, LV_EVENT_DRAW_MAIN, NULL);
		lv_obj_add_event_cb(item, choice_clicked, LV_EVENT_CLICKED, NULL);
		dashio_lv_set_clickable(item, true);
		lv_group_add_obj(over_pop.group, item);
		dashio_display_focus_style(item);
		if (i == choice_index) {
			lv_group_focus_obj(item); // The keys start at the chosen item
		}
	}
}

#else
static void choice_open(const struct dashio_display_control *c)
{
	ARG_UNUSED(c);
}
#endif /* CONFIG_DASHIO_DISPLAY_SELECTOR */

void dashio_display_choose(const struct dashio_display_control *selector)
{
	pending.choose = selector;
}

#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_TEXT_BOX) && IS_ENABLED(CONFIG_LV_USE_KEYBOARD) &&            \
	IS_ENABLED(CONFIG_LV_USE_TEXTAREA)
/*
 * A TextBox's input: its text in a one-line text area, and LVGL's keyboard below it, the keys its
 * keyboard type takes. Enter sends it, as the app's Send does; the keyboard's close key closes.
 */
#define ENTER_LINE 44.0f // The text area's height, a typical row
#define ENTER_KEYS 0.5f  // The keyboard's height, of the screen's

static const struct dashio_display_control *enter_for;
static lv_obj_t *enter_area;

static void enter_event(lv_event_t *e)
{
	lv_event_code_t code = lv_event_get_code(e);

	if (code == LV_EVENT_READY && enter_for != NULL) {
		const char *text = lv_textarea_get_text(enter_area);
		char fields[DASHIO_DISPLAY_STATE_SIZE];

		(void)dashio_display_send_control("TEXT", enter_for, text);
		/*
		 * Shown greyed out until the device replies: as the text, or as the caption when
		 * the caption shows what was sent
		 */
		snprintk(fields, sizeof(fields), "%s\t%s", enter_for->id, text);
		sent(enter_for, enter_for->params.text.caption_sent ? 1 : 0, fields);
		pending.close = true;
	} else if (code == LV_EVENT_CANCEL) {
		pending.close = true;
	}
}

static void enter_open(const struct dashio_display_control *c)
{
	pop_view = c->view;

	const struct dashio_display_view *v = &layout->views[pop_view];
	uint8_t kbd = c->params.text.keyboard;
	float pt = view_pt();
	int32_t line = px(pt, ENTER_LINE);
	int32_t keys = (int32_t)((float)lv_display_get_vertical_resolution(NULL) * ENTER_KEYS);
	const char *kept = strchr(dashio_display_kept(c, 0), '\t');
	char text[DASHIO_DISPLAY_STATE_SIZE] = "";
	lv_keyboard_mode_t mode = LV_KEYBOARD_MODE_TEXT_LOWER;

	if (over_pop.shade != NULL || kbd == DASHIO_DISPLAY_KBD_NONE) {
		return;
	}
	if (kbd == DASHIO_DISPLAY_KBD_NUM || kbd == DASHIO_DISPLAY_KBD_INT ||
	    kbd == DASHIO_DISPLAY_KBD_INTVL) {
		mode = LV_KEYBOARD_MODE_NUMBER;
	} else if (kbd == DASHIO_DISPLAY_KBD_HEX) {
		mode = LV_KEYBOARD_MODE_TEXT_UPPER;
	}
	if (kept != NULL) {
		snprintk(text, sizeof(text), "%.*s", (int)strcspn(kept + 1, "\t"), kept + 1);
	}
	enter_for = c;

	lv_obj_t *rows = popup_frame(&over_pop, v, c->title, line + keys);

	lv_obj_update_layout(rows);

	int32_t w = lv_obj_get_width(rows);
	int32_t inset = px(pt, 8.0f);

	keys = MIN(keys, lv_obj_get_height(rows) - line); // On a small screen, what's left
	lv_color_t fg = dashio_display_color(v->ctrl_color, lv_color_white());
	lv_color_t key_bg = dashio_display_contrast(over_pop.bg);

	enter_area = lv_textarea_create(rows);
	lv_textarea_set_one_line(enter_area, true);
	lv_textarea_set_text(enter_area, text);
	lv_obj_set_pos(enter_area, inset, inset / 2);
	lv_obj_set_size(enter_area, w - 2 * inset, line - inset);
	lv_obj_set_style_text_font(enter_area, dashio_display_font_size(px(pt, POP_FONT)), 0);
	lv_obj_set_style_text_color(enter_area, fg, 0);
	lv_obj_set_style_bg_color(enter_area, key_bg, 0);
	lv_obj_set_style_bg_opa(enter_area, 26, 0);
	lv_obj_set_style_border_width(enter_area, 0, 0);
	lv_obj_set_style_radius(enter_area, px(pt, 8.0f), 0);
	lv_obj_set_style_pad_ver(enter_area, 2, 0);
	lv_obj_set_style_bg_color(enter_area, fg, LV_PART_CURSOR);

	lv_obj_t *kb = lv_keyboard_create(rows);

	lv_obj_align(kb, LV_ALIGN_TOP_LEFT, 0, line); // It aligns itself to the bottom
	lv_obj_set_size(kb, w, keys);
	lv_keyboard_set_textarea(kb, enter_area);
	lv_keyboard_set_mode(kb, mode);
	lv_obj_set_style_bg_opa(kb, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(kb, 0, 0);
	lv_obj_set_style_pad_all(kb, 2, 0);
	lv_obj_set_style_pad_gap(kb, 3, 0);
	lv_obj_set_style_text_color(kb, fg, LV_PART_ITEMS);
	lv_obj_set_style_bg_color(kb, key_bg, LV_PART_ITEMS);
	lv_obj_set_style_bg_opa(kb, 51, LV_PART_ITEMS);
	lv_obj_set_style_border_width(kb, 0, LV_PART_ITEMS);
	lv_obj_set_style_radius(kb, px(pt, 6.0f), LV_PART_ITEMS);
	lv_obj_add_event_cb(kb, enter_event, LV_EVENT_ALL, NULL);
	lv_group_add_obj(over_pop.group, kb);
}
#else
static void enter_open(const struct dashio_display_control *c)
{
	ARG_UNUSED(c);
	LOG_WRN("No text input: it needs CONFIG_LV_USE_KEYBOARD and CONFIG_LV_USE_TEXTAREA");
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_EVENT_LOG)
/* The Events pop-up: EventLogVC's table of EventCells */
#define EVENT_SPACE  4.0f  // HALF_SPACE: round each card
#define EVENT_TOP    8.0f  // UITextView's text container inset
#define EVENT_SIDE   5.0f  // ...and its line fragment padding
#define EVENT_RADIUS 6.0f  // ICON_RADIUS
#define EVENT_FONT   17.0f // FONT_SIZE
#define EVENT_BODY   0.8f  // BODY_TEXT_FONT_FACTOR: an event's lines after its first

static const struct dashio_display_control *events_for;

static const lv_font_t *event_font(bool body)
{
	return dashio_display_font_size(px(view_pt(), EVENT_FONT * (body ? EVENT_BODY : 1.0f)));
}

/* A card's text area, inside its card at a */
static lv_area_t event_text_area(const lv_area_t *a)
{
	float pt = view_pt();
	int32_t space = px(pt, EVENT_SPACE);

	return (lv_area_t){.x1 = a->x1 + space + px(pt, EVENT_SIDE),
			   .x2 = a->x2 - space - px(pt, EVENT_SIDE),
			   .y1 = a->y1 + space + px(pt, EVENT_TOP),
			   .y2 = a->y2 - space - px(pt, EVENT_TOP)};
}

static void event_card_draw(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_target_obj(e);
	uint16_t i = (uint16_t)(uintptr_t)lv_obj_get_user_data(obj);
	const struct dashio_display_event *ev = &events_for->params.event_log->events[i];
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_color_t color = lv_color_hex(ev->color);
	int32_t space = px(view_pt(), EVENT_SPACE);
	lv_area_t a;

	lv_obj_get_coords(obj, &a);

	lv_area_t card = {
		.x1 = a.x1 + space, .x2 = a.x2 - space, .y1 = a.y1 + space, .y2 = a.y2 - space};
	lv_area_t text = event_text_area(&a);

	dashio_draw_rect(layer, &card, px(view_pt(), EVENT_RADIUS), 0, color, LV_OPA_COVER);
	(void)dashio_display_event_draw(layer, &text, ev, event_font(false), event_font(true),
					dashio_display_contrast(color));
}

static void events_none_draw(lv_event_t *e)
{
	const struct dashio_display_view *v = &layout->views[pop_view];
	lv_area_t a;

	lv_obj_get_coords(lv_event_get_target_obj(e), &a);
	dashio_draw_text(lv_event_get_layer(e), &a, "No Events", event_font(false),
			 dashio_display_color(v->ctrl_color, lv_color_white()), LV_OPA_COVER,
			 LV_TEXT_ALIGN_CENTER);
}

static void events_open(const struct dashio_display_control *c)
{
	pop_view = c->view;

	const struct dashio_display_view *v = &layout->views[pop_view];
	const struct dashio_display_events *log = c->params.event_log;
	float pt = view_pt();
	int32_t w = MIN(lv_display_get_horizontal_resolution(NULL) - px(pt, POP_SIDE),
			px(pt, POP_MAX_W)) -
		    2 * MAX(px(pt, POP_BORDER), 1);
	static int32_t heights[DASHIO_DISPLAY_EVENT_LOG_EVENTS];
	int32_t content = 0;

	if (over_pop.shade != NULL || log == NULL) {
		return;
	}
	events_for = c;
	/* Each card as high as its text */
	for (uint16_t i = 0; i < log->count; i++) {
		lv_area_t probe = {.x1 = 0, .x2 = w - 1, .y1 = 0, .y2 = LV_COORD_MAX / 2};
		lv_area_t text = event_text_area(&probe);

		heights[i] =
			dashio_display_event_draw(NULL, &text, &log->events[i], event_font(false),
						  event_font(true), lv_color_black()) +
			2 * px(pt, EVENT_SPACE + EVENT_TOP);
		content += heights[i];
	}
	if (log->count == 0) {
		content = px(pt, POP_ROW);
	}

	lv_obj_t *rows = popup_frame(&over_pop, v, "Events", content);
	int32_t y = 0;

	if (log->count == 0) {
		lv_obj_t *none = plain_obj(rows);

		lv_obj_set_size(none, w, content);
		lv_obj_add_event_cb(none, events_none_draw, LV_EVENT_DRAW_MAIN, NULL);
		return;
	}
	for (uint16_t i = 0; i < log->count; i++) {
		lv_obj_t *card = plain_obj(rows);

		lv_obj_set_pos(card, 0, y);
		lv_obj_set_size(card, w, heights[i]);
		lv_obj_set_user_data(card, (void *)(uintptr_t)i);
		lv_obj_add_event_cb(card, event_card_draw, LV_EVENT_DRAW_MAIN, NULL);
		y += heights[i];
	}
	/* The newest, at the bottom, in view, as the app scrolls to it */
	lv_obj_update_layout(rows);
	lv_obj_scroll_to_y(rows, LV_COORD_MAX, LV_ANIM_OFF);
}
#else
static void events_open(const struct dashio_display_control *c)
{
	ARG_UNUSED(c);
}
#endif /* CONFIG_DASHIO_DISPLAY_EVENT_LOG */

void dashio_display_event_list(const struct dashio_display_control *log)
{
	pending.events = log;
}

void dashio_display_enter_text(const struct dashio_display_control *text)
{
	pending.enter = text;
}

static void header_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);
	pending.step++;
}

int dashio_display_send_control(const char *type_name, const struct dashio_display_control *c,
				const char *value)
{
	char body[DASHIO_DISPLAY_STATE_SIZE + 32];
	int len = (value != NULL)
			  ? snprintk(body, sizeof(body), "%s\t%s\t%s", type_name, c->id, value)
			  : snprintk(body, sizeof(body), "%s\t%s", type_name, c->id);

	if (len < 0 || (size_t)len >= sizeof(body)) {
		return -EMSGSIZE;
	}
	LOG_DBG("Sent %s %s %s", type_name, c->id, (value != NULL) ? value : "");
	return dashio_display_send(body);
}

int dashio_display_send_float(const char *type_name, const struct dashio_display_control *c,
			      float value)
{
	char text[24];
	char *end;

	/* Three decimals at most, without the trailing zeros: 42.5, 7 */
	dashio_display_format(text, sizeof(text), value, 3, NULL);
	end = &text[strlen(text) - 1];
	while (strchr(text, '.') != NULL && (*end == '0' || *end == '.')) {
		*end-- = '\0';
	}
	return dashio_display_send_control(type_name, c, text);
}

void dashio_display_view_next(int step)
{
	int n = layout->num_views;

	/* By as many views as are on the screen */
	if (n > num_cols) {
		dashio_display_view_show(
			(uint16_t)((((int)current_view + step * num_cols) % n + n) % n));
	}
}

void dashio_display_view_msg(const struct dashio_display_msg *msg)
{
	if (msg->num_fields < 1) {
		return;
	}
	const struct dashio_display_control *c =
		dashio_display_layout_find(layout, msg->type, msg->fields[0]);

	if (c == NULL) {
		return;
	}
	store(c, msg);
	if (!view_on_screen(c->view)) {
		return;
	}
	for (size_t i = 0; i < num_shown; i++) {
		if (shown[i].ctx.control == c && shown[i].widget != NULL) {
			shown[i].widget->update(&shown[i].ctx, msg);
			return;
		}
	}
}

/* Pressed: a touch, a key or an encoder's button */
static bool any_pressed(void)
{
	for (lv_indev_t *indev = lv_indev_get_next(NULL); indev != NULL;
	     indev = lv_indev_get_next(indev)) {
		if (lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED) {
			return true;
		}
	}
	return false;
}

void dashio_display_focus_style(lv_obj_t *obj)
{
	lv_obj_set_style_outline_width(obj, 2, LV_STATE_FOCUS_KEY);
	lv_obj_set_style_outline_color(obj, lv_palette_main(LV_PALETTE_BLUE), LV_STATE_FOCUS_KEY);
	lv_obj_set_style_outline_pad(obj, -2, LV_STATE_FOCUS_KEY);
}

void dashio_display_view_sleep(bool sleep)
{
	const struct device *display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));

	LOG_INF("Screen %s", sleep ? "off" : "on");
	screen_off = sleep;
	if (sleep) {
		covered = true;
		dashio_lv_set_hidden(wake_cover, false);
		keys_use(sleep_group);
		lv_refr_now(NULL); // Drawn with the cover, then not again until woken
		lv_timer_pause(lv_display_get_refr_timer(NULL));
		(void)display_blanking_on(display);
	} else {
		/* What changed while it was off, drawn at once */
		lv_timer_resume(lv_display_get_refr_timer(NULL));
		lv_refr_now(NULL);
		(void)display_blanking_off(display);
	}
}

/* Too near: within MINI_SAME_COLOR in each of red, green and blue (isEqualToColor at 20%) */
static bool near_color(lv_color_t a, lv_color_t b)
{
	return abs(a.red - b.red) <= MINI_SAME_COLOR && abs(a.green - b.green) <= MINI_SAME_COLOR &&
	       abs(a.blue - b.blue) <= MINI_SAME_COLOR;
}

/*
 * A mini device view's title bar: the device's name, centred, in the view's border colour (black
 * or white when that's too near the background), as large as the app's or smaller to fit
 */
static void mini_title_draw(lv_event_t *e)
{
	const struct dashio_display_view *v = &layout->views[0];
	lv_color_t bg = dashio_display_color(v->color, lv_color_black());
	lv_color_t color = dashio_display_color(v->ctrl_border_color, lv_color_white());
	float pt = view_pt();
	int32_t side = px(pt, MINI_TITLE_SIDE);
	char name[64];
	lv_area_t a;

	if (dashio_device_name(name, sizeof(name)) < 0) {
		return;
	}
	if (near_color(color, bg)) {
		color = dashio_display_contrast(bg);
	}
	lv_obj_get_coords(lv_event_get_target_obj(e), &a);
	a.x1 += side;
	a.x2 -= side;
	dashio_draw_text(lv_event_get_layer(e), &a, name,
			 dashio_display_fit_font(name, MINI_TITLE_FONT * pt, lv_area_get_width(&a)),
			 color, LV_OPA_COVER, LV_TEXT_ALIGN_CENTER);
}

/* The screen as a mini device view: its title bar, then its controls filling the rest */
static void mini_init(lv_obj_t *screen)
{
	int32_t w = lv_display_get_horizontal_resolution(NULL);
	int32_t h = lv_display_get_vertical_resolution(NULL);
	int32_t th = mini_title_height();

	mini_title = plain_obj(screen);
	lv_obj_set_size(mini_title, w, th);
	lv_obj_add_event_cb(mini_title, mini_title_draw, LV_EVENT_DRAW_MAIN, NULL);
	display_only(mini_title);

	view_cols[0] = plain_obj(screen);
	lv_obj_set_pos(view_cols[0], 0, th);
	lv_obj_set_size(view_cols[0], w, h - th);
	display_only(view_cols[0]);
}

/*
 * How many views go side by side on a w by h area: CONFIG_DASHIO_DISPLAY_VIEWS_ACROSS, or with 0,
 * as many as fit with each no wider than it is tall. One on a portrait screen; never more than
 * the layout has.
 */
static uint8_t views_across(int32_t w, int32_t h)
{
	uint32_t n = (CONFIG_DASHIO_DISPLAY_VIEWS_ACROSS > 0)
			     ? CONFIG_DASHIO_DISPLAY_VIEWS_ACROSS
			     : DIV_ROUND_UP((uint32_t)MAX(w, 1), (uint32_t)MAX(h, 1));

	return (uint8_t)CLAMP(MIN(n, layout->num_views), 1U, VIEWS_ACROSS_MAX);
}

int dashio_display_view_init(void)
{
	const struct device *display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));

#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_TABLE)
	/* The Tables' row headings, before any message: the rows have no initial value */
	for (uint16_t i = 0; i < layout->num_controls; i++) {
		if (layout->controls[i].type == DASHIO_CONTROL_TABLE) {
			dashio_display_table_reset(&layout->controls[i]);
		}
	}
#endif
	if (!device_is_ready(display)) {
		LOG_ERR("Display %s not ready", display->name);
		return -ENODEV;
	}
	lv_obj_t *screen = lv_screen_active();

	lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
	dashio_lv_set_scrollable(screen, false);

	view_group = lv_group_create();
	sleep_group = lv_group_create();
	group_use(view_group);

	if (layout->mini) {
		mini_init(screen);
	} else {
		lv_obj_t *header = plain_obj(screen);

		lv_obj_set_size(header, LV_PCT(100), HEADER_HEIGHT);
		lv_obj_set_style_bg_color(header, lv_color_hex(0x202020), 0);
		lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
		lv_obj_add_event_cb(header, header_clicked, LV_EVENT_CLICKED, NULL);
		lv_group_add_obj(view_group, header);
		dashio_display_focus_style(header);

		int32_t w = lv_display_get_horizontal_resolution(NULL);
		int32_t h = lv_display_get_vertical_resolution(NULL) - HEADER_HEIGHT;

		num_cols = views_across(w, h);

		int32_t cw = w / num_cols;

		/* A column for each view on the screen, the last taking what's left */
		for (uint8_t col = 0; col < num_cols; col++) {
			header_titles[col] = lv_label_create(header);
			lv_obj_set_style_text_color(header_titles[col], lv_color_white(), 0);
			lv_obj_set_style_text_font(header_titles[col],
						   dashio_display_font(HEADER_HEIGHT - 6), 0);
			lv_obj_align(header_titles[col], LV_ALIGN_LEFT_MID, col * cw + 6, 0);

			view_cols[col] = plain_obj(screen);
			lv_obj_set_pos(view_cols[col], col * cw, HEADER_HEIGHT);
			lv_obj_set_size(view_cols[col], (col + 1 == num_cols) ? w - col * cw : cw,
					h);
			lv_obj_set_style_pad_all(view_cols[col], 2, 0);
			lv_obj_set_style_bg_opa(view_cols[col], LV_OPA_COVER, 0);
		}
	}
	lv_obj_update_layout(screen);

	wake_cover = plain_obj(lv_layer_top());
	lv_obj_set_size(wake_cover, LV_PCT(100), LV_PCT(100));
	dashio_lv_set_clickable(wake_cover, true);
	dashio_lv_set_hidden(wake_cover, true);
	lv_group_remove_obj(wake_cover);
	lv_group_add_obj(sleep_group, wake_cover);

	dashio_display_view_show(0);
	/* The controls' states, as the Dash app asks on opening the device; kept as they arrive */
	if (dashio_display_send("STATUS") != 0) {
		LOG_WRN("STATUS not sent");
	}
	lv_timer_handler();
	display_blanking_off(display);
	return 0;
}

uint32_t dashio_display_view_run(void)
{
	uint32_t next = lv_timer_handler();

	pool_check();

	if (!screen_off && covered && !any_pressed()) {
		/* Woken, and let go: only now, so what woke it doesn't reach a control */
		covered = false;
		dashio_lv_set_hidden(wake_cover, true);
		keys_use(lv_group_get_default());
	}
	if (pending.step == 0 && pending.open == NULL && !pending.close && pending.choose == NULL &&
	    pending.enter == NULL && pending.events == NULL) {
		return next;
	}
	if (pending.step != 0) {
		dashio_display_view_next(pending.step); // Closes a pop-up too
	} else if (pending.close) {
		panel_close();
	} else if (pending.choose != NULL) {
		choice_open(pending.choose);
	} else if (pending.enter != NULL) {
		enter_open(pending.enter);
	} else if (pending.events != NULL) {
		events_open(pending.events);
	} else {
		panel_open(pending.open);
	}
	pending.step = 0;
	pending.open = NULL;
	pending.events = NULL;
	pending.close = false;
	pending.choose = NULL;
	pending.enter = NULL;
	return 0; // Draw it now
}
