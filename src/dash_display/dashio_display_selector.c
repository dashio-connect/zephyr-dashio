/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Selector: "\t<id>\tSLCTR\t<control>\t<index>[\t<item>...]\n", the items replacing the layout's.
 * Drawn as the app's SelectorControl: the chosen item centred, in the tap colour, its font as
 * high as the text may be (at most the view's largest) or smaller to fit. A tap opens the list in
 * a pop-up; the item picked shows greyed out until the device replies.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_shared.h"

/* The chosen item, from the kept message, else the layout's items */
static void selector_item(const struct dashio_display_control *c, char *buf, size_t size)
{
	const struct dashio_display_selector *p = &c->params.selector;
	char index_text[12];
	const char *items = kept_field(dashio_display_kept(c, 0), index_text, sizeof(index_text));
	char *end;
	unsigned long index = strtoul(index_text, &end, 10);

	buf[0] = '\0';
	if (index_text[0] == '\0' || *end != '\0') {
		return;
	}
	if (items != NULL) {
		for (unsigned long i = 0; i < index && items != NULL; i++) {
			items = strchr(items, '\t');
			items = (items != NULL) ? items + 1 : NULL;
		}
		if (items != NULL) {
			snprintf(buf, size, "%.*s", (int)strcspn(items, "\t"), items);
		}
	} else if (index < p->num_items) {
		snprintf(buf, size, "%s", p->items[index]);
	}
}

static void selector_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	char item[DASHIO_DISPLAY_STATE_SIZE];
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);
	selector_item(ctx->control, item, sizeof(item));

	float size = MIN(text_height(ctx), max_font(ctx));

	dashio_draw_text(layer, &a, item,
			 dashio_display_fit_font(item, size, (int32_t)text_width(ctx)),
			 ctx->state->na ? dashio_display_contrast(ctx->fill) : ctx->tap,
			 ctx->state->na ? GREY_OPA : LV_OPA_COVER, LV_TEXT_ALIGN_CENTER);
}

static void selector_clicked(lv_event_t *e)
{
	dashio_display_choose(dashio_display_event_ctx(e)->control);
}

static void selector_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_add_event_cb(ctx->area, selector_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	lv_obj_add_event_cb(ctx->area, selector_clicked, LV_EVENT_CLICKED, (void *)ctx);
	dashio_lv_set_clickable(ctx->area, true);
	join_group(ctx->area);
	dashio_display_focus_style(ctx->area);
}

static void selector_update(const struct dashio_display_widget_ctx *ctx,
			    const struct dashio_display_msg *msg)
{
	ARG_UNUSED(msg);
	ctx->state->na = false;
	lv_obj_invalidate(ctx->area); // Drawn from the kept message
}

DASHIO_DISPLAY_WIDGET_DEFINE(selector, DASHIO_CONTROL_SELECTOR, selector_create, selector_update);
