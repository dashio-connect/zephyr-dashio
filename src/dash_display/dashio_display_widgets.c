/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The first widgets: Dial, Knob, Slider, Button, TextBox, Selector, and Menu and ButtonGroup as
 * buttons. Each draws in its control's area; its objects are the area's children, in the order it
 * creates them. Their look follows the Dash app's controls loosely for now (#44).
 *
 * Touched, a widget sends the device what the Dash app would, and shows what the device sends back:
 * a Button doesn't change colour until the device says it's on. A Knob or Slider being dragged
 * ignores the device's values until it's let go.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_widget.h"

#define ARC_STEPS     1000 // An arc's or slider's range: the control's min to max
#define ARC_DIM_OPA   LV_OPA_30
#define VALUE_LEN     24
#define NO_VALUE_TEXT "--"

/* Where value is between min and max, in ARC_STEPS */
static int32_t steps(float value, float min, float max)
{
	if (max <= min) {
		return 0;
	}
	float f = (value - min) / (max - min);

	return (int32_t)(CLAMP(f, 0.0f, 1.0f) * ARC_STEPS);
}

/* A control's value, from where a Knob or Slider is set, ARC_STEPS between min and max */
static float value_of(int32_t at, float min, float max)
{
	return min + (max - min) * (float)at / ARC_STEPS;
}

/* Being dragged: the device's values wait until it's let go */
static bool held(lv_obj_t *obj)
{
	return lv_obj_has_state(obj, LV_STATE_PRESSED);
}

static lv_obj_t *value_label(const struct dashio_display_widget_ctx *ctx, lv_obj_t *parent)
{
	lv_obj_t *label = lv_label_create(parent);

	lv_label_set_text(label, NO_VALUE_TEXT);
	lv_obj_set_style_text_font(label, ctx->font, 0);
	lv_obj_set_style_text_color(label, ctx->color, 0);
	return label;
}

/* An arc as large as fits the area, centred, sweeping 270 degrees from bottom left */
static lv_obj_t *round_arc(const struct dashio_display_widget_ctx *ctx, lv_color_t indicator,
			   int32_t width_div)
{
	int32_t size = MIN(ctx->width, ctx->height) - 4;
	lv_obj_t *arc = lv_arc_create(ctx->area);

	lv_obj_set_size(arc, size, size);
	lv_obj_center(arc);
	lv_arc_set_bg_angles(arc, 135, 45);
	lv_arc_set_range(arc, 0, ARC_STEPS);
	lv_arc_set_value(arc, 0);
	lv_obj_set_style_arc_width(arc, MAX(size / width_div, 2), LV_PART_MAIN);
	lv_obj_set_style_arc_width(arc, MAX(size / width_div, 2), LV_PART_INDICATOR);
	lv_obj_set_style_arc_color(arc, ctx->color, LV_PART_MAIN);
	lv_obj_set_style_arc_opa(arc, ARC_DIM_OPA, LV_PART_MAIN);
	lv_obj_set_style_arc_color(arc, indicator, LV_PART_INDICATOR);
	lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
	lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
	return arc;
}

/* Dial: "\t<id>\tDIAL\t<control>\t<value>\n" */

static void dial_create(const struct dashio_display_widget_ctx *ctx)
{
	const struct dashio_display_dial *p = &ctx->control->params.dial;
	lv_color_t fill = dashio_display_color(p->fill_color, lv_palette_main(LV_PALETTE_BLUE));
	lv_obj_t *arc = round_arc(ctx, fill, (p->style == DASHIO_DISPLAY_DIAL_BAR) ? 8 : 3);

	lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
	dashio_lv_set_clickable(arc, false);

	lv_obj_t *label = value_label(ctx, ctx->area);

	lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, 0);
	if (p->number_pos == DASHIO_DISPLAY_NUMBER_OFF) {
		dashio_lv_set_hidden(label, true);
	}
}

static void dial_update(const struct dashio_display_widget_ctx *ctx,
			const struct dashio_display_msg *msg)
{
	const struct dashio_display_dial *p = &ctx->control->params.dial;
	lv_obj_t *arc = lv_obj_get_child(ctx->area, 0);
	lv_obj_t *label = lv_obj_get_child(ctx->area, 1);
	char text[VALUE_LEN];
	float value;

	if (msg->num_fields < 2 || !dashio_display_parse_float(msg->fields[1], &value)) {
		lv_arc_set_value(arc, 0);
		lv_label_set_text(label, NO_VALUE_TEXT);
		return;
	}
	bool red = p->red_value > p->min && p->red_value < p->max && value >= p->red_value;
	lv_color_t fill = dashio_display_color(p->fill_color, lv_palette_main(LV_PALETTE_BLUE));

	lv_obj_set_style_arc_color(arc, red ? lv_palette_main(LV_PALETTE_RED) : fill,
				   LV_PART_INDICATOR);
	lv_arc_set_value(arc, steps(value, p->min, p->max));
	dashio_display_format(text, sizeof(text), value, p->precision, p->units);
	lv_label_set_text(label, text);
}

