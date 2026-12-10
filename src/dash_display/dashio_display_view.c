/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The screen's views, drawn with LVGL from the layout's tables. One view is on the screen at a
 * time: a header with its title, then its controls, each in a frame (background, border, title)
 * with its widget inside. Only the screen's thread calls these, so nothing else touches LVGL.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/printk.h>

#include <dashio_display_conn.h>

#include "dashio_display_view.h"
#include "dashio_display_widget.h"

LOG_MODULE_DECLARE(dashio_display, CONFIG_DASHIO_DISPLAY_LOG_LEVEL);

#define HEADER_HEIGHT 24
#define FRAME_RADIUS  4
#define TITLE_PAD     2

/* A control on the screen */
struct shown {
	const struct dashio_display_widget *widget; // NULL for a type the screen doesn't draw
	struct dashio_display_widget_ctx ctx;
};

static const struct dashio_display_layout *layout = &dashio_display_layout;
static struct shown shown[CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS];
static size_t num_shown;
static uint16_t current_view;
static lv_obj_t *header_title;
static lv_obj_t *view_area;

/* The screen's fonts, smallest first */
static const lv_font_t *const fonts[] = {
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_10)
	&lv_font_montserrat_10,
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_12)
	&lv_font_montserrat_12,
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_14)
	&lv_font_montserrat_14,
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_16)
	&lv_font_montserrat_16,
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_20)
	&lv_font_montserrat_20,
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_24)
	&lv_font_montserrat_24,
#endif
#if IS_ENABLED(CONFIG_LV_FONT_MONTSERRAT_28)
	&lv_font_montserrat_28,
#endif
	LV_FONT_DEFAULT,
};

const lv_font_t *dashio_display_font(int32_t height)
{
	const lv_font_t *best = NULL;

	for (size_t i = 0; i < ARRAY_SIZE(fonts); i++) {
		if (lv_font_get_line_height(fonts[i]) <= height &&
		    (best == NULL ||
		     lv_font_get_line_height(fonts[i]) > lv_font_get_line_height(best))) {
			best = fonts[i];
		}
	}
	return (best != NULL) ? best : fonts[0];
}

lv_color_t dashio_display_color(dashio_display_color_t color, lv_color_t fallback)
{
	return (color == DASHIO_DISPLAY_COLOR_NONE) ? fallback : lv_color_hex(color);
}

