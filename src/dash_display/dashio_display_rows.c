/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The controls of an open Menu or ButtonGroup, as rows of the app's pop-up (its settings table:
 * KBSettings' cells), or a ButtonGroup's buttons as cells of a grid. A row is a widget like a
 * control in a view: it gets the control's messages and sends what the app would.
 *
 * In a Menu: a Button is an action (a pill in its state's colour) or, with the Switch icon, a
 * switch; a Slider is a slider with its value; a Selector shows its item and opens its list; a
 * TextBox shows its text. A ButtonGroup's buttons are actions, or cells of a grid.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_number.h"
#include "dashio_display_widget.h"

/* KBSettings' sizes, in points */
#define ROW_HALF          4.0f
#define ROW_STD           8.0f
#define ROW_DBL           16.0f
#define ROW_FONT          17.0f
#define ROW_LINE          1.2f  // A line of text, of its font's size
#define ROW_ICON          28.0f // CELL_ICON_SIZE
#define ROW_ICON_BOX      44.0f // The icon's column, TYPICAL_CELL_HEIGHT
#define ROW_TYPICAL       44.0f
#define ROW_ACTION        56.0f
#define ROW_SLIDER        70.0f
#define ROW_PILL_RADIUS   20.0f // An action's pill: the 44 point icon size / 2 - 2
#define ROW_LABEL_Y       4.0f  // A value's offset down
#define ROW_THUMB_W       37.0f // A slider's thumb: a capsule, as iOS 26 draws it
#define ROW_THUMB_H       24.0f
#define ROW_TRACK         6.0f
#define ROW_SWITCH_W      51.0f
#define ROW_SWITCH_H      31.0f
#define ROW_SWITCH_THUMB  27.0f
#define CELL_RADIUS       12.0f // A grid cell's, and its label's three quarters of it
#define CELL_LABEL_RADIUS 9.0f
#define GREY_OPA          77  // No value: the fill's contrasting colour at 0.3
#define FADE_OPA          128 // A value's text: the control colour at 0.5
#define ENTRY_OPA         26  // A switch's off track, a slider's: the background's contrast at 0.1
#define SEPARATOR_OPA     153
#define DARK_GREY         0x555555 // UIColor.darkGray: an action's outline
#define SEPARATOR         0x545458
#define SLIDER_PRECISION  3 // Significant figures, as the app's Menu shows a slider's value

static __maybe_unused int32_t px(const struct dashio_display_widget_ctx *ctx, float points)
{
	return dashio_display_px(ctx, points);
}

static __maybe_unused const lv_font_t *row_font(const struct dashio_display_widget_ctx *ctx)
{
	return dashio_display_font_size(px(ctx, ROW_FONT));
}

/* One line of text at the row's font, or smaller to fit width */
static __maybe_unused void row_text(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
				    const lv_area_t *area, const char *text, lv_color_t color,
				    lv_opa_t opa, lv_text_align_t align)
{
	const lv_font_t *font = row_font(ctx);

	for (int32_t h = px(ctx, ROW_FONT);
	     dashio_draw_text_width(text, font) > lv_area_get_width(area) && h > 1; h--) {
		font = dashio_display_font_size(h);
	}
	dashio_draw_text(layer, area, text, font, color, opa, align);
}

/*
 * A row's parts, as KBSettings lays out a cell: the icon's column 8 points in (44 points wide
 * when there's an icon), and the info area 8 points right of it, to 16 points from the right
 * and 8 points in from the top and bottom
 */
static __maybe_unused lv_area_t row_info(const struct dashio_display_widget_ctx *ctx,
					 const lv_area_t *a, bool icon)
{
	int32_t x1 =
		a->x1 + px(ctx, ROW_STD) + (icon ? px(ctx, ROW_ICON_BOX) : 0) + px(ctx, ROW_STD);

	return (lv_area_t){.x1 = x1,
			   .y1 = a->y1 + px(ctx, ROW_STD),
			   .x2 = a->x2 - px(ctx, ROW_DBL),
			   .y2 = a->y2 - px(ctx, ROW_STD)};
}

/* The line under a row, from 16 points in */
static __maybe_unused void
row_separator(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx, const lv_area_t *a)
{
	lv_area_t line = {.x1 = a->x1 + px(ctx, ROW_DBL), .x2 = a->x2, .y1 = a->y2, .y2 = a->y2};

	dashio_draw_rect(layer, &line, 0, 0, lv_color_hex(SEPARATOR), SEPARATOR_OPA);
}

/* The description label: from the info area's left, a line high from its top */
static __maybe_unused lv_area_t row_label(const struct dashio_display_widget_ctx *ctx,
					  const lv_area_t *info, int32_t right)
{
	return (lv_area_t){.x1 = info->x1 + px(ctx, ROW_HALF),
			   .y1 = info->y1,
			   .x2 = right,
			   .y2 = info->y1 + px(ctx, ROW_FONT * ROW_LINE) - 1};
}

static __maybe_unused lv_color_t grey(const struct dashio_display_widget_ctx *ctx)
{
	return dashio_display_contrast(ctx->fill);
}

static __maybe_unused void row_input(const struct dashio_display_widget_ctx *ctx)
{
	dashio_lv_set_clickable(ctx->area, true);
	if (lv_group_get_default() != NULL && lv_obj_get_group(ctx->area) == NULL) {
		lv_group_add_obj(lv_group_get_default(), ctx->area);
	}
	dashio_display_focus_style(ctx->area);
}

/* A typical row's height */
static __maybe_unused float typical_height(const struct dashio_display_control *c)
{
	ARG_UNUSED(c);
	return ROW_TYPICAL;
}

#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_BUTTON)
/* Button: an action, a switch, or a grid's cell */

#define BUTTON_ON  BIT(0)
#define BUTTON_OFF BIT(1)

static bool button_switch(const struct dashio_display_control *c)
{
	int icon = dashio_display_icon_find(c->params.button.icon);

	return icon >= 0 && strcmp(dashio_display_icon_names[icon], "Switch") == 0;
}

static float button_height(const struct dashio_display_control *c)
{
	return button_switch(c) ? ROW_TYPICAL : ROW_ACTION;
}

/* The app's text for a Button in a pop-up: its text, else its title */
static const char *button_text(const struct dashio_display_control *c)
{
	return (c->params.button.text[0] != '\0') ? c->params.button.text : c->title;
}

/* The colour for the button's state: on, off, or NA greyed */
static lv_color_t button_color(const struct dashio_display_widget_ctx *ctx, lv_opa_t *opa)
{
	const struct dashio_display_button *p = &ctx->control->params.button;
	uint8_t has = ctx->state->has;

	*opa = (has & (BUTTON_ON | BUTTON_OFF)) ? LV_OPA_COVER : GREY_OPA;
	if (has & BUTTON_ON) {
		return dashio_display_color(p->on_color, lv_palette_main(LV_PALETTE_GREEN));
	}
	if (has & BUTTON_OFF) {
		return dashio_display_color(p->off_color, lv_palette_main(LV_PALETTE_GREY));
	}
	return grey(ctx);
}

/*
 * A grid's cell: KBSettings' ActionCollectionViewCell. Its text on a rounded label in the
 * button's colour, filling the cell less 8 points, or with an icon, the label along the bottom
 * and the icon above it. scripts/dashio_display_geom.py works out the icon's size as this does.
 */
static void button_cell_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			     const lv_area_t *a)
{
	const struct dashio_display_control *c = ctx->control;
	int icon = dashio_display_icon_find(c->params.button.icon);
	const char *text = button_text(c);
	lv_opa_t opa;
	lv_color_t color = button_color(ctx, &opa);
	int32_t in = px(ctx, ROW_HALF); // The cell's image view, inset
	int32_t bottom = a->y2 + 1 - in - px(ctx, ROW_HALF);
	int32_t radius = px(ctx, CELL_LABEL_RADIUS);

	if (icon < 0) {
		lv_area_t label = {.x1 = a->x1 + in + in,
				   .y1 = a->y1 + in + in,
				   .x2 = a->x2 - in - in,
				   .y2 = a->y2 - in - in};

		dashio_draw_rect(layer, &label, radius, 0, color, opa);
		row_text(layer, ctx, &label, text, ctx->color, LV_OPA_COVER, LV_TEXT_ALIGN_CENTER);
		return;
	}
	int32_t top = a->y1 + in + px(ctx, ROW_STD);
	int32_t icon_bottom = bottom;

	if (text[0] != '\0') {
		lv_area_t label = {.x1 = a->x1 + in + in,
				   .y1 = bottom - px(ctx, ROW_FONT * ROW_LINE),
				   .x2 = a->x2 - in - in,
				   .y2 = bottom - 1};

		dashio_draw_rect(layer, &label, radius, 0, color, opa);
		row_text(layer, ctx, &label, text, ctx->color, LV_OPA_COVER, LV_TEXT_ALIGN_CENTER);
		icon_bottom = label.y1 - px(ctx, ROW_HALF);
	}
	(void)dashio_display_icon_draw(layer, icon, (a->x1 + a->x2 + 1) / 2,
				       (top + icon_bottom) / 2, icon_bottom - top, ctx->color,
				       LV_OPA_COVER);
}