DASHIO_DISPLAY_WIDGET_DEFINE(dial, DASHIO_CONTROL_DIAL, dial_create, dial_update);

/* Knob: "\t<id>\tKNOB\t<control>\t<value>\n" for the knob, KBDL for its dial */

static void knob_released(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_knob *p = &ctx->control->params.knob;

	(void)dashio_display_send_float(
		"KNOB", ctx->control,
		value_of(lv_arc_get_value(lv_event_get_target_obj(e)), p->min, p->max));
}

static void knob_create(const struct dashio_display_widget_ctx *ctx)
{
	const struct dashio_display_knob *p = &ctx->control->params.knob;
	lv_obj_t *arc = round_arc(
		ctx, dashio_display_color(p->dial_color, lv_palette_main(LV_PALETTE_BLUE)), 10);

	lv_obj_set_style_bg_color(
		arc, dashio_display_color(p->knob_color, lv_palette_main(LV_PALETTE_RED)),
		LV_PART_KNOB);
	lv_obj_add_event_cb(arc, knob_released, LV_EVENT_RELEASED, (void *)ctx);

	lv_obj_t *label = value_label(ctx, ctx->area);

	lv_obj_center(label);
}

static void knob_update(const struct dashio_display_widget_ctx *ctx,
			const struct dashio_display_msg *msg)
{
	const struct dashio_display_knob *p = &ctx->control->params.knob;
	lv_obj_t *arc = lv_obj_get_child(ctx->area, 0);
	lv_obj_t *label = lv_obj_get_child(ctx->area, 1);
	char text[VALUE_LEN];
	float value;

	if (msg->num_fields < 2 || !dashio_display_parse_float(msg->fields[1], &value)) {
		return;
	}
	if (msg->type == DASHIO_CONTROL_KNOB && !held(arc)) {
		lv_arc_set_value(arc, steps(value, p->min, p->max));
	}
	/* The value shown: the dial's, or the knob's when the dial follows it */
	if (msg->type == DASHIO_CONTROL_KNOB_DIAL || p->dial_follows) {
		dashio_display_format(text, sizeof(text), value, 1, "");
		lv_label_set_text(label, text);
	}
}

DASHIO_DISPLAY_WIDGET_DEFINE(knob, DASHIO_CONTROL_KNOB, knob_create, knob_update);

/* Slider: "\t<id>\tSLDR\t<control>\t<value>\n" for the knob, BAR for its bar (not shown yet) */

static void slider_released(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_slider *p = &ctx->control->params.slider;

	(void)dashio_display_send_float(
		"SLDR", ctx->control,
		value_of(lv_slider_get_value(lv_event_get_target_obj(e)), p->min, p->max));
}

