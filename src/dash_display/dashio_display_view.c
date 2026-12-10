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
#define PANEL_ROWS    3  // A panel's controls each take a third of it, or less when there are more
#define PANEL_ROW_MIN 40 // Rows no shorter than this: the panel scrolls

/* A control on the screen */
struct shown {
	const struct dashio_display_widget *widget; // NULL for a type the screen doesn't draw
	struct dashio_display_widget_ctx ctx;
};

static const struct dashio_display_layout *layout = &dashio_display_layout;
static struct shown shown[CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS];
static size_t num_shown;
static size_t num_in_view; // shown[] before an open panel's controls
static uint16_t current_view;
static lv_obj_t *header_title;
static lv_obj_t *view_area;
static lv_obj_t *panel;      // A Menu's or ButtonGroup's controls, over the view; NULL when closed
static lv_obj_t *wake_cover; // Over everything while the screen is off: the waking tap stops here

/* What keys and encoders move between: the header and the view's controls, or a panel's */
static lv_group_t *view_group;
static lv_group_t *panel_group; // NULL when no panel is open
static lv_group_t *sleep_group; // While the screen is off: the cover

/* What a tap asked for, done once LVGL returns */
static struct {
	int step;                                  // Views on (header)
	const struct dashio_display_control *open; // A container to open
	bool close;                                // The panel's close button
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

/* A control in a frame at fx, fy, fw by fh in parent: returns its place in shown[], or NULL */
static struct shown *show_control_at(const struct dashio_display_control *c,
				     const struct dashio_display_view *v, lv_obj_t *parent,
				     int32_t fx, int32_t fy, int32_t fw, int32_t fh)
{
	lv_color_t fg = dashio_display_color(v->ctrl_color, lv_color_white());

	if (num_shown == ARRAY_SIZE(shown)) {
		LOG_WRN("%s not shown: CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS is %d", c->id,
			CONFIG_DASHIO_DISPLAY_VIEW_CONTROLS);
		return NULL;
	}
	lv_obj_t *frame = plain_obj(parent);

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
	return s;
}

/* A control placed in its view, where the layout puts it */
static void show_control(const struct dashio_display_control *c,
			 const struct dashio_display_view *v)
{
	int32_t w = lv_obj_get_content_width(view_area);
	int32_t h = lv_obj_get_content_height(view_area);

	(void)show_control_at(c, v, view_area, c->x * w / DASHIO_DISPLAY_RATIO_ONE,
			      c->y * h / DASHIO_DISPLAY_RATIO_ONE,
			      MAX(c->width * w / DASHIO_DISPLAY_RATIO_ONE, 8),
			      MAX(c->height * h / DASHIO_DISPLAY_RATIO_ONE, 8));
}

/* A control's state slots: its own type's last message, then its second type's */
static char *state_slot(const struct dashio_display_control *c, size_t slot)
{
	return layout->states[(c - layout->controls) * DASHIO_DISPLAY_STATE_SLOTS + slot];
}

/* Keep a message's fields, tab separated, for when its control's view is shown again */
static void store(const struct dashio_display_control *c, const struct dashio_display_msg *msg)
{
	char *state = state_slot(c, (msg->type == c->type) ? 0 : 1);
	size_t len = 0;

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

	const struct dashio_display_view *v = &layout->views[index];

	LOG_INF("View %u: %s", index, v->title);
	current_view = index;
	num_shown = 0;
	panel = NULL; // view_area's child: cleaned with it
	lv_obj_clean(view_area);
	if (panel_group != NULL) {
		lv_group_delete(panel_group);
		panel_group = NULL;
		group_use(view_group);
	}
	lv_obj_set_style_bg_color(lv_screen_active(),
				  dashio_display_color(v->color, lv_color_black()), 0);
	lv_label_set_text_fmt(header_title, "%s  %u/%u", v->title, index + 1, layout->num_views);

	for (uint16_t i = 0; i < v->num_controls; i++) {
		const struct dashio_display_control *c = &layout->controls[v->first_control + i];

		if (c->container == DASHIO_DISPLAY_NO_CONTAINER) {
			show_control(c, v);
		}
	}
	num_in_view = num_shown;
	/* The values the controls had: each control's last message, then its second type's */
	for (size_t i = 0; i < num_shown; i++) {
		replay(&shown[i]);
	}
}

static void panel_close(void)
{
	if (panel != NULL) {
		lv_obj_delete(panel);
		panel = NULL;
		num_shown = num_in_view;
		lv_group_delete(panel_group);
		panel_group = NULL;
		group_use(view_group);
	}
}

static void panel_close_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);
	pending.close = true;
}