/* An iOS switch, w by h, its right edge at right, centred on cy */
static void row_switch(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
		       int32_t right, int32_t cy, bool on, lv_color_t on_color,
		       lv_color_t thumb_color, lv_opa_t opa)
{
	int32_t w = px(ctx, ROW_SWITCH_W);
	int32_t h = px(ctx, ROW_SWITCH_H);
	lv_area_t track = dashio_draw_area(right - w + 1, cy - h / 2, w, h);
	float r = px(ctx, ROW_SWITCH_THUMB) / 2.0f;
	int32_t gap = (h - px(ctx, ROW_SWITCH_THUMB)) / 2;

	dashio_draw_rect(layer, &track, LV_RADIUS_CIRCLE, 0,
			 on ? on_color : dashio_display_contrast(ctx->fill), on ? opa : ENTRY_OPA);
	dashio_draw_dot(layer,
			on ? (int32_t)(track.x2 - gap - r + 1) : (int32_t)(track.x1 + gap + r), cy,
			r, thumb_color, opa);
}

static void button_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_control *c = ctx->control;
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);
	if (ctx->cell) {
		button_cell_draw(layer, ctx, &a);
		return;
	}

	int icon = dashio_display_icon_find(c->params.button.icon);
	lv_opa_t opa;
	lv_color_t color = button_color(ctx, &opa);

	if (button_switch(c)) {
		/* SMSwitchSetting: the title, and a switch on the right */
		lv_area_t info = row_info(ctx, &a, false);
		bool known = (ctx->state->has & (BUTTON_ON | BUTTON_OFF)) != 0;
		lv_area_t label = row_label(ctx, &info, info.x2 - px(ctx, ROW_SWITCH_W + ROW_STD));
		int32_t cy = (info.y1 + info.y2) / 2;

		label.y1 = cy - px(ctx, ROW_FONT * ROW_LINE) / 2;
		label.y2 = label.y1 + px(ctx, ROW_FONT * ROW_LINE) - 1;
		row_text(layer, ctx, &label, button_text(c), ctx->color, LV_OPA_COVER,
			 LV_TEXT_ALIGN_LEFT);
		row_switch(
			layer, ctx, info.x2, cy, (ctx->state->has & BUTTON_OFF) == 0,
			known ? dashio_display_color(c->params.button.on_color,
						     lv_palette_main(LV_PALETTE_GREEN))
			      : grey(ctx),
			known ? dashio_display_color(c->params.button.off_color, lv_color_white())
			      : grey(ctx),
			known ? LV_OPA_COVER : GREY_OPA);
		row_separator(layer, ctx, &a);
		return;
	}

	/* SMAction: a pill in the state's colour, outlined dark grey, the text centred */
	lv_area_t info = row_info(ctx, &a, icon >= 0);
	int32_t radius = MIN(px(ctx, ROW_PILL_RADIUS), lv_area_get_height(&info) / 2);

	dashio_draw_rect(layer, &info, radius, 0, color, opa);
	dashio_draw_rect(layer, &info, radius, 1, lv_color_hex(DARK_GREY), LV_OPA_COVER);
	lv_area_t label = {.x1 = info.x1 + radius / 2,
			   .x2 = info.x2 - radius / 2,
			   .y1 = info.y1 + px(ctx, ROW_STD),
			   .y2 = info.y2 - px(ctx, ROW_STD)};

	row_text(layer, ctx, &label, button_text(c), ctx->color, LV_OPA_COVER,
		 LV_TEXT_ALIGN_CENTER);
	if (icon >= 0) {
		/* The icon's column: 8 points in, then the icon 8 points into it */
		int32_t size = px(ctx, ROW_ICON);
		int32_t x = a.x1 + px(ctx, ROW_STD) + px(ctx, ROW_STD) + size / 2;

		(void)dashio_display_icon_draw(layer, icon, x, (info.y1 + info.y2) / 2, size,
					       ctx->color, LV_OPA_COVER);
	}
	row_separator(layer, ctx, &a);
}

