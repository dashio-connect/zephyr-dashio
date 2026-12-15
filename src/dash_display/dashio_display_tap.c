/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Button, Menu and ButtonGroup: drawn as the app draws them, with its proportions. Basic: the
 * icon and text in the button's colour. Highlight: a rounded shape behind them, filled with the
 * button's colour and the icon and text in the control colour; a Menu or ButtonGroup's, and a
 * switch's, outlined. Under twice as wide as high: the icon above the text; else the icon left
 * of it. With no icon ("None"), the text fills the area.
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_shared.h"

#define TAP_TEXT_SCALE   0.8f // The text's height and width, of the frame's
#define TAP_HL_RATIO     0.8f // A highlight, of the area; its icon and switch, of theirs
#define TAP_HL_RATIO_W   0.9f // ...across a wide one
#define TAP_ICON_SPACE   0.8f // An icon, of the area's square
#define TAP_ICON_ALONE   0.9f // ...with no text
#define TAP_ICON_WIDE    0.8f // ...left of the text
#define TAP_SWITCH_SPACE 0.8f
#define TAP_SWITCH_W     51.0f // The app's switch, points
#define TAP_SWITCH_H     31.0f
#define TAP_SWITCH_SCALE 0.7f
#define TAP_SWITCH_MAX   2.0f
#define TAP_OUTLINE      2.0f // Points

static enum tap_icon tap_icon_kind(int icon)
{
	if (icon < 0) {
		return TAP_ICON_NONE;
	}
	if (strcmp(dashio_display_icon_names[icon], "Switch") == 0) {
		return TAP_ICON_SWITCH;
	}
	return (strcmp(dashio_display_icon_names[icon], "Dot") == 0) ? TAP_ICON_DOT
								     : TAP_ICON_SHOWN;
}

/*
 * The icon, size across, centred on (cx, cy). scripts/dashio_display_geom.py works the size out
 * as this does, to make the icon at it: keep them in step.
 */
static void tap_draw_icon(lv_layer_t *layer, int icon, float cx, float cy, float size,
			  lv_color_t color, lv_opa_t opa)
{
	(void)dashio_display_icon_draw(layer, icon, (int32_t)cx, (int32_t)cy,
				       (int32_t)(size + 0.5f), color, opa);
}

/* The app's switch, scaled to fit w by h, centred on (cx, cy) */
static void tap_draw_switch(lv_layer_t *layer, const struct tappable *t, float cx, float cy,
			    float w, float h, float ratio, float pt)
{
	float s = TAP_SWITCH_SCALE * pt * ratio *
		  MIN(w / (TAP_SWITCH_W * pt), h / (TAP_SWITCH_H * pt));

	s = MIN(s, TAP_SWITCH_MAX * pt);

	float sw = TAP_SWITCH_W * s / pt;
	float sh = TAP_SWITCH_H * s / pt;
	float knob_r = sh / 2 - 2 * s / pt;
	lv_area_t track = dashio_draw_area((int32_t)(cx - sw / 2), (int32_t)(cy - sh / 2),
					   (int32_t)sw, (int32_t)sh);

	dashio_draw_rect(layer, &track, LV_RADIUS_CIRCLE, 0, t->on ? t->on_color : t->color,
			 t->on ? LV_OPA_COVER : GREY_OPA);
	dashio_draw_dot(layer, (int32_t)(t->on ? cx + sw / 2 - sh / 2 : cx - sw / 2 + sh / 2),
			(int32_t)cy, knob_r, t->off_color, LV_OPA_COVER);
}

/* One line of text in area, at the font of size (pixels) or smaller to fit its width */
static void tap_draw_text(lv_layer_t *layer, const lv_area_t *area, const char *text, float size,
			  lv_color_t color, lv_opa_t opa)
{
	const lv_font_t *font;

	for (int32_t h = (int32_t)size;; h--) {
		font = dashio_display_font_size(h);
		if (dashio_draw_text_width(text, font) <= lv_area_get_width(area) || h <= 1) {
			break;
		}
	}
	dashio_draw_text(layer, area, text, font, color, opa, LV_TEXT_ALIGN_CENTER);
}

static bool blank(const char *text)
{
	for (; *text != '\0'; text++) {
		if (*text != ' ') {
			return false;
		}
	}
	return true;
}

