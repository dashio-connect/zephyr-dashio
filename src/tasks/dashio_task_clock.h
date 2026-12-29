/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The clock (docs/tasks.md, "The clock"): its entries, alerts at a time of day and intervals, and
 * when each is due, in the clock's time zone. Like the engine, it calls nothing in the kernel: the
 * caller gives the uptime and the time, so it builds on the host too (tests/tasks_host).
 * dashio_tasks_clock.c is the library's side: the work item, the TMR messages, settings.
 */

#ifndef DASHIO_TASK_CLOCK_H
#define DASHIO_TASK_CLOCK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef CONFIG_DASHIO_TASK_CLOCK_ENTRIES
#define CONFIG_DASHIO_TASK_CLOCK_ENTRIES 8
#endif

#define DASHIO_TASK_CLOCK_ID_LEN 8     /* An entry's ID, as a control ID */
#define DASHIO_TASK_CLOCK_TZ_LEN 63    /* The longest time zone text */
#define DASHIO_TASK_CLOCK_MAX_S  86400 /* The longest interval */

enum dashio_task_clock_kind {
	DASHIO_TASK_CLOCK_AT = 1, /* An alert, at a time of day */
	DASHIO_TASK_CLOCK_INT,    /* An interval */
};

/* A day of the year a time zone's daylight saving starts or ends on, and the local time */
struct dashio_task_clock_rule {
	uint8_t form; /* 'J': day 1 to 365, no 29 February; 'D': day 0 to 365; 'M': month, week, day
		       */
	uint8_t month;
	uint8_t week;
	uint8_t day; /* 'M': the weekday, 0 Sunday */
	uint16_t n;  /* 'J', 'D': the day */
	int32_t time_s;
};

/* A POSIX TZ: offsets east of UTC, in seconds */
struct dashio_task_clock_tz {
	int32_t std_east;
	int32_t dst_east;
	bool has_dst;
	struct dashio_task_clock_rule start; /* In standard time */
	struct dashio_task_clock_rule end;   /* In daylight saving time */
};

struct dashio_task_clock_entry {
	char id[DASHIO_TASK_CLOCK_ID_LEN + 1];
	uint8_t kind; /* enum dashio_task_clock_kind */
	/* Kept in settings */
	uint8_t days;  /* AT: a bit for each weekday, bit 0 Monday */
	bool repeat;   /* INT: REPEAT, else ONCE */
	int32_t at_s;  /* AT: seconds past local midnight */
	uint32_t secs; /* INT: its length */
	/* Not kept */
	bool running;    /* INT */
	int64_t due_ms;  /* INT, running: the uptime it's due at */
	int64_t due_utc; /* AT: when it's next due, or -1 until the time is known */
};

struct dashio_task_clock {
	struct dashio_task_clock_entry
		entries[CONFIG_DASHIO_TASK_CLOCK_ENTRIES]; /* In order of ID */
	uint8_t count;
	char tz_text[DASHIO_TASK_CLOCK_TZ_LEN + 1]; /* "" for UTC */
	struct dashio_task_clock_tz tz;
};

/* ---- Time zones ---- */

/* Parse a POSIX TZ ("NZST-12NZDT,M9.5.0,M4.1.0/3"): 0, or -EINVAL. "" is UTC. */
int dashio_task_clock_tz_parse(const char *text, struct dashio_task_clock_tz *tz);

/* The offset east of UTC, in seconds, at @p utc */
int32_t dashio_task_clock_tz_offset(const struct dashio_task_clock_tz *tz, int64_t utc);

/*
 * When an alert at @p at_s past local midnight, on the weekdays in @p days (bit 0 Monday), is next
 * due after @p after (UTC seconds): the UTC seconds, or -1 for no days. A time the clock skips
 * (daylight saving starting) is due when it's skipped; one that comes twice is due the first time.
 */
int64_t dashio_task_clock_next_at(const struct dashio_task_clock_tz *tz, int32_t at_s, uint8_t days,
				  int64_t after);

/* ---- Fields of TMR messages ---- */

/* "HH:MM" or "HH:MM:SS": the seconds past midnight, or -EINVAL */
int dashio_task_clock_parse_time(const char *text);

/* Weekday digits, 0 Monday to 6 Sunday ("01234"): the mask, or -EINVAL */
int dashio_task_clock_parse_days(const char *text);

/* Seconds as a whole number, 1 to DASHIO_TASK_CLOCK_MAX_S: them, or -EINVAL */
int32_t dashio_task_clock_parse_secs(const char *text);

/* An entry ID: 1 to 8 characters, no control characters, and none of the TMR message's words */
bool dashio_task_clock_id_ok(const char *id);

/* ---- The entries ---- */

void dashio_task_clock_init(struct dashio_task_clock *tc);

/* The entry with @p id, or NULL */
struct dashio_task_clock_entry *dashio_task_clock_find(struct dashio_task_clock *tc,
						       const char *id);

/*
 * Add or change an alert. @p now_utc: the time, or -1 if it isn't known. The entry, or NULL:
 * the clock is full (-ENOSPC in *err) or a field is wrong (-EINVAL).
 */
struct dashio_task_clock_entry *dashio_task_clock_set_at(struct dashio_task_clock *tc,
							 const char *id, int32_t at_s, uint8_t days,
							 int64_t now_utc, int *err);

/* Add or change an interval: stopped, then a REPEAT runs from @p now_ms. As set_at() returns. */
struct dashio_task_clock_entry *dashio_task_clock_set_int(struct dashio_task_clock *tc,
							  const char *id, uint32_t secs,
							  bool repeat, int64_t now_ms, int *err);

/* Remove an entry: 0, or -ENOENT */
int dashio_task_clock_del(struct dashio_task_clock *tc, const char *id);

/*
 * Start an interval, again from the full time if it's running, or for @p secs this time (0: its
 * own). 0, -ENOENT if there's none, or -EINVAL for an alert or seconds out of range.
 */
int dashio_task_clock_start(struct dashio_task_clock *tc, const char *id, uint32_t secs,
			    int64_t now_ms);

/* Stop an interval: 0, -ENOENT, or -EINVAL for an alert */
int dashio_task_clock_stop(struct dashio_task_clock *tc, const char *id);

/* The time is now known, or has changed: each alert is next due after @p now_utc - 1 */
void dashio_task_clock_time_set(struct dashio_task_clock *tc, int64_t now_utc);

/* A new time zone (already parsed): the alerts follow it */
void dashio_task_clock_tz_set(struct dashio_task_clock *tc, const char *text,
			      const struct dashio_task_clock_tz *tz, int64_t now_utc);

/*
 * The entry due now that comes first by ID, moved on to its next time (a REPEAT's next, a ONCE
 * stopped, an alert's next day), or NULL if none is due. @p now_utc -1: the time isn't known, so no
 * alert is due.
 */
const struct dashio_task_clock_entry *dashio_task_clock_take_due(struct dashio_task_clock *tc,
								 int64_t now_ms, int64_t now_utc);

/* How long until the next entry is due, in ms (0 if one is), or -1 if none will be */
int64_t dashio_task_clock_wait_ms(const struct dashio_task_clock *tc, int64_t now_ms,
				  int64_t now_utc);

/*
 * An entry's fields for TMR's reply after "<entry>\t", into @p buf: "AT\t07:30\t01234" or
 * "INT\t120\tONCE\tRUN\t87". The length, or negative if it doesn't fit.
 */
int dashio_task_clock_entry_text(const struct dashio_task_clock_entry *e, int64_t now_ms, char *buf,
				 size_t size);

#endif /* DASHIO_TASK_CLOCK_H */