static void button_clicked(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);

	if (ctx->control->params.button.enabled) {
		(void)dashio_display_send_control("BTTN", ctx->control, NULL);
	}
}

static void button_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_add_event_cb(ctx->area, button_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	lv_obj_add_event_cb(ctx->area, button_clicked, LV_EVENT_CLICKED, (void *)ctx);
	row_input(ctx);
}

static void button_update(const struct dashio_display_widget_ctx *ctx,
			  const struct dashio_display_msg *msg)
{
	if (msg->num_fields < 2) {
		return;
	}
	ctx->state->has = (strcmp(msg->fields[1], "ON") == 0)    ? BUTTON_ON
			  : (strcmp(msg->fields[1], "OFF") == 0) ? BUTTON_OFF
								 : 0;
	lv_obj_invalidate(ctx->area);
}

DASHIO_DISPLAY_ROW_DEFINE(button, DASHIO_CONTROL_BUTTON, button_height, button_create,
			  button_update);
#endif /* CONFIG_DASHIO_DISPLAY_BUTTON */

#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_SLIDER)
/*
 * Slider: SMSliderSetting, an iOS slider. The title and the value above it; the track in the
 * bar's colour to the thumb, the thumb in the knob's. Sent when let go, as the app's Menu does.
 */

#define SLIDER_VALUE 0
#define SLIDER_HELD  1 // values[1]: the value while being dragged