static void slider_create(const struct dashio_display_widget_ctx *ctx)
{
	const struct dashio_display_slider *p = &ctx->control->params.slider;
	int32_t w = ctx->width;
	int32_t h = ctx->height;
	lv_obj_t *slider = lv_slider_create(ctx->area);
	lv_color_t bar = dashio_display_color(p->bar_color, lv_palette_main(LV_PALETTE_BLUE));

	if (h > w) {
		lv_obj_set_size(slider, MAX(w / 4, 6), h - 16);
	} else {
		lv_obj_set_size(slider, w - 16, MAX(h / 4, 6));
	}
	lv_obj_center(slider);
	lv_slider_set_range(slider, 0, ARC_STEPS);
	lv_obj_set_style_bg_color(slider, ctx->color, LV_PART_MAIN);
	lv_obj_set_style_bg_opa(slider, ARC_DIM_OPA, LV_PART_MAIN);
	lv_obj_set_style_bg_color(slider, bar, LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(
		slider, dashio_display_color(p->knob_color, lv_palette_main(LV_PALETTE_RED)),
		LV_PART_KNOB);
	lv_obj_add_event_cb(slider, slider_released, LV_EVENT_RELEASED, (void *)ctx);
}

static void slider_update(const struct dashio_display_widget_ctx *ctx,
			  const struct dashio_display_msg *msg)
{
	const struct dashio_display_slider *p = &ctx->control->params.slider;
	lv_obj_t *slider = lv_obj_get_child(ctx->area, 0);
	float value;

	if (msg->type != DASHIO_CONTROL_SLIDER || msg->num_fields < 2 ||
	    !dashio_display_parse_float(msg->fields[1], &value) || held(slider)) {
		return;
	}
	lv_slider_set_value(slider, steps(value, p->min, p->max), LV_ANIM_OFF);
}

DASHIO_DISPLAY_WIDGET_DEFINE(slider, DASHIO_CONTROL_SLIDER, slider_create, slider_update);

/* A button filling the area, with a centred label: Buttons, Menus and ButtonGroups */
static lv_obj_t *area_button(const struct dashio_display_widget_ctx *ctx, const char *text,
			     lv_event_cb_t clicked)
{
	lv_obj_t *button = lv_button_create(ctx->area);
	int32_t pad = 3;

	lv_obj_set_size(button, ctx->width - 2 * pad, ctx->height - 2 * pad);
	lv_obj_center(button);
	lv_obj_set_style_shadow_width(button, 0, 0);
	lv_obj_add_event_cb(button, clicked, LV_EVENT_CLICKED, (void *)ctx);

	lv_obj_t *label = lv_label_create(button);

	lv_label_set_text(label, text);
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
	lv_obj_set_style_text_font(label, ctx->font, 0);
	lv_obj_set_style_text_color(label, ctx->color, 0);
	lv_obj_center(label);
	return button;
}

/* Button: "\t<id>\tBTTN\t<control>\t<ON|OFF|FLASH>[\t<icon>[\t<text>]]\n" */

static void button_clicked(lv_event_t *e)
{
	(void)dashio_display_send_control("BTTN", dashio_display_event_ctx(e)->control, NULL);
}

static void button_create(const struct dashio_display_widget_ctx *ctx)
{
	const struct dashio_display_button *p = &ctx->control->params.button;
	lv_obj_t *button = area_button(ctx, p->text, button_clicked);

	lv_obj_set_style_bg_color(
		button, dashio_display_color(p->off_color, lv_palette_main(LV_PALETTE_GREY)), 0);
}

static void button_update(const struct dashio_display_widget_ctx *ctx,
			  const struct dashio_display_msg *msg)
{
	const struct dashio_display_button *p = &ctx->control->params.button;
	lv_obj_t *button = lv_obj_get_child(ctx->area, 0);

	if (msg->num_fields < 2) {
		return;
	}
	bool on = strcmp(msg->fields[1], "OFF") != 0; // ON, or FLASH: shown as on for now
	lv_color_t color =
		on ? dashio_display_color(p->on_color, lv_palette_main(LV_PALETTE_GREEN))
		   : dashio_display_color(p->off_color, lv_palette_main(LV_PALETTE_GREY));

	lv_obj_set_style_bg_color(button, color, 0);
	if (msg->num_fields >= 4) {
		lv_label_set_text(lv_obj_get_child(button, 0), msg->fields[3]);
	}
}

DASHIO_DISPLAY_WIDGET_DEFINE(button, DASHIO_CONTROL_BUTTON, button_create, button_update);

/* Menu and ButtonGroup: a button that opens its controls */

static void container_clicked(lv_event_t *e)
{
	dashio_display_open(dashio_display_event_ctx(e)->control);
}

static void container_create(const struct dashio_display_widget_ctx *ctx)
{
	const struct dashio_display_container *p = &ctx->control->params.container;

	area_button(ctx, (p->text[0] != '\0') ? p->text : LV_SYMBOL_LIST, container_clicked);
}

static void container_update(const struct dashio_display_widget_ctx *ctx,
			     const struct dashio_display_msg *msg)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(msg);
}

DASHIO_DISPLAY_WIDGET_DEFINE(menu, DASHIO_CONTROL_MENU, container_create, container_update);
DASHIO_DISPLAY_WIDGET_DEFINE(button_group, DASHIO_CONTROL_BUTTON_GROUP, container_create,
			     container_update);

/* A label filling the area, one line, the font fitted to the area's height */
static lv_obj_t *area_label(const struct dashio_display_widget_ctx *ctx, lv_text_align_t align)
{
	lv_obj_t *label = lv_label_create(ctx->area);

	lv_obj_set_width(label, ctx->width - 6);
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
	lv_label_set_text(label, "");
	lv_obj_set_style_text_font(label, dashio_display_font(ctx->height - 2), 0);
	lv_obj_set_style_text_color(label, ctx->color, 0);
	lv_obj_set_style_text_align(label, align, 0);
	lv_obj_center(label);
	return label;
}

