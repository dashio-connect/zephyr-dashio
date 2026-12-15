/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Button: "\t<id>\tBTTN\t<control>\t<ON|OFF|NA>[\t<icon>[\t<text>]]\n", the icon and text
 * replacing the layout's. Drawn as the app draws it (dashio_display_tap.c); tapped, it sends BTTN.
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_shared.h"

#define BUTTON_ON  BIT(0) // In has: ON, else OFF or NA
#define BUTTON_OFF BIT(1)

/* The icon and text the device last sent instead of the layout's, kept in hidden labels */
#define BUTTON_ICON 0
#define BUTTON_TEXT 1

static const char *button_override(const struct dashio_display_widget_ctx *ctx, uint32_t which)
{
	lv_obj_t *label = lv_obj_get_child(ctx->area, (int32_t)which);

	return (label != NULL && lv_obj_get_user_data(label) != NULL) ? lv_label_get_text(label)
								      : NULL;
}

static void button_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_button *p = &ctx->control->params.button;
	const struct dashio_display_widget_state *st = ctx->state;
	const char *icon_name = button_override(ctx, BUTTON_ICON);
	int icon = (icon_name != NULL) ? dashio_display_icon_find(icon_name)
				       : DASHIO_DISPLAY_UNKNOWN_ICON;
	const char *text = button_override(ctx, BUTTON_TEXT);
	bool on = (st->has & BUTTON_ON) != 0;
	bool off = (st->has & BUTTON_OFF) != 0;
	lv_color_t on_color = dashio_display_color(p->on_color, lv_palette_main(LV_PALETTE_GREEN));
	lv_color_t off_color = dashio_display_color(p->off_color, lv_palette_main(LV_PALETTE_GREY));
	struct tappable t = {
		/* An icon the app doesn't know: the button's own, as the app shows */
		.icon = (icon != DASHIO_DISPLAY_UNKNOWN_ICON) ? icon
							      : dashio_display_icon_find(p->icon),
		.text = (text != NULL) ? text : p->text,
		.color = on ? on_color : (off ? off_color : dashio_display_contrast(ctx->fill)),
		.opa = (on || off) ? LV_OPA_COVER : GREY_OPA,
		.ink = ctx->tap, // A highlight's icon and text
		.highlight = p->highlight,
		.on_color = on_color,
		.off_color = off_color,
		.on = on,
	};
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);
	dashio_display_tappable_draw(lv_event_get_layer(e), ctx, &a, &t);
}

static void button_clicked(lv_event_t *e)
{
	(void)dashio_display_send_control("BTTN", dashio_display_event_ctx(e)->control, NULL);
}

static void button_create(const struct dashio_display_widget_ctx *ctx)
{
	for (int i = 0; i < 2; i++) {
		lv_obj_t *label = lv_label_create(ctx->area);

		dashio_lv_set_hidden(label, true);
	}
	dashio_display_tappable_create(ctx, button_draw, button_clicked);
}

static void button_set_override(const struct dashio_display_widget_ctx *ctx, uint32_t which,
				const struct dashio_display_msg *msg, size_t field)
{
	lv_obj_t *label = lv_obj_get_child(ctx->area, (int32_t)which);
	bool given = msg->num_fields > field;

	lv_obj_set_user_data(label, given ? (void *)label : NULL); // Set: the device's
	lv_label_set_text(label, given ? msg->fields[field] : "");
}

/*
 * ON or OFF in the button's colour for it; anything else (NA, or FLASH, which is to be
 * deprecated) as the app shows NA, greyed. An icon and text after the state replace the
 * layout's until a message without them.
 */
static void button_update(const struct dashio_display_widget_ctx *ctx,
			  const struct dashio_display_msg *msg)
{
	if (msg->num_fields < 2) {
		return;
	}
	ctx->state->has = (strcmp(msg->fields[1], "ON") == 0)    ? BUTTON_ON
			  : (strcmp(msg->fields[1], "OFF") == 0) ? BUTTON_OFF
								 : 0;
	button_set_override(ctx, BUTTON_ICON, msg, 2);
	button_set_override(ctx, BUTTON_TEXT, msg, 3);
	lv_obj_invalidate(ctx->area);
}

DASHIO_DISPLAY_WIDGET_DEFINE(button, DASHIO_CONTROL_BUTTON, button_create, button_update);