static float slider_height(const struct dashio_display_control *c)
{
	ARG_UNUSED(c);
	return ROW_SLIDER;
}

/* The track's left and right ends, for the thumb's centre */
static void slider_track(const struct dashio_display_widget_ctx *ctx, const lv_area_t *info,
			 int32_t *x1, int32_t *x2)
{
	int32_t r = px(ctx, ROW_THUMB_W) / 2;

	*x1 = info->x1 + r;
	*x2 = info->x2 - r;
}

static void slider_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_slider *p = &ctx->control->params.slider;
	const struct dashio_display_widget_state *st = ctx->state;
	lv_layer_t *layer = lv_event_get_layer(e);
	bool held = lv_obj_has_state(ctx->area, LV_STATE_PRESSED);
	bool known = (st->has & BIT(SLIDER_VALUE)) != 0 || held;
	double value =
		held ? st->values[SLIDER_HELD]
		     : ((st->has & BIT(SLIDER_VALUE)) ? st->values[SLIDER_VALUE] : (double)p->min);
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);

	lv_area_t info = row_info(ctx, &a, false);
	char text[24];
	const lv_font_t *font = row_font(ctx);
	int32_t value_w;

	dashio_display_number(text, sizeof(text), value, SLIDER_PRECISION);
	value_w = dashio_draw_text_width(text, font);

	lv_area_t label = row_label(ctx, &info, info.x2 - value_w - px(ctx, ROW_STD));
	lv_area_t value_at = {.x1 = info.x2 - value_w,
			      .x2 = info.x2,
			      .y1 = info.y1 + px(ctx, ROW_LABEL_Y),
			      .y2 = info.y1 + px(ctx, ROW_LABEL_Y + ROW_FONT * ROW_LINE) - 1};

	row_text(layer, ctx, &label, ctx->control->title, ctx->color, LV_OPA_COVER,
		 LV_TEXT_ALIGN_LEFT);
	dashio_draw_text(layer, &value_at, text, font, ctx->color, FADE_OPA, LV_TEXT_ALIGN_RIGHT);

	/* The slider, below the title */
	int32_t x1, x2;
	int32_t cy = (label.y2 + 1 + info.y2) / 2;
	float range = p->max - p->min;
	float f = (range != 0.0f) ? (float)((value - (double)p->min) / (double)range) : 0.0f;
	slider_track(ctx, &info, &x1, &x2);

	int32_t tx = x1 + (int32_t)(CLAMP(f, 0.0f, 1.0f) * (float)(x2 - x1));

	int32_t th = MAX(px(ctx, ROW_TRACK), 2);
	lv_area_t track = dashio_draw_area(info.x1, cy - th / 2, lv_area_get_width(&info), th);
	lv_area_t done = track;

	done.x2 = tx;
	dashio_draw_rect(layer, &track, th / 2, 0, dashio_display_contrast(ctx->fill), ENTRY_OPA);
	dashio_draw_rect(layer, &done, th / 2, 0,
			 known ? dashio_display_color(p->bar_color, ctx->color) : grey(ctx),
			 known ? LV_OPA_COVER : GREY_OPA);
	int32_t tw = px(ctx, ROW_THUMB_W);
	int32_t tth = px(ctx, ROW_THUMB_H);
	lv_area_t thumb = dashio_draw_area(tx - tw / 2, cy - tth / 2, tw, tth);

	dashio_draw_rect(layer, &thumb, LV_RADIUS_CIRCLE, 0,
			 known ? dashio_display_color(p->knob_color, lv_color_white()) : grey(ctx),
			 known ? LV_OPA_COVER : GREY_OPA);
	row_separator(layer, ctx, &a);
}

