/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Menu and ButtonGroup: tapped, open their controls; a highlight outlined in the control colour */

#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_shared.h"

static void container_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_container *p = &ctx->control->params.container;
	struct tappable t = {
		.icon = dashio_display_icon_find(p->icon),
		.text = p->text,
		/* Its icon and text in the tap colour; a highlight outlined in the control colour
		 */
		.color = p->highlight ? ctx->color : ctx->tap,
		.opa = LV_OPA_COVER,
		.ink = ctx->tap,
		.highlight = p->highlight,
		.outline = true,
	};
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);
	dashio_display_tappable_draw(lv_event_get_layer(e), ctx, &a, &t);
}

static void container_clicked(lv_event_t *e)
{
	dashio_display_open(dashio_display_event_ctx(e)->control);
}

static void container_create(const struct dashio_display_widget_ctx *ctx)
{
	dashio_display_tappable_create(ctx, container_draw, container_clicked);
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
