/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The display gallery on the device's screen: config_1.c64's controls, showing the values
 * gallery.py gives them (src/values.inc), to compare with the Dash app's screenshots of the same.
 */

#include <stdio.h>
#include <time.h>

#include <zephyr/sys/clock.h>

#include <dashio.h>
#include <dashio_display_conn.h>
#include <dashio_internals.h>

/* The time the gallery's clock starts at, so the Time Graphs' points are the same each run */
#define GALLERY_NOW 1797336000 // 2026-12-15T12:00:00Z

#define POINTS_EACH 8 // A Time Graph line's points in each message

/*
 * A Time Graph line's points, as the device would send them from its store: values[i] (a number,
 * "B" for a break, "T" or "F") at step seconds apart, the last now. dashio_send_time_graph_*()
 * stamp each point with the time it's sent, which a gallery can't wait for.
 */
static void time_graph(const char *control_id, const char *line_id, const char *name,
		       const char *type, dashio_color_t color, char axis, int step,
		       const char *const *values, int count)
{
	for (int first = 0; first < count; first += POINTS_EACH) {
		char msg[512];
		int len = snprintf(msg, sizeof(msg), "\t%s\tTGRPH\t%s\tBRDCST\t%s\t%s\t%s\t%s\t%s",
				   dashio_device.device_id, control_id, line_id, name, type,
				   dashio_color_to_str(color), (axis == 'R') ? "right" : "left");

		for (int i = first; i < count && i < first + POINTS_EACH; i++) {
			time_t t = GALLERY_NOW - (time_t)(count - 1 - i) * step;
			struct tm utc;

			gmtime_r(&t, &utc);
			len += snprintf(&msg[len], sizeof(msg) - len,
					"\t%04d-%02d-%02dT%02d:%02d:%02dZ,%s", utc.tm_year + 1900,
					utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min,
					utc.tm_sec, values[i]);
		}
		len += snprintf(&msg[len], sizeof(msg) - len, "\n");
		dashio_send_message(msg, len, dashio_display_conn());
	}
}

/* An Event Log's event, minutes_ago before now, as the device would send it from its store */
static void event_log(const char *control_id, int minutes_ago, dashio_color_t color,
		      const char *const *lines, int count)
{
	time_t t = GALLERY_NOW - (time_t)minutes_ago * 60;
	struct tm utc;
	char msg[512];
	int len;

	gmtime_r(&t, &utc);
	len = snprintf(msg, sizeof(msg), "\t%s\tLOG\t%s\t%04d-%02d-%02dT%02d:%02d:%02dZ\t%s",
		       dashio_device.device_id, control_id, utc.tm_year + 1900, utc.tm_mon + 1,
		       utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec,
		       dashio_color_to_str(color));
	for (int i = 0; i < count; i++) {
		len += snprintf(&msg[len], sizeof(msg) - len, "\t%s", lines[i]);
	}
	len += snprintf(&msg[len], sizeof(msg) - len, "\n");
	dashio_send_message(msg, len, dashio_display_conn());
}

/* A Table's row: its values, label and units, or with count 0 none */
static void table_row(const char *control_id, int row, const char *const *fields, int count)
{
	char msg[256];
	int len = snprintf(msg, sizeof(msg), "\t%s\tTBL\t%s\t%d", dashio_device.device_id,
			   control_id, row);

	for (int i = 0; i < count; i++) {
		len += snprintf(&msg[len], sizeof(msg) - len, "\t%s", fields[i]);
	}
	len += snprintf(&msg[len], sizeof(msg) - len, "\n");
	dashio_send_message(msg, len, dashio_display_conn());
}

int main(void)
{
	struct timespec now = {.tv_sec = GALLERY_NOW};

	sys_clock_settime(SYS_CLOCK_REALTIME, &now);
	if (!dashio_init("DisplayGallery", "Display gallery")) {
		return 0;
	}
#include "values.inc"
	return 0;
}
