/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * TextBox: "\t<id>\tTEXT\t<control>\t<text>[\t<colour>]\n", and its caption,
 * "\t<id>\tTXTC\t<control>\t<caption>[\t<colour>]\n". Drawn as the app's TextBoxControl: the
 * text across the border's width, aligned as the layout says, its font 0.8 of its height (at most
 * the view's largest) or smaller to fit; a number's units after it, smaller and raised. A caption
 * takes the bottom third, at most half the largest font, unless it says the same as the text. A
 * Log shows its last lines, newest at the bottom. With a keyboard type, a tap opens its input,
 * the text in the tap colour; what was sent shows greyed out until the device replies.
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "dashio_display_draw.h"
#include "dashio_display_shared.h"
#include "dashio_display_text.h"

#define TEXT_LOG_INSET 8.0f // Points: the log in from the border's sides, and twice that upright

/* The caption says the same as the text, as a number or as text: not shown */
static bool caption_matches(const char *caption, const char *text)
{
	double a;
	double b;

	if (strcmp(caption, text) == 0) {
		return true;
	}
	return dashio_display_parse_double(caption, &a) && dashio_display_parse_double(text, &b) &&
	       a == b;
}

static void text_log_draw(lv_layer_t *layer, const struct dashio_display_widget_ctx *ctx,
			  const lv_area_t *a)
{
	const struct dashio_display_text *p = &ctx->control->params.text;
	float pt = ctx->pt;
	/* GetTitleFontSize(1): the title's size, at most a fifth of the height, at least 8 */
	float size = MAX(MIN((float)ctx->view->ctrl_title_font_size * pt,
			     (float)(ctx->height + ctx->title_h) / 5.0f),
			 TAP_MIN_FONT * pt);
	const lv_font_t *font = dashio_display_font_size((int32_t)size);
	int32_t line_h = lv_font_get_line_height(font);
	lv_area_t box = *a;
	const char *log = p->log;
	const char *end = log + strlen(log);

	lv_area_increase(&box, -dashio_display_px(ctx, TEXT_LOG_INSET / 2),
			 -dashio_display_px(ctx, TEXT_LOG_INSET));
	/* Newest last: from the bottom up, until the box is full */
	for (int32_t y = box.y2 + 1 - line_h; end > log && y + line_h > box.y1; y -= line_h) {
		const char *start = end - 1; // At the line's '\n'
		char text[DASHIO_DISPLAY_STATE_SIZE];

		while (start > log && start[-1] != '\n') {
			start--;
		}

		const char *tab = memchr(start, '\t', end - 1 - start);
		size_t n = (tab != NULL) ? (size_t)(tab - start) : (size_t)(end - 1 - start);
		lv_color_t color = ctx->color;
		lv_area_t at = {.x1 = box.x1, .x2 = box.x2, .y1 = y, .y2 = y + line_h - 1};

		if (tab != NULL && tab + 1 < end - 1) {
			char index[8];

			snprintf(index, sizeof(index), "%.*s", (int)(end - 2 - tab), tab + 1);
			color = dashio_display_msg_color(index, ctx->color);
		}
		snprintf(text, sizeof(text), "%.*s", (int)n, start);
		dashio_draw_text(layer, &at, text, font, color, LV_OPA_COVER, text_align(p->align));
		end = start;
	}
}

