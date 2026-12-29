/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The clock's entries and time zones (dashio_task_clock.h). Times are UTC seconds or uptime ms,
 * from the caller. Nothing here blocks or allocates.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "dashio_task_clock.h"

#define DAY_S 86400

/* ================================ Dates ================================ */

/* Days since 1970-01-01 of a date in the proleptic Gregorian calendar (H. Hinnant's) */
static int64_t days_from_civil(int64_t y, unsigned int m, unsigned int d)
{
	y -= (m <= 2);
	int64_t era = (y >= 0 ? y : y - 399) / 400;
	unsigned int yoe = (unsigned int)(y - era * 400);
	unsigned int doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	unsigned int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;

	return era * 146097 + (int64_t)doe - 719468;
}

/* The year a day (since 1970-01-01) falls in */
static int64_t year_of(int64_t days)
{
	days += 719468;
	int64_t era = (days >= 0 ? days : days - 146096) / 146097;
	unsigned int doe = (unsigned int)(days - era * 146097);
	unsigned int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	unsigned int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned int mp = (5 * doy + 2) / 153;

	return (int64_t)yoe + era * 400 + (mp >= 10); /* January and February: the next year */
}

static int64_t floor_div(int64_t a, int64_t b)
{
	return (a >= 0) ? a / b : -((-a + b - 1) / b);
}

/* 0 Monday: 1970-01-01 was a Thursday */
static unsigned int weekday(int64_t days)
{
	return (unsigned int)(((days + 3) % 7 + 7) % 7);
}

static bool is_leap(int64_t y)
{
	return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

/* ================================ Time zones ================================ */

/* An offset or a rule's time: [+|-]hh[:mm[:ss]], hh up to max_h. The seconds, or -EINVAL. */
static int parse_hms(const char **p, int max_h, int32_t *out)
{
	const char *s = *p;
	int sign = 1;
	int part[3] = {0, 0, 0};

	if (*s == '+' || *s == '-') {
		sign = (*s == '-') ? -1 : 1;
		s++;
	}
	for (int i = 0; i < 3; i++) {
		if (i > 0) {
			if (*s != ':') {
				break;
			}
			s++;
		}
		if (*s < '0' || *s > '9') {
			return -EINVAL;
		}
		int digits = 0;

		while (*s >= '0' && *s <= '9' && digits < 3) {
			part[i] = part[i] * 10 + (*s++ - '0');
			digits++;
		}
		if ((i > 0 && (digits != 2 || part[i] > 59)) || (i == 0 && part[0] > max_h)) {
			return -EINVAL;
		}
	}
	*out = sign * (part[0] * 3600 + part[1] * 60 + part[2]);
	*p = s;
	return 0;
}

/* A zone's name: three or more letters, or <...> */
static int parse_name(const char **p)
{
	const char *s = *p;
	int len = 0;

	if (*s == '<') {
		for (s++; *s != '>'; s++, len++) {
			if (*s == '\0') {
				return -EINVAL;
			}
		}
		s++;
	} else {
		while ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z')) {
			s++;
			len++;
		}
	}
	if (len < 3) {
		return -EINVAL;
	}
	*p = s;
	return 0;
}

static unsigned int parse_uint(const char **p, unsigned int max, int *err)
{
	unsigned int v = 0;
	const char *s = *p;

	if (*s < '0' || *s > '9') {
		*err = -EINVAL;
		return 0;
	}
	while (*s >= '0' && *s <= '9' && v <= max) {
		v = v * 10 + (unsigned int)(*s++ - '0');
	}
	if (v > max) {
		*err = -EINVAL;
	}
	*p = s;
	return v;
}