lv_color_t dashio_display_msg_color(const char *index, lv_color_t fallback)
{
	char *end;
	unsigned long i = (index != NULL) ? strtoul(index, &end, 10) : 0;

	if (index == NULL || *index == '\0' || *end != '\0' || i >= dashio_display_palette_size) {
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
		if (w->type == type) {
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

/* The title's font: the view's size for titles, scaled from a phone's width, and fitting the frame
 */
static const lv_font_t *title_font(const struct dashio_display_view *v, int32_t frame_h)
{
	int32_t size = v->ctrl_title_font_size * lv_obj_get_content_width(view_area) / 360;

	return dashio_display_font(MIN(size + 4, frame_h / 3));
}

static void show_control(const struct dashio_display_control *c,
			 const struct dashio_display_view *v)
{
	int32_t w = lv_obj_get_content_width(view_area);
	int32_t h = lv_obj_get_content_height(view_area);
	int32_t fx = c->x * w / DASHIO_DISPLAY_RATIO_ONE;
	int32_t fy = c->y * h / DASHIO_DISPLAY_RATIO_ONE;
	int32_t fw = MAX(c->width * w / DASHIO_DISPLAY_RATIO_ONE, 8);
	int32_t fh = MAX(c->height * h / DASHIO_DISPLAY_RATIO_ONE, 8);
	lv_color_t fg = dashio_display_color(v->ctrl_color, lv_color_white());

	if (num_shown == ARRAY_SIZE(shown)) {
		LOG_WRN("%s not shown: CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS is %d", c->id,
			CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS);
		return;
	}
	lv_obj_t *frame = plain_obj(view_area);

	lv_obj_set_pos(frame, fx, fy);
	lv_obj_set_size(frame, fw, fh);
	lv_obj_set_style_radius(frame, FRAME_RADIUS, 0);
	lv_obj_set_style_bg_color(frame,
				  dashio_display_color(v->ctrl_bkgnd_color, lv_color_black()), 0);
	lv_obj_set_style_bg_opa(frame, opacity(v->ctrl_bkgnd_transparency), 0);
	if (v->borders) {
		lv_obj_set_style_border_width(frame, 1, 0);
		lv_obj_set_style_border_color(frame, dashio_display_color(v->ctrl_border_color, fg),
					      0);
	}

	/* The title, at the top or bottom; the widget's area is the rest */
	int32_t area_y = 0;
	int32_t area_h = fh;

	if (c->title_pos != DASHIO_DISPLAY_TITLE_NONE && c->title[0] != '\0') {
		lv_obj_t *title = lv_label_create(frame);
		const lv_font_t *font = title_font(v, fh);
		int32_t title_h = lv_font_get_line_height(font) + TITLE_PAD;

		lv_label_set_text(title, c->title);
		lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);
		lv_obj_set_width(title, fw - 2 * TITLE_PAD);
		lv_obj_set_style_text_font(title, font, 0);
		lv_obj_set_style_text_color(title, fg, 0);
		lv_obj_set_style_text_align(title,
					    (c->title_pos == DASHIO_DISPLAY_TITLE_TOP_LEFT)
						    ? LV_TEXT_ALIGN_LEFT
						    : LV_TEXT_ALIGN_CENTER,
					    0);
		if (c->title_pos == DASHIO_DISPLAY_TITLE_BOTTOM) {
			lv_obj_align(title, LV_ALIGN_BOTTOM_MID, 0, -TITLE_PAD / 2);
		} else {
			lv_obj_align(title, LV_ALIGN_TOP_MID, 0, TITLE_PAD / 2);
			area_y = title_h;
		}
		area_h = MAX(fh - title_h, 4);
	}
	lv_obj_t *area = plain_obj(frame);

	lv_obj_set_pos(area, 0, area_y);
	lv_obj_set_size(area, fw, area_h);

	struct shown *s = &shown[num_shown++];

	s->widget = find_widget(c->type);
	s->ctx = (struct dashio_display_widget_ctx){
		.control = c,
		.view = v,
		.area = area,
		.width = fw,
		.height = area_h,
		.font = dashio_display_font(area_h / 2),
		.color = fg,
	};
	if (s->widget != NULL) {
		s->widget->create(&s->ctx);
	}
}

void dashio_display_view_show(uint16_t index)
{
	if (layout->num_views == 0) {
		return;
	}
	index %= layout->num_views;

	const struct dashio_display_view *v = &layout->views[index];

	LOG_INF("View %u: %s", index, v->title);
	current_view = index;
	num_shown = 0;
	lv_obj_clean(view_area);
	lv_obj_set_style_bg_color(lv_screen_active(),
				  dashio_display_color(v->color, lv_color_black()), 0);
	lv_label_set_text_fmt(header_title, "%s  %u/%u", v->title, index + 1, layout->num_views);

	for (uint16_t i = 0; i < v->num_controls; i++) {
		const struct dashio_display_control *c = &layout->controls[v->first_control + i];

		if (c->container == DASHIO_DISPLAY_NO_CONTAINER) {
			show_control(c, v);
		}
	}
	/* The controls' states, as the Dash app asks on opening the device */
	if (dashio_display_send("STATUS") != 0) {
		LOG_WRN("STATUS not sent");
	}
}

void dashio_display_view_next(int step)
{
	if (layout->num_views > 0) {
		dashio_display_view_show((current_view + layout->num_views + step) %
					 layout->num_views);
	}
}

void dashio_display_view_msg(const struct dashio_display_msg *msg)
{
	if (msg->num_fields < 1) {
		return;
	}
	const struct dashio_display_control *c =
		dashio_display_layout_find(layout, msg->type, msg->fields[0]);

	if (c == NULL || c->view != current_view) {
		return;
	}
	for (size_t i = 0; i < num_shown; i++) {
		if (shown[i].ctx.control == c && shown[i].widget != NULL) {
			shown[i].widget->update(&shown[i].ctx, msg);
			return;
		}
	}
}

int dashio_display_view_init(void)
{
	const struct device *display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));

	if (!device_is_ready(display)) {
		LOG_ERR("Display %s not ready", display->name);
		return -ENODEV;
	}
	lv_obj_t *screen = lv_screen_active();

	lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
	dashio_lv_set_scrollable(screen, false);

	lv_obj_t *header = plain_obj(screen);

	lv_obj_set_size(header, LV_PCT(100), HEADER_HEIGHT);
	lv_obj_set_style_bg_color(header, lv_color_hex(0x202020), 0);
	lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
	header_title = lv_label_create(header);
	lv_obj_set_style_text_color(header_title, lv_color_white(), 0);
	lv_obj_set_style_text_font(header_title, dashio_display_font(HEADER_HEIGHT - 6), 0);
	lv_obj_align(header_title, LV_ALIGN_LEFT_MID, 6, 0);

	view_area = plain_obj(screen);
	lv_obj_set_pos(view_area, 0, HEADER_HEIGHT);
	lv_obj_set_size(view_area, lv_display_get_horizontal_resolution(NULL),
			lv_display_get_vertical_resolution(NULL) - HEADER_HEIGHT);
	lv_obj_set_style_pad_all(view_area, 2, 0);
	lv_obj_update_layout(screen);

	dashio_display_view_show(0);
	lv_timer_handler();
	display_blanking_off(display);
	return 0;
}

uint32_t dashio_display_view_run(void)
{
	return lv_timer_handler();
}