void dashio_display_tappable_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
				  const lv_area_t *a, const struct tappable *t)
{
	const struct dashio_display_view *v = ctx->view;
	float pt = ctx->pt;
	float bw_pt = BORDER_PT * pt;
	float max_w = lv_area_get_width(a);
	float max_h = lv_area_get_height(a);
	float frame_w = max_w + 2 * bw_pt; // The app's border, which its text is sized by
	float frame_h = max_h + 2 * bw_pt + ctx->title_h;
	float cx = a->x1 + max_w / 2;
	float cy = a->y1 + max_h / 2;
	float text_w = frame_w * TAP_TEXT_SCALE;
	float text_h = frame_h * TAP_TEXT_SCALE - ctx->title_h;
	float max_font = v->ctrl_max_font_size * pt;
	bool narrow = frame_w < 2 * frame_h;
	bool has_text = t->text[0] != '\0';
	enum tap_icon kind = tap_icon_kind(t->icon);
	/* The text moved aside for the icon */
	bool offset = kind == TAP_ICON_SWITCH || kind == TAP_ICON_SHOWN;
	float ratio = 1.0f;
	float ratio_w = 1.0f;
	float hw = 0.0f; // The highlight's room for the text, 0 for none
	float hh = 0.0f;
	lv_color_t ink = t->color;
	lv_opa_t ink_opa = t->opa;

	if (t->highlight) {
		float w = max_w * (narrow ? TAP_HL_RATIO : TAP_HL_RATIO_W);
		float h = max_h * TAP_HL_RATIO;
		float radius;

		if (!has_text) {
			w = h = MIN(w, h);
		} else {
			h = MIN(h, w);
		}
		radius = h / 2;
		if (has_text) {
			if (narrow) {
				radius = w / 10;
			}
			hh = narrow ? h : h * TAP_HL_RATIO;
			hw = w - radius;
		}

		lv_area_t shape = dashio_draw_area((int32_t)(cx - w / 2), (int32_t)(cy - h / 2),
						   (int32_t)w, (int32_t)h);
		bool outline = t->outline || kind == TAP_ICON_SWITCH;

		dashio_draw_rect(layer, &shape, (int32_t)radius,
				 outline ? MAX((int32_t)(TAP_OUTLINE * pt), 1) : 0, t->color,
				 t->opa);
		ink = t->ink;
		ink_opa = LV_OPA_COVER;
		ratio = TAP_HL_RATIO;
		ratio_w = TAP_HL_RATIO_W;
	}

	float square = MIN(max_w, max_h) * TAP_ICON_SPACE;

	if (narrow) {
		float label_h = 0.0f;

		if (!blank(t->text)) {
			float h;
			float y;

			if (offset) {
				h = MAX(MIN(v->ctrl_title_font_size * pt, max_h / 5),
					TAP_MIN_FONT * pt);
				y = cy - 2 * bw_pt + ((hh > 0) ? hh / 2 - h * 3 / 4 : text_h / 2);
				label_h = h;
			} else {
				h = text_h;
				y = cy;
			}
			float w = (hw > 0) ? hw : text_w;
			lv_area_t box =
				dashio_draw_area((int32_t)(cx - w / 2), (int32_t)(y - h / 2),
						 (int32_t)w, (int32_t)h);

			tap_draw_text(layer, &box, t->text, MIN(h, max_font), ink, ink_opa);
		}
		if (kind == TAP_ICON_SWITCH) {
			tap_draw_switch(layer, t, cx, cy - label_h / 2, frame_w,
					(max_h - label_h) * TAP_SWITCH_SPACE, ratio, pt);
		} else if (kind != TAP_ICON_NONE) {
			float size = square * ratio;

			size = (label_h == 0) ? size * TAP_ICON_ALONE : size - label_h;
			if (size > 0) {
				tap_draw_icon(layer, t->icon, cx, cy - label_h / 2, size, ink,
					      ink_opa);
			}
		}
		return;
	}

	if (has_text) {
		float h = text_h;
		float w = text_w;
		float x = cx;

		if (offset) {
			w = ((hw > 0) ? hw : max_w) - ((hh > 0) ? hh : max_h);
			h = (hh > 0) ? hh : text_h;
			x += max_h / 2 * TAP_ICON_SPACE;
		}
		lv_area_t box = dashio_draw_area((int32_t)(x - w / 2), (int32_t)(cy - h / 2),
						 (int32_t)w, (int32_t)h);

		tap_draw_text(layer, &box, t->text, MIN(text_h, max_font), ink, ink_opa);
	}

	/* The icon or switch left of the text, or centred with none */
	float ix = has_text ? a->x1 - bw_pt + max_h / 2 + max_w / 2 * (1 - ratio_w) : cx;

	if (kind == TAP_ICON_SWITCH) {
		tap_draw_switch(layer, t, ix, cy, has_text ? MIN(max_w, max_h) : frame_w,
				max_h * TAP_SWITCH_SPACE, ratio_w, pt);
	} else if (kind != TAP_ICON_NONE) {
		tap_draw_icon(layer, t->icon, ix, cy, square * ratio_w * TAP_ICON_WIDE, ink,
			      ink_opa);
	}
}

void dashio_display_tappable_create(const struct dashio_display_widget_ctx *ctx, lv_event_cb_t draw,
				    lv_event_cb_t clicked)
{
	lv_obj_add_event_cb(ctx->area, draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	lv_obj_add_event_cb(ctx->area, clicked, LV_EVENT_CLICKED, (void *)ctx);
	dashio_lv_set_clickable(ctx->area, true);
	join_group(ctx->area);
	dashio_display_focus_style(ctx->area);
}