static int parse_rule(const char **p, struct dashio_task_clock_rule *r)
{
	int err = 0;

	memset(r, 0, sizeof(*r));
	r->time_s = 2 * 3600;
	if (**p == 'J') {
		(*p)++;
		r->form = 'J';
		r->n = (uint16_t)parse_uint(p, 365, &err);
		err = (err == 0 && r->n == 0) ? -EINVAL : err;
	} else if (**p == 'M') {
		(*p)++;
		r->form = 'M';
		r->month = (uint8_t)parse_uint(p, 12, &err);
		if (err == 0 && *(*p)++ == '.') {
			r->week = (uint8_t)parse_uint(p, 5, &err);
		} else {
			err = -EINVAL;
		}
		if (err == 0 && *(*p)++ == '.') {
			r->day = (uint8_t)parse_uint(p, 6, &err);
		} else {
			err = -EINVAL;
		}
		if (err == 0 && (r->month == 0 || r->week == 0)) {
			err = -EINVAL;
		}
	} else {
		r->form = 'D';
		r->n = (uint16_t)parse_uint(p, 365, &err);
	}
	if (err == 0 && **p == '/') {
		(*p)++;
		err = parse_hms(p, 167, &r->time_s);
	}
	return err;
}

int dashio_task_clock_tz_parse(const char *text, struct dashio_task_clock_tz *tz)
{
	const char *p = text;
	int32_t west;

	memset(tz, 0, sizeof(*tz));
	if (text[0] == '\0') {
		return 0; /* UTC */
	}
	if (parse_name(&p) != 0 || parse_hms(&p, 24, &west) != 0) {
		return -EINVAL;
	}
	tz->std_east = -west; /* POSIX counts west of Greenwich */
	tz->dst_east = tz->std_east + 3600;
	if (*p == '\0') {
		return 0;
	}
	if (parse_name(&p) != 0) {
		return -EINVAL;
	}
	if (*p != ',' && *p != '\0') {
		if (parse_hms(&p, 24, &west) != 0) {
			return -EINVAL;
		}
		tz->dst_east = -west;
	}
	/* The rules aren't optional here: a default would be some country's */
	if (*p++ != ',' || parse_rule(&p, &tz->start) != 0 || *p++ != ',' ||
	    parse_rule(&p, &tz->end) != 0 || *p != '\0') {
		return -EINVAL;
	}
	tz->has_dst = true;
	return 0;
}

/* The day (since 1970-01-01) a rule falls on in @p year */
static int64_t rule_day(const struct dashio_task_clock_rule *r, int64_t year)
{
	int64_t jan1 = days_from_civil(year, 1, 1);

	switch (r->form) {
	case 'J': /* 1 to 365, never 29 February */
		return jan1 + r->n - 1 + ((is_leap(year) && r->n >= 60) ? 1 : 0);
	case 'D':
		return jan1 + r->n;
	default: {
		int64_t first = days_from_civil(year, r->month, 1);
		int64_t next = (r->month == 12) ? days_from_civil(year + 1, 1, 1)
						: days_from_civil(year, r->month + 1, 1);
		unsigned int sunday0 = (weekday(first) + 1) % 7;
		int64_t day = first + (r->day + 7 - sunday0) % 7 + (int64_t)(r->week - 1) * 7;

		while (day >= next) { /* Week 5: the last */
			day -= 7;
		}
		return day;
	}
	}
}

int32_t dashio_task_clock_tz_offset(const struct dashio_task_clock_tz *tz, int64_t utc)
{
	if (!tz->has_dst) {
		return tz->std_east;
	}
	int64_t year = year_of(floor_div(utc + tz->std_east, DAY_S));
	int64_t start = rule_day(&tz->start, year) * DAY_S + tz->start.time_s - tz->std_east;
	int64_t end = rule_day(&tz->end, year) * DAY_S + tz->end.time_s - tz->dst_east;
	bool dst = (start < end) ? (utc >= start && utc < end) /* The northern hemisphere's */
				 : (utc < end || utc >= start);

	return dst ? tz->dst_east : tz->std_east;
}

/* The first second in (lo, hi] whose offset isn't lo's */
static int64_t change_after(const struct dashio_task_clock_tz *tz, int64_t lo, int64_t hi)
{
	int32_t from = dashio_task_clock_tz_offset(tz, lo);

	while (hi - lo > 1) {
		int64_t mid = lo + (hi - lo) / 2;

		if (dashio_task_clock_tz_offset(tz, mid) == from) {
			lo = mid;
		} else {
			hi = mid;
		}
	}
	return hi;
}