/* The value at the touch */
static void slider_pressing(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_slider *p = &ctx->control->params.slider;
	lv_indev_t *indev = lv_indev_active();
	lv_point_t at;
	lv_area_t a;
	int32_t x1, x2;

	if (indev == NULL || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) {
		return;
	}
	lv_indev_get_point(indev, &at);
	lv_obj_get_coords(ctx->area, &a);

	lv_area_t info = row_info(ctx, &a, false);

	slider_track(ctx, &info, &x1, &x2);

	float f = (x2 > x1) ? (float)(at.x - x1) / (float)(x2 - x1) : 0.0f;

	ctx->state->values[SLIDER_HELD] =
		(double)p->min + (double)(CLAMP(f, 0.0f, 1.0f) * (p->max - p->min));
	lv_obj_invalidate(ctx->area);
}

static void slider_released(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	lv_indev_t *indev = lv_indev_active();

	if (indev == NULL || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER ||
	    !ctx->control->params.slider.enabled) {
		return;
	}
	ctx->state->values[SLIDER_VALUE] = ctx->state->values[SLIDER_HELD];
	ctx->state->has |= BIT(SLIDER_VALUE);
	(void)dashio_display_send_float("SLDR", ctx->control,
					(float)ctx->state->values[SLIDER_VALUE]);
	lv_obj_invalidate(ctx->area);
}

/* Keys and an encoder: 5% of the range a step, sent at once */
static void slider_key(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_slider *p = &ctx->control->params.slider;
	uint32_t key = lv_event_get_key(e);
	double step = (double)(p->max - p->min) / 20;
	double v = (ctx->state->has & BIT(SLIDER_VALUE)) ? ctx->state->values[SLIDER_VALUE]
							 : (double)p->min;

	if (key == LV_KEY_RIGHT || key == LV_KEY_UP) {
		v += step;
	} else if (key == LV_KEY_LEFT || key == LV_KEY_DOWN) {
		v -= step;
	} else {
		return;
	}
	v = CLAMP(v, (double)MIN(p->min, p->max), (double)MAX(p->min, p->max));
	ctx->state->values[SLIDER_VALUE] = v;
	ctx->state->has |= BIT(SLIDER_VALUE);
	(void)dashio_display_send_float("SLDR", ctx->control, (float)v);
	lv_obj_invalidate(ctx->area);
}

static void slider_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_add_event_cb(ctx->area, slider_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	if (ctx->control->params.slider.enabled) {
		lv_obj_add_event_cb(ctx->area, slider_pressing, LV_EVENT_PRESSING, (void *)ctx);
		lv_obj_add_event_cb(ctx->area, slider_released, LV_EVENT_RELEASED, (void *)ctx);
		lv_obj_add_event_cb(ctx->area, slider_key, LV_EVENT_KEY, (void *)ctx);
		row_input(ctx);
	}
}

