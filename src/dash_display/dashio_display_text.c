/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A TextBox's formats, as the Dash app shows them. No kernel or LVGL calls: built on the host too
 * (tests/display_host).
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dashio_display_number.h"
#include "dashio_display_text.h"

static const char *const months[] = {"January",   "February", "March",    "April",
				     "May",       "June",     "July",     "August",
				     "September", "October",  "November", "December"};

/* The app's number with precision off: Swift's description of a Double */
static void swift_double(char *buf, size_t size, double value)
{
	snprintf(buf, size, "%.15g", value);
	if (strpbrk(buf, ".eni") == NULL) {
		size_t n = strlen(buf);

		if (n + 2 < size) {
			strcpy(&buf[n], ".0");
		}
	}
}

/* text as a whole number (Swift's Int()): optional sign, digits, nothing else */
static bool whole(const char *text, long *value)
{
	char *end;
	const char *digits = (*text == '-' || *text == '+') ? text + 1 : text;

	if (!isdigit((unsigned char)*digits)) {
		return false;
	}
	*value = strtol(text, &end, 10);
	return *end == '\0';
}

static bool number(const char *text, double *value)
{
	char *end;

	while (*text == ' ') {
		text++;
	}
	if (*text == '\0') {
		return false;
	}
	*value = strtod(text, &end);
	while (*end == ' ') {
		end++;
	}
	return *end == '\0';
}

/* n digits at *s, moved past */
static bool digits(const char **s, int n, int *value)
{
	*value = 0;
	for (int i = 0; i < n; i++) {
		if (!isdigit((unsigned char)(*s)[i])) {
			return false;
		}
		*value = *value * 10 + ((*s)[i] - '0');
	}
	*s += n;
	return true;
}

struct when {
	int year, month, day, hour, minute, second;
	bool date, time, zone;
	int zone_min; // The time's zone, minutes ahead of UTC
};

/* "HH:MM[:SS[.fff]][Z|+HH|+HHMM|+HH:MM]" */
static bool parse_time(const char *s, struct when *w)
{
	if (!digits(&s, 2, &w->hour) || *s++ != ':' || !digits(&s, 2, &w->minute)) {
		return false;
	}
	w->second = 0;
	if (*s == ':') {
		s++;
		if (!digits(&s, 2, &w->second)) {
			return false;
		}
		if (*s == '.' || *s == ',') {
			for (s++; isdigit((unsigned char)*s); s++) {
			}
		}
	}
	w->time = true;
	if (*s == 'Z' || *s == 'z') {
		w->zone = true;
		w->zone_min = 0;
		s++;
	} else if (*s == '+' || *s == '-') {
		int sign = (*s++ == '-') ? -1 : 1;
		int hours;
		int minutes = 0;

		if (!digits(&s, 2, &hours)) {
			return false;
		}
		if (*s == ':') {
			s++;
		}
		if (isdigit((unsigned char)*s) && !digits(&s, 2, &minutes)) {
			return false;
		}
		w->zone = true;
		w->zone_min = sign * (hours * 60 + minutes);
	}
	return *s == '\0' && w->hour < 24 && w->minute < 60 && w->second < 61;
}

/* ISO 8601, as the app's StringToDate takes it: a date and time, a date, or a time */
static bool parse_when(const char *s, struct when *w)
{
	*w = (struct when){0};
	if (isdigit((unsigned char)s[0]) && strlen(s) >= 10 && s[4] == '-') {
		if (!digits(&s, 4, &w->year) || *s++ != '-' || !digits(&s, 2, &w->month) ||
		    *s++ != '-' || !digits(&s, 2, &w->day) || w->month < 1 || w->month > 12 ||
		    w->day < 1 || w->day > 31) {
			return false;
		}
		w->date = true;
		if (*s == '\0') {
			return true;
		}
		if (*s != 'T' && *s != 't' && *s != ' ') {
			return false;
		}
		s++;
	}
	return parse_time(s, w);
}

/* Days since 1970-01-01 of a civil date, and back (H. Hinnant's algorithms) */
static long days_from_civil(int y, int m, int d)
{
	y -= m <= 2;

	long era = (y >= 0 ? y : y - 399) / 400;
	long yoe = y - era * 400;
	long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;

	return era * 146097 + doe - 719468;
}

static void civil_from_days(long z, int *y, int *m, int *d)
{
	z += 719468;

	long era = (z >= 0 ? z : z - 146096) / 146097;
	long doe = z - era * 146097;
	long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	long mp = (5 * doy + 2) / 153;

	*d = (int)(doy - (153 * mp + 2) / 5 + 1);
	*m = (int)(mp < 10 ? mp + 3 : mp - 9);
	*y = (int)(yoe + era * 400 + (*m <= 2));
}

/* A time with a zone moved to the screen's */
static void to_screen_zone(struct when *w, int32_t offset_min)
{
	long days = w->date ? days_from_civil(w->year, w->month, w->day) : 0;
	long long secs = (long long)days * 86400 + w->hour * 3600 + w->minute * 60 + w->second +
			 (long long)(offset_min - w->zone_min) * 60;
	long long day = (secs >= 0) ? secs / 86400 : -((-secs + 86399) / 86400);
	long long in_day = secs - day * 86400;

	if (w->date) {
		civil_from_days((long)day, &w->year, &w->month, &w->day);
	}
	w->hour = (int)(in_day / 3600);
	w->minute = (int)(in_day / 60 % 60);
	w->second = (int)(in_day % 60);
}