/* When local time @p local (seconds, as if UTC) first happens, or is skipped */
static int64_t local_to_utc(const struct dashio_task_clock_tz *tz, int64_t local)
{
	int64_t a = local - tz->std_east;
	int64_t b = local - (tz->has_dst ? tz->dst_east : tz->std_east);
	bool a_ok = dashio_task_clock_tz_offset(tz, a) == tz->std_east;
	bool b_ok = tz->has_dst && dashio_task_clock_tz_offset(tz, b) == tz->dst_east;

	if (a_ok && b_ok) {
		return (a < b) ? a : b; /* It happens twice: the first */
	}
	if (a_ok || b_ok) {
		return a_ok ? a : b;
	}
	/* Skipped: due when the clock moves past it */
	return change_after(tz, (a < b) ? a : b, (a < b) ? b : a);
}

int64_t dashio_task_clock_next_at(const struct dashio_task_clock_tz *tz, int32_t at_s, uint8_t days,
				  int64_t after)
{
	if ((days & 0x7f) == 0) {
		return -1;
	}
	int64_t today = floor_div(after + dashio_task_clock_tz_offset(tz, after), DAY_S);

	for (int64_t d = today - 1; d <= today + 8; d++) {
		if ((days & (1U << weekday(d))) == 0) {
			continue;
		}
		int64_t utc = local_to_utc(tz, d * DAY_S + at_s);

		if (utc > after) {
			return utc;
		}
	}
	return -1; /* Not reached: each week has a day */
}

/* ================================ Fields ================================ */

int dashio_task_clock_parse_time(const char *text)
{
	unsigned int h, m, s = 0;
	char end;
	int n = sscanf(text, "%2u:%2u:%2u%c", &h, &m, &s, &end);

	if ((n != 2 && n != 3) || h > 23 || m > 59 || s > 59 ||
	    strlen(text) != (n == 2 ? 5U : 8U) || text[2] != ':') {
		return -EINVAL;
	}
	return (int)(h * 3600 + m * 60 + s);
}

int dashio_task_clock_parse_days(const char *text)
{
	int mask = 0;

	if (text[0] == '\0' || strlen(text) > 7) {
		return -EINVAL;
	}
	for (const char *c = text; *c != '\0'; c++) {
		if (*c < '0' || *c > '6' || (mask & (1 << (*c - '0')))) {
			return -EINVAL;
		}
		mask |= 1 << (*c - '0');
	}
	return mask;
}

int32_t dashio_task_clock_parse_secs(const char *text)
{
	int32_t v = 0;

	if (text[0] == '\0' || strlen(text) > 5) {
		return -EINVAL;
	}
	for (const char *c = text; *c != '\0'; c++) {
		if (*c < '0' || *c > '9') {
			return -EINVAL;
		}
		v = v * 10 + (*c - '0');
	}
	return (v >= 1 && v <= DASHIO_TASK_CLOCK_MAX_S) ? v : -EINVAL;
}

bool dashio_task_clock_id_ok(const char *id)
{
	/* The words TMR's replies and requests use where an entry's ID could be */
	static const char *const words[] = {"SET", "DEL", "START", "STOP", "TZ", "END", "FAIL"};
	size_t len = strlen(id);

	if (len == 0 || len > DASHIO_TASK_CLOCK_ID_LEN) {
		return false;
	}
	for (size_t i = 0; i < len; i++) {
		if ((unsigned char)id[i] < 0x20 || id[i] == 0x7F) {
			return false; /* A tab or newline would break TMR's fields */
		}
	}
	for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
		if (strcmp(id, words[i]) == 0) {
			return false;
		}
	}
	return true;
}

/* ================================ Entries ================================ */

void dashio_task_clock_init(struct dashio_task_clock *tc)
{
	memset(tc, 0, sizeof(*tc));
}

struct dashio_task_clock_entry *dashio_task_clock_find(struct dashio_task_clock *tc, const char *id)
{
	for (int i = 0; i < tc->count; i++) {
		if (strcmp(tc->entries[i].id, id) == 0) {
			return &tc->entries[i];
		}
	}
	return NULL;
}