static void slider_update(const struct dashio_display_widget_ctx *ctx,
			  const struct dashio_display_msg *msg)
{
	double value;

	if (msg->type != DASHIO_CONTROL_SLIDER || msg->num_fields < 2 ||
	    lv_obj_has_state(ctx->area, LV_STATE_PRESSED)) {
		return; // A row shows the slider's value, not its bar
	}
	if (dashio_display_parse_double(msg->fields[1], &value)) {
		ctx->state->values[SLIDER_VALUE] = value;
		ctx->state->has |= BIT(SLIDER_VALUE);
	} else {
		ctx->state->has &= ~BIT(SLIDER_VALUE);
	}
	lv_obj_invalidate(ctx->area);
}

DASHIO_DISPLAY_ROW_DEFINE(slider, DASHIO_CONTROL_SLIDER, slider_height, slider_create,
			  slider_update);
#endif /* CONFIG_DASHIO_DISPLAY_SLIDER */

#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_SELECTOR)
/*
 * Selector: SMTextSelectorSetting. The title, and the item chosen on the right, greyed, with a
 * chevron; tapped, it opens the list.
 */

#define SELECTOR_INDEX 0

/* The item the selector shows, from its last message, else the layout's items */
static void selector_item(const struct dashio_display_widget_ctx *ctx, char *buf, size_t size)
{
	const struct dashio_display_selector *p = &ctx->control->params.selector;
	const char *kept = dashio_display_kept(ctx->control, 0);
	char *end;
	const char *field;
	unsigned long index;

	buf[0] = '\0';
	/* "<id>\t<index>[\t<item>...]" */
	field = strchr(kept, '\t');
	if (field == NULL) {
		return;
	}
	index = strtoul(field + 1, &end, 10);
	if (end == field + 1 || (*end != '\0' && *end != '\t')) {
		return;
	}
	if (*end == '\t') {
		const char *item = end + 1;

		for (unsigned long i = 0; i < index && item != NULL; i++) {
			item = strchr(item, '\t');
			item = (item != NULL) ? item + 1 : NULL;
		}
		if (item != NULL) {
			size_t n = strcspn(item, "\t");

			snprintf(buf, size, "%.*s", (int)n, item);
		}
	} else if (index < p->num_items) {
		snprintf(buf, size, "%s", p->items[index]);
	}
}

static void selector_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	char item[48];
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);

	lv_area_t info = row_info(ctx, &a, false);
	int32_t cy = (info.y1 + info.y2) / 2;
	int32_t line = px(ctx, ROW_FONT * ROW_LINE);
	int32_t chevron = px(ctx, ROW_STD);
	const lv_font_t *font = row_font(ctx);

	selector_item(ctx, item, sizeof(item));

	int32_t item_w = MIN(dashio_draw_text_width(item, font), lv_area_get_width(&info) / 2);
	lv_area_t label = {.x1 = info.x1 + px(ctx, ROW_HALF),
			   .x2 = info.x2 - chevron - px(ctx, ROW_STD) - item_w - px(ctx, ROW_STD),
			   .y1 = cy - line / 2,
			   .y2 = cy - line / 2 + line - 1};
	lv_area_t item_at = {.x1 = info.x2 - chevron - px(ctx, ROW_STD) - item_w,
			     .x2 = info.x2 - chevron - px(ctx, ROW_STD),
			     .y1 = label.y1,
			     .y2 = label.y2};

	row_text(layer, ctx, &label, ctx->control->title, ctx->color, LV_OPA_COVER,
		 LV_TEXT_ALIGN_LEFT);
	/* Picked here, and greyed out until the device replies */
	row_text(layer, ctx, &item_at, item, ctx->state->na ? grey(ctx) : ctx->color,
		 ctx->state->na ? GREY_OPA : FADE_OPA, LV_TEXT_ALIGN_RIGHT);

	/* The chevron, > */
	int32_t h = chevron / 2;
	int32_t x = info.x2 - h;
	int32_t lw = MAX(px(ctx, 2.0f), 1);

	dashio_draw_spoke(layer, x, cy, 0, (float)h * 1.414f, 225.0f, lw, ctx->color, true);
	dashio_draw_spoke(layer, x, cy, 0, (float)h * 1.414f, 135.0f, lw, ctx->color, true);
	row_separator(layer, ctx, &a);
}

