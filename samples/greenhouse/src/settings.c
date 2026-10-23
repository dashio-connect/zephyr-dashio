/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The greenhouse's settings, kept in flash with Zephyr's settings subsystem under "greenhouse/"
 * so they survive a restart. The library loads every setting in dashio_init(), and a factory
 * reset erases them. Also the lights times as the Dash app's Date/Time text boxes send them.
 */

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/settings/settings.h>
#include "greenhouse.h"

struct greenhouse_settings settings = {
	.mode = MODE_AUTO,
	.target = 20.0f,
	.max_humidity = 85.0f,
	.lights_on = 6 * 60,
	.lights_off = 20 * 60,
	.utc_offset = 0,
};

static int settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	const char *next;
	struct greenhouse_settings loaded;
	ssize_t rc;

	if (!settings_name_steq(name, "settings", &next) || next != NULL) {
		return -ENOENT;
	}
	if (len != sizeof(loaded)) {
		return -EINVAL; /* Saved by a build with other settings: keep the defaults */
	}
	rc = read_cb(cb_arg, &loaded, sizeof(loaded));
	if (rc < 0) {
		return rc;
	}
	settings = loaded;
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(greenhouse, "greenhouse", NULL, settings_set, NULL, NULL);

int settings_save_greenhouse(void)
{
	return settings_save_one("greenhouse/settings", &settings, sizeof(settings));
}

/* Reads exactly count digits */
static bool read_digits(const char **text, int count, int *value)
{
	*value = 0;
	for (int i = 0; i < count; i++) {
		if (!isdigit((unsigned char)(*text)[i])) {
			return false;
		}
		*value = *value * 10 + (*text)[i] - '0';
	}
	*text += count;
	return true;
}

/*
 * A time from a Date/Time text box: "16:30:00+1300", as the Dash app sends it, or with a date
 * ("2026-10-23T16:30:00+13:00"), "Z" for UTC, or without seconds or an offset. The time is
 * local to the offset; without one, utc_offset is left as it was.
 */
int time_parse(const char *text, int16_t *minutes, int16_t *utc_offset)
{
	const char *date_end = strchr(text, 'T');
	int hours, mins, secs, offset_hours, offset_mins;

	if (date_end != NULL) {
		text = date_end + 1;
	}
	if (!read_digits(&text, 2, &hours) || *text++ != ':' || !read_digits(&text, 2, &mins) ||
	    hours > 23 || mins > 59) {
		return -EINVAL;
	}
	if (*text == ':' && (text++, !read_digits(&text, 2, &secs))) {
		return -EINVAL;
	}
	while (*text == '.' || isdigit((unsigned char)*text)) {
		text++; /* Fractions of a second */
	}

	if (*text == 'Z') {
		*utc_offset = 0;
		text++;
	} else if (*text == '+' || *text == '-') {
		int sign = (*text++ == '-') ? -1 : 1;

		if (!read_digits(&text, 2, &offset_hours)) {
			return -EINVAL;
		}
		if (*text == ':') {
			text++;
		}
		if (!read_digits(&text, 2, &offset_mins) || offset_hours > 14 || offset_mins > 59) {
			return -EINVAL;
		}
		*utc_offset = sign * (offset_hours * 60 + offset_mins);
	}
	if (*text != '\0') {
		return -EINVAL;
	}
	*minutes = hours * 60 + mins;
	return 0;
}

/* As a Date/Time text box takes it, e.g. "16:30:00+1300" */
void time_format(char *buf, size_t size, int16_t minutes, int16_t utc_offset)
{
	int offset = abs(utc_offset);

	snprintf(buf, size, "%02d:%02d:00%c%02d%02d", minutes / 60, minutes % 60,
		 utc_offset < 0 ? '-' : '+', offset / 60, offset % 60);
}
