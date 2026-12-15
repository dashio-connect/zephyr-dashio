/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Label: no messages. Drawn as the app's LabelControl. Basic and Border: its title as its text,
 * bold, in its colour, as high as the text may be (not limited by the view's largest font) or
 * smaller to fit, centred 3 points up and left as the app's drawing centre is. Group and Fill:
 * only the frame (dashio_display_view.c draws a label's border and title in its colour).
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_shared.h"

#define LABEL_SHIFT 3.0f // Points: CommonControl's GetDrawingCenter, half the control space

static void label_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_control *c = ctx->control;
	lv_layer_t *layer = lv_event_get_layer(e);
	int32_t shift = dashio_display_px(ctx, LABEL_SHIFT);
	lv_area_t a;

	if (c->params.label.style != DASHIO_DISPLAY_LABEL_BASIC &&
	    c->params.label.style != DASHIO_DISPLAY_LABEL_BORDER) {
		return;
	}
	lv_obj_get_coords(ctx->area, &a);
	lv_area_move(&a, -shift, -shift);

	float size = text_height(ctx);
	const lv_font_t *font = dashio_display_fit_font(c->title, size, (int32_t)text_width(ctx));
	lv_color_t color = dashio_display_color(c->params.label.color, lv_color_white());
	/* Bold: the font has no bold, so drawn again a little to the right */
	int32_t bold = MAX(lv_font_get_line_height(font) / 28, 1);

	for (int32_t x = 0; x <= bold; x++) {
		lv_area_t at = a;

		lv_area_move(&at, x - bold / 2, 0);
		dashio_draw_text(layer, &at, c->title, font, color, LV_OPA_COVER,
				 LV_TEXT_ALIGN_CENTER);
	}
}

static void label_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_add_event_cb(ctx->area, label_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
}

static void label_update(const struct dashio_display_widget_ctx *ctx,
			 const struct dashio_display_msg *msg)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(msg);
}

DASHIO_DISPLAY_WIDGET_DEFINE(label, DASHIO_CONTROL_LABEL, label_create, label_update);