/* The entry with @p id, or a new one in its place by ID; NULL with *err set */
static struct dashio_task_clock_entry *entry_for(struct dashio_task_clock *tc, const char *id,
						 int *err)
{
	struct dashio_task_clock_entry *e = dashio_task_clock_find(tc, id);

	if (e != NULL) {
		return e;
	}
	if (!dashio_task_clock_id_ok(id)) {
		*err = -EINVAL;
		return NULL;
	}
	if (tc->count >= CONFIG_DASHIO_TASK_CLOCK_ENTRIES) {
		*err = -ENOSPC;
		return NULL;
	}
	int at = 0;

	while (at < tc->count && strcmp(tc->entries[at].id, id) < 0) {
		at++;
	}
	memmove(&tc->entries[at + 1], &tc->entries[at], (tc->count - at) * sizeof(tc->entries[0]));
	tc->count++;
	e = &tc->entries[at];
	memset(e, 0, sizeof(*e));
	strcpy(e->id, id);
	return e;
}

struct dashio_task_clock_entry *dashio_task_clock_set_at(struct dashio_task_clock *tc,
							 const char *id, int32_t at_s, uint8_t days,
							 int64_t now_utc, int *err)
{
	if (at_s < 0 || at_s >= DAY_S || (days & 0x7f) == 0 || days > 0x7f) {
		*err = -EINVAL;
		return NULL;
	}
	struct dashio_task_clock_entry *e = entry_for(tc, id, err);

	if (e != NULL) {
		e->kind = DASHIO_TASK_CLOCK_AT;
		e->at_s = at_s;
		e->days = days;
		e->running = false;
		e->due_utc = (now_utc < 0)
				     ? -1
				     : dashio_task_clock_next_at(&tc->tz, at_s, days, now_utc);
	}
	return e;
}

struct dashio_task_clock_entry *dashio_task_clock_set_int(struct dashio_task_clock *tc,
							  const char *id, uint32_t secs,
							  bool repeat, int64_t now_ms, int *err)
{
	if (secs < 1 || secs > DASHIO_TASK_CLOCK_MAX_S) {
		*err = -EINVAL;
		return NULL;
	}
	struct dashio_task_clock_entry *e = entry_for(tc, id, err);

	if (e != NULL) {
		e->kind = DASHIO_TASK_CLOCK_INT;
		e->secs = secs;
		e->repeat = repeat;
		e->running = repeat; /* A REPEAT runs from now; a ONCE waits to be started */
		e->due_ms = now_ms + (int64_t)secs * 1000;
		e->due_utc = -1;
	}
	return e;
}

int dashio_task_clock_del(struct dashio_task_clock *tc, const char *id)
{
	struct dashio_task_clock_entry *e = dashio_task_clock_find(tc, id);

	if (e == NULL) {
		return -ENOENT;
	}
	int at = (int)(e - tc->entries);

	memmove(e, e + 1, (tc->count - at - 1) * sizeof(*e));
	tc->count--;
	return 0;
}

int dashio_task_clock_start(struct dashio_task_clock *tc, const char *id, uint32_t secs,
			    int64_t now_ms)
{
	struct dashio_task_clock_entry *e = dashio_task_clock_find(tc, id);

	if (e == NULL) {
		return -ENOENT;
	}
	if (e->kind != DASHIO_TASK_CLOCK_INT || secs > DASHIO_TASK_CLOCK_MAX_S) {
		return -EINVAL;
	}
	e->running = true;
	e->due_ms = now_ms + (int64_t)(secs != 0 ? secs : e->secs) * 1000;
	return 0;
}

int dashio_task_clock_stop(struct dashio_task_clock *tc, const char *id)
{
	struct dashio_task_clock_entry *e = dashio_task_clock_find(tc, id);

	if (e == NULL) {
		return -ENOENT;
	}
	if (e->kind != DASHIO_TASK_CLOCK_INT) {
		return -EINVAL;
	}
	e->running = false;
	return 0;
}

void dashio_task_clock_time_set(struct dashio_task_clock *tc, int64_t now_utc)
{
	for (int i = 0; i < tc->count; i++) {
		struct dashio_task_clock_entry *e = &tc->entries[i];

		if (e->kind == DASHIO_TASK_CLOCK_AT) {
			e->due_utc =
				dashio_task_clock_next_at(&tc->tz, e->at_s, e->days, now_utc - 1);
		}
	}
}

