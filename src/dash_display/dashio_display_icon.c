/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* The Dash app's icons, as the build made them (scripts/dashio_display_gen.py) */

#include <ctype.h>
#include <math.h>
#include <stdlib.h>

#include <zephyr/logging/log.h>

#include "dashio_display_draw.h"
#include "dashio_display_widget.h"

LOG_MODULE_DECLARE(dashio_display, CONFIG_DASHIO_DISPLAY_LOG_LEVEL);

/* The app's names match without spaces or case */
static bool name_is(const char *a, const char *b)
{
	while (*a != '\0' || *b != '\0') {
		if (*a == ' ') {
			a++;
		} else if (*b == ' ') {
			b++;
		} else if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
			return false;
		} else {
			a++;
			b++;
		}
	}
	return true;
}

int dashio_display_icon_find(const char *name)
{
	char *end;
	unsigned long index;

	if (name == NULL || name[0] == '\0' || name_is(name, "None")) {
		return DASHIO_DISPLAY_NO_ICON;
	}
	for (int i = 0; i < dashio_display_num_icon_names; i++) {
		if (name_is(name, dashio_display_icon_names[i])) {
			return i;
		}
	}
	index = strtoul(name, &end, 10);
	if (isdigit((unsigned char)name[0]) && *end == '\0' &&
	    index < dashio_display_num_icon_names) {
		return (int)index;
	}
	return DASHIO_DISPLAY_UNKNOWN_ICON;
}

/* The image to draw at size: that size, else the smallest larger, else the largest */
static const struct dashio_display_icon *nearest(int icon, int32_t size)
{
	const struct dashio_display_icon *best = NULL;

	for (uint16_t i = 0; i < dashio_display_num_icons; i++) {
		const struct dashio_display_icon *ic = &dashio_display_icons[i];

		if (ic->name != icon) {
			continue;
		}
		if (ic->size >= size) {
			return ic; // Smallest first
		}
		best = ic;
	}
	return best;
}

bool dashio_display_icon_draw_turned(lv_layer_t *layer, int icon, int32_t cx, int32_t cy,
				     int32_t size, float degrees, lv_color_t color, lv_opa_t opa)
{
	const struct dashio_display_icon *ic = (icon >= 0) ? nearest(icon, size) : NULL;

	if (ic == NULL || size <= 0) {
		return false;
	}

	/* In a round control on a screen whose pixels aren't square: its place mapped */
	float mx = (float)cx;
	float my = (float)cy;

	dashio_draw_map(&mx, &my);
	cx = (int32_t)lroundf(mx);
	cy = (int32_t)lroundf(my);

	lv_image_dsc_t image = {
		.header =
			{
				.magic = LV_IMAGE_HEADER_MAGIC,
				.cf = LV_COLOR_FORMAT_A8,
				.w = ic->size,
				.h = ic->size,
				.stride = ic->size,
			},
		.data_size = (uint32_t)ic->size * ic->size,
		.data = ic->alpha,
	};
	lv_draw_image_dsc_t dsc;
	lv_area_t at = {.x1 = cx - ic->size / 2, .y1 = cy - ic->size / 2};

	at.x2 = at.x1 + ic->size - 1;
	at.y2 = at.y1 + ic->size - 1;
	lv_draw_image_dsc_init(&dsc);
	dsc.src = &image;
	dsc.recolor = color; // An A8 image is drawn in its recolour
	dsc.opa = opa;
	dsc.pivot.x = ic->size / 2;
	dsc.pivot.y = ic->size / 2;
	if (ic->size != size) {
		/* Expected only for an icon the device names, or the screen's size unknown */
		LOG_DBG("%s at %d pixels: scaled from %u", dashio_display_icon_names[icon], size,
			ic->size);
		dsc.scale_x = dsc.scale_y = (int32_t)(size * LV_SCALE_NONE / ic->size);
		dsc.antialias = 1;
	}
	if (degrees != 0.0f) {
		dsc.rotation = (int32_t)(degrees * 10.0f);
		dsc.antialias = 1;
	}
	lv_draw_image(layer, &dsc, &at);
	return true;
}

bool dashio_display_icon_draw(lv_layer_t *layer, int icon, int32_t cx, int32_t cy, int32_t size,
			      lv_color_t color, lv_opa_t opa)
{
	return dashio_display_icon_draw_turned(layer, icon, cx, cy, size, 0.0f, color, opa);
}