/* TextBox: "\t<id>\tTEXT\t<control>\t<text>\t<colour>\n"; its caption, TXTC, isn't shown yet */

static void text_create(const struct dashio_display_widget_ctx *ctx)
{
	static const lv_text_align_t aligns[] = {
		[DASHIO_DISPLAY_ALIGN_LEFT] = LV_TEXT_ALIGN_LEFT,
		[DASHIO_DISPLAY_ALIGN_CENTER] = LV_TEXT_ALIGN_CENTER,
		[DASHIO_DISPLAY_ALIGN_RIGHT] = LV_TEXT_ALIGN_RIGHT,
	};
	const struct dashio_display_text *p = &ctx->control->params.text;
	lv_obj_t *label = area_label(ctx, aligns[MIN(p->align, ARRAY_SIZE(aligns) - 1)]);

	lv_label_set_text(label, p->text);
}

static void text_update(const struct dashio_display_widget_ctx *ctx,
			const struct dashio_display_msg *msg)
{
	const struct dashio_display_text *p = &ctx->control->params.text;
	lv_obj_t *label = lv_obj_get_child(ctx->area, 0);

	if (msg->type != DASHIO_CONTROL_TEXT || msg->num_fields < 2) {
		return;
	}
	if (p->units[0] != '\0') {
		lv_label_set_text_fmt(label, "%s %s", msg->fields[1], p->units);
	} else {
		lv_label_set_text(label, msg->fields[1]);
	}
	lv_obj_set_style_text_color(
		label,
		dashio_display_msg_color((msg->num_fields >= 3) ? msg->fields[2] : NULL,
					 ctx->color),
		0);
}

DASHIO_DISPLAY_WIDGET_DEFINE(text, DASHIO_CONTROL_TEXT, text_create, text_update);

/* Selector: "\t<id>\tSLCTR\t<control>\t<index>[\t<item>...]\n", the items replacing the layout's */

/*
 * The selector's index and number of items, as the device last sent them, are kept in its label's
 * user data. A tap asks for the next item, as picking it in the app's list would.
 */
#define SELECTOR_STATE(index, count) ((void *)(uintptr_t)(((count) << 16) | (index)))
#define SELECTOR_INDEX(state)        ((uint16_t)(uintptr_t)(state))
#define SELECTOR_COUNT(state)        ((uint16_t)((uintptr_t)(state) >> 16))

static void selector_clicked(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	void *state = lv_obj_get_user_data(lv_obj_get_child(ctx->area, 0));
	char next[8];

	if (SELECTOR_COUNT(state) == 0) {
		return;
	}
	snprintf(next, sizeof(next), "%u", (SELECTOR_INDEX(state) + 1) % SELECTOR_COUNT(state));
	(void)dashio_display_send_control("SLCTR", ctx->control, next);
}

static void selector_create(const struct dashio_display_widget_ctx *ctx)
{
	area_label(ctx, LV_TEXT_ALIGN_CENTER);
	lv_obj_add_event_cb(ctx->area, selector_clicked, LV_EVENT_CLICKED, (void *)ctx);
}

static void selector_update(const struct dashio_display_widget_ctx *ctx,
			    const struct dashio_display_msg *msg)
{
	const struct dashio_display_selector *p = &ctx->control->params.selector;
	lv_obj_t *label = lv_obj_get_child(ctx->area, 0);
	char *end;
	unsigned long index;

	if (msg->num_fields < 2) {
		return;
	}
	index = strtoul(msg->fields[1], &end, 10);
	if (*end != '\0') {
		return;
	}
	const char *item = NULL;
	size_t count = (msg->num_fields > 2) ? msg->num_fields - 2 : p->num_items;

	if (msg->num_fields > 2) {
		item = (index < count) ? msg->fields[2 + index] : NULL;
	} else if (index < count) {
		item = p->items[index];
	}
	lv_obj_set_user_data(label, SELECTOR_STATE(MIN(index, UINT16_MAX), MIN(count, UINT16_MAX)));
	lv_label_set_text_fmt(label, "%s " LV_SYMBOL_DOWN, (item != NULL) ? item : NO_VALUE_TEXT);
}

DASHIO_DISPLAY_WIDGET_DEFINE(selector, DASHIO_CONTROL_SELECTOR, selector_create, selector_update);