/* A Menu's or ButtonGroup's controls, a row each, in a panel over the view */
static void panel_open(const struct dashio_display_control *container)
{
	const struct dashio_display_view *v = &layout->views[current_view];
	uint16_t index = container - layout->controls;
	int32_t w = lv_obj_get_content_width(view_area);
	int32_t h = lv_obj_get_content_height(view_area);
	const lv_font_t *font = dashio_display_font(HEADER_HEIGHT - 6);
	int32_t bar_h = lv_font_get_line_height(font) + 2 * TITLE_PAD + 4;
	uint16_t n = 0;

	panel_close();
	for (uint16_t i = 0; i < v->num_controls; i++) {
		n += (layout->controls[v->first_control + i].container == index);
	}
	/* Keys move between the panel's close button and its controls only */
	panel_group = lv_group_create();
	group_use(panel_group);
	LOG_INF("Open %s: %u controls", container->id, n);

	panel = plain_obj(view_area);
	lv_obj_set_size(panel, w, h);
	lv_obj_set_style_bg_color(panel, dashio_display_color(v->color, lv_color_black()), 0);
	lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
	dashio_lv_set_clickable(panel, true); // Taps stop here, not on the view underneath

	/* The container's title, and a button to close it */
	lv_obj_t *close = lv_button_create(panel);
	lv_obj_t *close_label = lv_label_create(close);

	lv_obj_set_size(close, bar_h * 3 / 2, bar_h - 4);
	lv_obj_align(close, LV_ALIGN_TOP_RIGHT, -2, 2);
	lv_obj_set_style_shadow_width(close, 0, 0);
	lv_label_set_text(close_label, LV_SYMBOL_CLOSE);
	lv_obj_set_style_text_font(close_label, font, 0);
	lv_obj_center(close_label);
	lv_obj_add_event_cb(close, panel_close_clicked, LV_EVENT_CLICKED, NULL);

	lv_obj_t *title = lv_label_create(panel);

	lv_label_set_text(title, (container->title[0] != '\0') ? container->title : container->id);
	lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_width(title, w - bar_h * 2);
	lv_obj_set_style_text_font(title, font, 0);
	lv_obj_set_style_text_color(title, dashio_display_color(v->ctrl_color, lv_color_white()),
				    0);
	lv_obj_align(title, LV_ALIGN_TOP_LEFT, 4, (bar_h - lv_font_get_line_height(font)) / 2);

	/* The controls, a row each, scrolling when there are many */
	lv_obj_t *rows = plain_obj(panel);
	int32_t row_h = MAX((h - bar_h) / MAX(n, PANEL_ROWS), PANEL_ROW_MIN);
	int32_t y = 0;

	lv_obj_set_pos(rows, 0, bar_h);
	lv_obj_set_size(rows, w, h - bar_h);
	dashio_lv_set_scrollable(rows, true);
	for (uint16_t i = 0; i < v->num_controls; i++) {
		const struct dashio_display_control *c = &layout->controls[v->first_control + i];
		struct shown *s;

		if (c->container != index) {
			continue;
		}
		s = show_control_at(c, v, rows, 0, y, w, row_h - 2);
		if (s != NULL) {
			replay(s);
		}
		y += row_h;
	}
}

void dashio_display_open(const struct dashio_display_control *container)
{
	pending.open = container;
}

static void header_clicked(lv_event_t *e)
{
	ARG_UNUSED(e);
	pending.step++;
}

int dashio_display_send_control(const char *type_name, const struct dashio_display_control *c,
				const char *value)
{
	char body[64];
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

	if (c == NULL) {
		return;
	}
	store(c, msg);
	if (c->view != current_view) {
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

	view_group = lv_group_create();
	sleep_group = lv_group_create();
	group_use(view_group);

	lv_obj_t *header = plain_obj(screen);

	lv_obj_set_size(header, LV_PCT(100), HEADER_HEIGHT);
	lv_obj_set_style_bg_color(header, lv_color_hex(0x202020), 0);
	lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
	lv_obj_add_event_cb(header, header_clicked, LV_EVENT_CLICKED, NULL);
	lv_group_add_obj(view_group, header);
	dashio_display_focus_style(header);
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

	if (!screen_off && covered && !any_pressed()) {
		/* Woken, and let go: only now, so what woke it doesn't reach a control */
		covered = false;
		dashio_lv_set_hidden(wake_cover, true);
		keys_use((panel_group != NULL) ? panel_group : view_group);
	}
	if (pending.step == 0 && pending.open == NULL && !pending.close) {
		return next;
	}
	if (pending.step != 0) {
		dashio_display_view_next(pending.step); // Closes a panel too
	} else if (pending.close) {
		panel_close();
	} else {
		panel_open(pending.open);
	}
	pending.step = 0;
	pending.open = NULL;
	pending.close = false;
	return 0; // Draw it now
}