static void text_draw(lv_event_t *e)
{
	const struct dashio_display_widget_ctx *ctx = dashio_display_event_ctx(e);
	const struct dashio_display_text *p = &ctx->control->params.text;
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t a;

	lv_obj_get_coords(ctx->area, &a);
	if (p->format == DASHIO_DISPLAY_FORMAT_LOG && p->log != NULL) {
		text_log_draw(layer, ctx, &a);
		return;
	}

	char raw[DASHIO_DISPLAY_STATE_SIZE];
	char caption[DASHIO_DISPLAY_STATE_SIZE + 16];
	char text[DASHIO_DISPLAY_STATE_SIZE + 16];
	const char *color_field =
		kept_field(dashio_display_kept(ctx->control, 0), raw, sizeof(raw));
	const char *caption_color =
		kept_field(dashio_display_kept(ctx->control, 1), caption, sizeof(caption));
	bool input = p->keyboard != DASHIO_DISPLAY_KBD_NONE;
	lv_color_t color = dashio_display_msg_color(color_field, input ? ctx->tap : ctx->color);
	lv_opa_t opa = LV_OPA_COVER;
	bool units;
	float pt = ctx->pt;
	float bw = BORDER_PT * pt;
	float largest = max_font(ctx);

	if (ctx->state->na) {
		color = dashio_display_contrast(ctx->fill);
		opa = GREY_OPA;
	}
	if (caption[0] != '\0' && caption_matches(caption, raw)) {
		caption[0] = '\0';
	}
	if (caption[0] != '\0') {
		strncat(caption, p->units, sizeof(caption) - strlen(caption) - 1);
	}

	/* The caption: the bottom third, its text at most half the largest font */
	float cap_h = (caption[0] != '\0') ? (float)ctx->height / 3.0f : 0.0f;
	float cap_f = MIN(cap_h, largest / 2.0f);

	if (cap_h > 0.0f) {
		lv_area_t at = {.x1 = a.x1 + (int32_t)bw,
				.x2 = a.x2 - (int32_t)bw,
				.y1 = a.y1 + (int32_t)((float)ctx->height - cap_h)};

		at.y2 = at.y1 + (int32_t)cap_f - 1;
		dashio_draw_text(layer, &at, caption,
				 dashio_display_fit_font(caption, cap_f, lv_area_get_width(&at)),
				 dashio_display_msg_color(caption_color, ctx->color), LV_OPA_COVER,
				 LV_TEXT_ALIGN_CENTER);
	}

	/*
	 * The text: across the border, above any caption; kept clear of the border on the right,
	 * as the app's is
	 */
	lv_area_t at = {.x1 = a.x1 - (int32_t)bw,
			.x2 = a.x2 - (int32_t)bw,
			.y1 = a.y1,
			.y2 = a.y1 + (int32_t)((float)ctx->height - cap_h) - 1};
	float size = MIN((float)lv_area_get_height(&at) * TEXT_SCALE, largest);
	int32_t box = (int32_t)text_width(ctx);

	dashio_display_text_format(text, sizeof(text), raw, p, CONFIG_DASHIO_DISPLAY_UTC_OFFSET,
				   &units);

	const char *unit_text = units ? p->units : "";
	const lv_font_t *font = dashio_display_font_size((int32_t)size);
	const lv_font_t *unit_font = dashio_display_font_size((int32_t)(size * UNITS_SIZE));
	int32_t w = dashio_draw_text_width(text, font) +
		    (units ? dashio_draw_text_width(unit_text, unit_font) : 0);

	if (w > box && w > 0) {
		/* Scaled by the ratio, then smaller until it fits */
		for (float s = size * (float)box / (float)w; s > 1.0f; s -= 1.0f) {
			font = dashio_display_font_size((int32_t)s);
			unit_font = dashio_display_font_size((int32_t)(s * UNITS_SIZE));
			if (dashio_draw_text_width(text, font) +
				    (units ? dashio_draw_text_width(unit_text, unit_font) : 0) <=
			    box) {
				break;
			}
		}
	}
	dashio_draw_value(layer, &at, text, unit_text, font, unit_font, color, opa,
			  text_align(p->align));
}

static void text_clicked(lv_event_t *e)
{
	dashio_display_enter_text(dashio_display_event_ctx(e)->control);
}

static void text_create(const struct dashio_display_widget_ctx *ctx)
{
	lv_obj_add_event_cb(ctx->area, text_draw, LV_EVENT_DRAW_MAIN, (void *)ctx);
	if (ctx->control->params.text.keyboard != DASHIO_DISPLAY_KBD_NONE &&
	    ctx->control->params.text.format != DASHIO_DISPLAY_FORMAT_LOG) {
		lv_obj_add_event_cb(ctx->area, text_clicked, LV_EVENT_CLICKED, (void *)ctx);
		dashio_lv_set_clickable(ctx->area, true);
		join_group(ctx->area);
		dashio_display_focus_style(ctx->area);
	}
}

static void text_update(const struct dashio_display_widget_ctx *ctx,
			const struct dashio_display_msg *msg)
{
	if (msg->type == ctx->control->type) {
		ctx->state->na = false;
		if (ctx->control->params.text.caption_sent) {
			/* The caption showed what was sent: gone now the device has replied */
			char fields[DASHIO_DISPLAY_STATE_SIZE];

			snprintf(fields, sizeof(fields), "%s", ctx->control->id);
			dashio_display_keep(ctx->control, 1, fields);
		}
	} else if (ctx->control->params.text.caption_sent) {
		return; // Its caption shows what was sent, not the device's captions
	}
	lv_obj_invalidate(ctx->area); // Drawn from the kept messages
}

DASHIO_DISPLAY_WIDGET_DEFINE(text, DASHIO_CONTROL_TEXT, text_create, text_update);