void dashio_task_clock_tz_set(struct dashio_task_clock *tc, const char *text,
			      const struct dashio_task_clock_tz *tz, int64_t now_utc)
{
	strncpy(tc->tz_text, text, sizeof(tc->tz_text) - 1);
	tc->tz_text[sizeof(tc->tz_text) - 1] = '\0';
	tc->tz = *tz;
	if (now_utc >= 0) {
		dashio_task_clock_time_set(tc, now_utc);
	}
}

static bool is_due(const struct dashio_task_clock_entry *e, int64_t now_ms, int64_t now_utc)
{
	if (e->kind == DASHIO_TASK_CLOCK_INT) {
		return e->running && now_ms >= e->due_ms;
	}
	return now_utc >= 0 && e->due_utc >= 0 && now_utc >= e->due_utc;
}

const struct dashio_task_clock_entry *dashio_task_clock_take_due(struct dashio_task_clock *tc,
								 int64_t now_ms, int64_t now_utc)
{
	for (int i = 0; i < tc->count; i++) {
		struct dashio_task_clock_entry *e = &tc->entries[i];

		if (!is_due(e, now_ms, now_utc)) {
			continue;
		}
		if (e->kind == DASHIO_TASK_CLOCK_AT) {
			/* After a jump forward, the next one after now: missed days aren't caught
			 * up */
			int64_t from = (now_utc > e->due_utc) ? now_utc : e->due_utc;

			e->due_utc = dashio_task_clock_next_at(&tc->tz, e->at_s, e->days, from);
		} else if (e->repeat) {
			e->due_ms += (int64_t)e->secs * 1000;
			if (e->due_ms <= now_ms) {
				e->due_ms = now_ms + (int64_t)e->secs * 1000; /* Fell behind */
			}
		} else {
			e->running = false;
		}
		return e;
	}
	return NULL;
}

int64_t dashio_task_clock_wait_ms(const struct dashio_task_clock *tc, int64_t now_ms,
				  int64_t now_utc)
{
	int64_t wait = -1;

	for (int i = 0; i < tc->count; i++) {
		const struct dashio_task_clock_entry *e = &tc->entries[i];
		int64_t w;

		if (e->kind == DASHIO_TASK_CLOCK_INT && e->running) {
			w = e->due_ms - now_ms;
		} else if (e->kind == DASHIO_TASK_CLOCK_AT && now_utc >= 0 && e->due_utc >= 0) {
			w = (e->due_utc - now_utc) * 1000;
		} else {
			continue;
		}
		w = (w < 0) ? 0 : w;
		wait = (wait < 0 || w < wait) ? w : wait;
	}
	return wait;
}

int dashio_task_clock_entry_text(const struct dashio_task_clock_entry *e, int64_t now_ms, char *buf,
				 size_t size)
{
	int len;

	if (e->kind == DASHIO_TASK_CLOCK_AT) {
		char days[8];
		int n = 0;

		for (int d = 0; d < 7; d++) {
			if (e->days & (1 << d)) {
				days[n++] = (char)('0' + d);
			}
		}
		days[n] = '\0';
		int h = e->at_s / 3600;
		int m = e->at_s / 60 % 60;
		int s = e->at_s % 60;

		len = (s != 0) ? snprintf(buf, size, "AT\t%02d:%02d:%02d\t%s", h, m, s, days)
			       : snprintf(buf, size, "AT\t%02d:%02d\t%s", h, m, days);
	} else {
		int64_t left = e->running ? (e->due_ms - now_ms + 999) / 1000 : 0;

		left = (left < 0) ? 0 : left;
		len = snprintf(buf, size, "INT\t%u\t%s\t%s\t%lld", (unsigned int)e->secs,
			       e->repeat ? "REPEAT" : "ONCE", e->running ? "RUN" : "STOP",
			       (long long)left);
	}
	return (len < 0 || (size_t)len >= size) ? -ENOSPC : len;
}