/* "UTC", "UTC+13", "UTC-3:30" */
static void zone_name(char *buf, size_t size, int32_t offset_min)
{
	int32_t a = (offset_min < 0) ? -offset_min : offset_min;

	if (offset_min == 0) {
		snprintf(buf, size, "UTC");
	} else if (a % 60 == 0) {
		snprintf(buf, size, "UTC%c%d", (offset_min < 0) ? '-' : '+', (int)(a / 60));
	} else {
		snprintf(buf, size, "UTC%c%d:%02d", (offset_min < 0) ? '-' : '+', (int)(a / 60),
			 (int)(a % 60));
	}
}

/* AnyNiceDateOrTime: false if it isn't a date or time */
static bool nice_date(char *buf, size_t size, const char *raw, bool long_style, int32_t offset_min)
{
	struct when w;
	char zone[16] = "";
	char time[32] = "";

	if (!parse_when(raw, &w)) {
		return false;
	}
	if (w.zone) {
		to_screen_zone(&w, offset_min);
	}
	if (long_style) {
		zone_name(zone, sizeof(zone), offset_min);
	}
	if (w.time) {
		snprintf(time, sizeof(time), "%d:%02d:%02d %s%s%s", (w.hour + 11) % 12 + 1,
			 w.minute, w.second, (w.hour < 12) ? "AM" : "PM", long_style ? " " : "",
			 zone);
	}
	if (!w.date) {
		snprintf(buf, size, "%s", time);
	} else if (!w.time) {
		snprintf(buf, size, "%d %s %d", w.day, months[w.month - 1], w.year);
	} else if (long_style) {
		snprintf(buf, size, "%d %s %d at %s", w.day, months[w.month - 1], w.year, time);
	} else {
		snprintf(buf, size, "%d %.3s %d at %s", w.day, months[w.month - 1], w.year, time);
	}
	return true;
}

bool dashio_display_text_epoch(const char *iso, int64_t *secs)
{
	struct when w;

	if (!parse_when(iso, &w) || !w.date || !w.time) {
		return false;
	}
	*secs = (int64_t)days_from_civil(w.year, w.month, w.day) * 86400 + w.hour * 3600 +
		w.minute * 60 + w.second - (int64_t)w.zone_min * 60;
	return true;
}

void dashio_display_text_nice_time(char *buf, size_t size, int64_t secs, int32_t offset_min,
				   bool seconds)
{
	struct when w = {.date = true, .time = true, .zone = true};
	long days = (long)((secs >= 0) ? secs / 86400 : -((-secs + 86399) / 86400));
	long in_day = (long)(secs - (int64_t)days * 86400);

	civil_from_days(days, &w.year, &w.month, &w.day);
	w.hour = (int)(in_day / 3600);
	w.minute = (int)(in_day / 60 % 60);
	w.second = (int)(in_day % 60);
	to_screen_zone(&w, offset_min);
	if (seconds) {
		snprintf(buf, size, "%d %s %d at %d:%02d:%02d %s", w.day, months[w.month - 1],
			 w.year, (w.hour + 11) % 12 + 1, w.minute, w.second,
			 (w.hour < 12) ? "AM" : "PM");
	} else {
		snprintf(buf, size, "%d %s %d at %d:%02d %s", w.day, months[w.month - 1], w.year,
			 (w.hour + 11) % 12 + 1, w.minute, (w.hour < 12) ? "AM" : "PM");
	}
}

/* text with from replaced by to, everywhere, in place */
static void substitute(char *buf, size_t size, const char *from, const char *to)
{
	size_t from_n = strlen(from);
	size_t to_n = strlen(to);
	char *at = buf;

	if (from_n == 0) {
		return;
	}
	while ((at = strstr(at, from)) != NULL) {
		size_t rest = strlen(at + from_n);

		if ((size_t)(at - buf) + to_n + rest >= size) {
			return; // Doesn't fit: left as it is
		}
		memmove(at + to_n, at + from_n, rest + 1);
		memcpy(at, to, to_n);
		at += to_n;
	}
}

void dashio_display_text_format(char *buf, size_t size, const char *raw,
				const struct dashio_display_text *p, int32_t offset_min,
				bool *units)
{
	double value;
	long secs;

	*units = false;
	switch (p->format) {
	case DASHIO_DISPLAY_FORMAT_NUM:
		buf[0] = '\0';
		if (number(raw, &value)) {
			if (p->precision == 0) {
				swift_double(buf, size, value);
			} else {
				dashio_display_number(buf, size, value, p->precision);
			}
			*units = p->units[0] != '\0';
		}
		return;
	case DASHIO_DISPLAY_FORMAT_DATETIME:
	case DASHIO_DISPLAY_FORMAT_DTLONG:
		if (nice_date(buf, size, raw, p->format == DASHIO_DISPLAY_FORMAT_DTLONG,
			      offset_min)) {
			return;
		}
		break;
	case DASHIO_DISPLAY_FORMAT_INTVL:
		if (whole(raw, &secs)) {
			long total = labs(secs);
			long hours = MIN(total / 3600, 23);

			snprintf(buf, size, "%ld hrs : %ld mins : %ld secs", hours, total / 60 % 60,
				 total % 60);
			return;
		}
		break;
	case DASHIO_DISPLAY_FORMAT_SUBS:
		snprintf(buf, size, "%s", raw);
		for (uint8_t i = 0; i < p->num_replace; i++) {
			substitute(buf, size, p->replace[2 * i], p->replace[2 * i + 1]);
		}
		return;
	default:
		break;
	}
	snprintf(buf, size, "%s", raw);
}