static void selector_clicked(lv_event_t *e)
{
	dashio_display_choose(dashio_display_event_ctx(e)->control);
}

static void selector_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_add_event_cb(ctx->area, selector_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	lv_obj_add_event_cb(ctx->area, selector_clicked, LV_EVENT_CLICKED, (void *)ctx);
	row_input(ctx);
}

static void selector_update(const struct dashio_display_widget_ctx *ctx,
			    const struct dashio_display_msg *msg)
{
	ARG_UNUSED(msg);
	ctx->state->na = false;
	lv_obj_invalidate(ctx->area); // Drawn from the kept message
}

DASHIO_DISPLAY_ROW_DEFINE(selector, DASHIO_CONTROL_SELECTOR, typical_height, selector_create,
			  selector_update);
#endif /* CONFIG_DASHIO_DISPLAY_SELECTOR */

#if IS_ENABLED(CONFIG_DASHIO_DISPLAY_TEXT_BOX)
/*
 * TextBox: SMTextSetting. The title (and its units) on the left, the text on the right in the
 * colour the device sent, or the control colour. With a keyboard type, a tap opens its input.
 */

static void text_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_text *p = &ctx->control->params.text;
	lv_layer_t *layer = lv_event_get_layer(e);
	const char *kept = dashio_display_kept(ctx->control, 0);
	char title[48];
	char text[48] = "";
	lv_color_t color = ctx->color;
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);

	/* "<id>\t<text>[\t<colour>]" */
	const char *field = strchr(kept, '\t');

	if (field != NULL) {
		const char *color_field;

		field++;
		snprintf(text, sizeof(text), "%.*s", (int)strcspn(field, "\t"), field);
		color_field = strchr(field, '\t');
		if (color_field != NULL) {
			color = dashio_display_msg_color(color_field + 1, ctx->color);
		}
	}
	if (p->units[0] != '\0') {
		snprintf(title, sizeof(title), "%s (%s)", ctx->control->title, p->units);
	} else {
		snprintf(title, sizeof(title), "%s", ctx->control->title);
	}

	lv_area_t info = row_info(ctx, &a, false);
	int32_t cy = (info.y1 + info.y2) / 2;
	int32_t line = px(ctx, ROW_FONT * ROW_LINE);
	int32_t text_w =
		MIN(dashio_draw_text_width(text, row_font(ctx)), lv_area_get_width(&info) / 2);
	lv_area_t label = {.x1 = info.x1 + px(ctx, ROW_HALF),
			   .x2 = info.x2 - text_w - px(ctx, ROW_STD),
			   .y1 = cy - line / 2,
			   .y2 = cy - line / 2 + line - 1};
	lv_area_t text_at = {.x1 = info.x2 - text_w, .x2 = info.x2, .y1 = label.y1, .y2 = label.y2};

	row_text(layer, ctx, &label, title, ctx->color, LV_OPA_COVER, LV_TEXT_ALIGN_LEFT);
	row_text(layer, ctx, &text_at, text, ctx->state->na ? grey(ctx) : color,
		 ctx->state->na ? GREY_OPA : LV_OPA_COVER, LV_TEXT_ALIGN_RIGHT);
	row_separator(layer, ctx, &a);
}

static void text_clicked(lv_event_t *e)
{
	dashio_display_enter_text(dashio_display_event_ctx(e)->control);
}

static void text_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_add_event_cb(ctx->area, text_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	if (ctx->control->params.text.keyboard != DASHIO_DISPLAY_KBD_NONE) {
		lv_obj_add_event_cb(ctx->area, text_clicked, LV_EVENT_CLICKED, (void *)ctx);
		row_input(ctx);
	}
}

static void text_update(const struct dashio_display_widget_ctx *ctx,
			const struct dashio_display_msg *msg)
{
	if (msg->type == ctx->control->type) {
		ctx->state->na = false;
	}
	lv_obj_invalidate(ctx->area); // Drawn from the kept message
}

DASHIO_DISPLAY_ROW_DEFINE(text, DASHIO_CONTROL_TEXT, typical_height, text_create, text_update);
#endif /* CONFIG_DASHIO_DISPLAY_TEXT_BOX */
