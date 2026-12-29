/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The clock (CONFIG_DASHIO_TASK_CLOCK, docs/tasks.md "The clock"): the library's side of
 * dashio_task_clock.c. All on the DCM's work queue, as the tasks are: the TMR messages, the
 * firmware's calls (dashio_tasks.h, waiting for the queue as dashio_tasks_load() does), the work
 * item that runs the clock's task when an entry is due, the tmr output, and the clock being set.
 * The entries and the time zone are kept in settings, dashio_cfg/clock; where an interval had got
 * to isn't.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/clock.h>

#include <dashio.h>
#include <dashio_conn.h>
#include <dashio_internals.h>
#include <dashio_tasks.h>

#include "dashio_task_clock.h"
#include "dashio_tasks_priv.h"

LOG_MODULE_DECLARE(dashio_tasks, CONFIG_DASHIO_TASKS_LOG_LEVEL);

#define CLOCK_KEY     "dashio_cfg/clock"
#define CLOCK_VERSION 1

static struct dashio_task_clock task_clock;
static bool clock_ready; /* dashio_tasks_clock_init() has run: the firmware's calls can */

/* What's kept of an entry */
struct stored_entry {
	char id[DASHIO_TASK_CLOCK_ID_LEN + 1];
	uint8_t kind;
	uint8_t days;
	uint8_t repeat;
	int32_t at_s;
	uint32_t secs;
};

struct stored_clock {
	uint8_t version;
	uint8_t count;
	char tz[DASHIO_TASK_CLOCK_TZ_LEN + 1];
	struct stored_entry entries[CONFIG_DASHIO_TASK_CLOCK_ENTRIES];
};

static struct stored_clock stored; /* For settings: not on the DCM's stack */

/* The time, or -1 until it's set */
static int64_t now_utc(void)
{
	struct timespec now;

	if (!dashio_clock_valid() || sys_clock_gettime(SYS_CLOCK_REALTIME, &now) != 0) {
		return -1;
	}
	return now.tv_sec;
}

static void clock_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(clock_work, clock_work_handler);

/* The work item, for the next entry due */
static void reschedule(void)
{
	int64_t wait = dashio_task_clock_wait_ms(&task_clock, k_uptime_get(), now_utc());

	if (wait < 0) {
		(void)k_work_cancel_delayable(&clock_work);
	} else {
		(void)dashio_work_reschedule(&clock_work, K_MSEC(wait));
	}
}

static void clock_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	/* Each due entry moves on to its next time, so this ends; at most one run of each */
	for (int i = 0; i < CONFIG_DASHIO_TASK_CLOCK_ENTRIES; i++) {
		const struct dashio_task_clock_entry *e =
			dashio_task_clock_take_due(&task_clock, k_uptime_get(), now_utc());

		if (e == NULL) {
			break;
		}
		char id[DASHIO_TASK_CLOCK_ID_LEN + 1];

		strcpy(id, e->id); /* The run's tmr may change the table */
		LOG_DBG("Clock: %s due", id);
		dashio_tasks_run_clock(id, (e->kind == DASHIO_TASK_CLOCK_AT) ? "AT" : "INT");
	}
	reschedule();
}

static void save(void)
{
	memset(&stored, 0, sizeof(stored));
	stored.version = CLOCK_VERSION;
	stored.count = task_clock.count;
	strcpy(stored.tz, task_clock.tz_text);
	for (int i = 0; i < task_clock.count; i++) {
		const struct dashio_task_clock_entry *e = &task_clock.entries[i];
		struct stored_entry *s = &stored.entries[i];

		strcpy(s->id, e->id);
		s->kind = e->kind;
		s->days = e->days;
		s->repeat = e->repeat;
		s->at_s = e->at_s;
		s->secs = e->secs;
	}
	int err = settings_save_one(CLOCK_KEY, &stored, sizeof(stored));

	if (err != 0) {
		LOG_ERR("Clock not saved: %d", err);
	}
}

void dashio_tasks_clock_init(void)
{
	struct dashio_task_clock_tz tz;
	int64_t utc = now_utc();
	int err = 0;

	dashio_task_clock_init(&task_clock);
	clock_ready = true;
	if (settings_load_one(CLOCK_KEY, &stored, sizeof(stored)) != sizeof(stored) ||
	    stored.version != CLOCK_VERSION) {
		return;
	}
	stored.tz[sizeof(stored.tz) - 1] = '\0';
	if (dashio_task_clock_tz_parse(stored.tz, &tz) == 0) {
		dashio_task_clock_tz_set(&task_clock, stored.tz, &tz, -1);
	}
	for (int i = 0; i < MIN(stored.count, CONFIG_DASHIO_TASK_CLOCK_ENTRIES); i++) {
		const struct stored_entry *s = &stored.entries[i];
		char id[DASHIO_TASK_CLOCK_ID_LEN + 1];

		memcpy(id, s->id, sizeof(id) - 1);
		id[sizeof(id) - 1] = '\0';
		/* A REPEAT runs from start-up; a ONCE that was running isn't */
		const struct dashio_task_clock_entry *e =
			(s->kind == DASHIO_TASK_CLOCK_AT)
				? dashio_task_clock_set_at(&task_clock, id, s->at_s, s->days, utc,
							   &err)
				: dashio_task_clock_set_int(&task_clock, id, s->secs, s->repeat,
							    k_uptime_get(), &err);
		if (e == NULL) {
			LOG_ERR("Clock entry %s not loaded: %d", id, err);
		}
	}
	LOG_INF("Clock: %d entries", task_clock.count);
	reschedule();
}

void dashio_tasks_clock_timer(const char *id, bool start, uint32_t secs)
{
	int err = start ? dashio_task_clock_start(&task_clock, id, secs, k_uptime_get())
			: dashio_task_clock_stop(&task_clock, id);

	if (err != 0) {
		LOG_DBG("tmr %s %s: %d", start ? "start" : "stop", id, err);
		return; /* An ID the task_clock doesn't have: the entries change without the tasks
			 */
	}
	reschedule();
}

/* The clock was set, or set again: the alerts from the new time */
static void clock_event(const struct dashio_app_event_msg *evt)
{
	if (evt->event == DASHIO_APP_EVT_CLOCK_SET) {
		dashio_task_clock_time_set(&task_clock, now_utc());
		reschedule();
	}
}
DASHIO_EVENT_HANDLER_DEFINE(tasks_clock, 5, clock_event);

int32_t dashio_tasks_clock_offset(int64_t utc)
{
	return dashio_task_clock_tz_offset(&task_clock.tz, utc);
}

/* =========== Changing the entries: the TMR messages and the firmware's =========== */

/* Add or change an alert: the entry, or NULL with the error in *err */
static const struct dashio_task_clock_entry *set_alert(const char *id, const char *time,
						       const char *days, int *err)
{
	int at_s = dashio_task_clock_parse_time(time);
	int day_mask = dashio_task_clock_parse_days(days);

	if (at_s < 0 || day_mask <= 0) {
		*err = -EINVAL;
		return NULL;
	}
	const struct dashio_task_clock_entry *e =
		dashio_task_clock_set_at(&task_clock, id, at_s, (uint8_t)day_mask, now_utc(), err);

	if (e != NULL) {
		save();
	}
	return e;
}

static const struct dashio_task_clock_entry *set_interval(const char *id, uint32_t secs,
							  bool repeat, int *err)
{
	const struct dashio_task_clock_entry *e =
		dashio_task_clock_set_int(&task_clock, id, secs, repeat, k_uptime_get(), err);

	if (e != NULL) {
		save();
	}
	return e;
}

static int delete_entry(const char *id)
{
	int err = dashio_task_clock_del(&task_clock, id);

	if (err == 0) {
		save();
	}
	return err;
}

/* -ENOENT for no such entry, -EINVAL for an alert */
static int start_stop(const char *id, bool start, uint32_t secs)
{
	return start ? dashio_task_clock_start(&task_clock, id, secs, k_uptime_get())
		     : dashio_task_clock_stop(&task_clock, id);
}

static int set_zone(const char *text)
{
	struct dashio_task_clock_tz tz;

	if (strlen(text) > DASHIO_TASK_CLOCK_TZ_LEN || dashio_task_clock_tz_parse(text, &tz) != 0) {
		return -EINVAL;
	}
	dashio_task_clock_tz_set(&task_clock, text, &tz, now_utc());
	save();
	return 0;
}

/* ================================ The firmware's calls ================================ */

enum clock_op {
	OP_ALERT,
	OP_INTERVAL,
	OP_DELETE,
	OP_START,
	OP_STOP,
	OP_ZONE,
	OP_COUNT,
};

struct clock_call {
	enum clock_op op;
	const char *id;
	const char *a; /* an alert's time; a zone */
	const char *b; /* an alert's days */
	uint32_t secs;
	bool repeat;
};

static int do_call(const struct clock_call *c)
{
	int err = 0;

	switch (c->op) {
	case OP_ALERT:
		(void)set_alert(c->id, c->a, c->b, &err);
		break;
	case OP_INTERVAL:
		(void)set_interval(c->id, c->secs, c->repeat, &err);
		break;
	case OP_DELETE:
		err = delete_entry(c->id);
		break;
	case OP_START:
	case OP_STOP:
		err = start_stop(c->id, c->op == OP_START, c->secs);
		break;
	case OP_ZONE:
		err = set_zone(c->a);
		break;
	case OP_COUNT:
		return task_clock.count;
	}
	reschedule();
	return err;
}

static struct {
	struct k_work work;
	struct k_sem done;
	const struct clock_call *call;
	int ret;
} call_req;
static K_MUTEX_DEFINE(call_lock); /* One caller at a time */

static void call_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	call_req.ret = do_call(call_req.call);
	k_sem_give(&call_req.done);
}

/* On the DCM's queue, as the TMR messages are: straight away from a handler, else waiting */
static int call(const struct clock_call *c)
{
	int ret;

	if (!clock_ready) {
		return -EAGAIN;
	}
	if ((c->op != OP_COUNT && c->op != OP_ZONE && c->id == NULL) ||
	    ((c->op == OP_ALERT || c->op == OP_ZONE) && c->a == NULL) ||
	    (c->op == OP_ALERT && c->b == NULL)) {
		return -EINVAL;
	}
	if (k_current_get() == k_work_queue_thread_get(&dashio_dcm_work_q)) {
		return do_call(c);
	}
	k_mutex_lock(&call_lock, K_FOREVER);
	k_work_init(&call_req.work, call_work_handler);
	k_sem_init(&call_req.done, 0, 1);
	call_req.call = c;
	(void)dashio_work_submit(&call_req.work);
	k_sem_take(&call_req.done, K_FOREVER);
	ret = call_req.ret;
	k_mutex_unlock(&call_lock);
	return ret;
}

int dashio_tasks_clock_set_alert(const char *id, const char *time, const char *days)
{
	return call(&(struct clock_call){.op = OP_ALERT, .id = id, .a = time, .b = days});
}

int dashio_tasks_clock_set_interval(const char *id, uint32_t seconds, bool repeat)
{
	return call(&(struct clock_call){
		.op = OP_INTERVAL, .id = id, .secs = seconds, .repeat = repeat});
}

int dashio_tasks_clock_delete(const char *id)
{
	return call(&(struct clock_call){.op = OP_DELETE, .id = id});
}

int dashio_tasks_clock_start(const char *id, uint32_t seconds)
{
	return call(&(struct clock_call){.op = OP_START, .id = id, .secs = seconds});
}

int dashio_tasks_clock_stop(const char *id)
{
	return call(&(struct clock_call){.op = OP_STOP, .id = id});
}

int dashio_tasks_clock_set_zone(const char *zone)
{
	return call(&(struct clock_call){.op = OP_ZONE, .a = zone});
}

int dashio_tasks_clock_count(void)
{
	return call(&(struct clock_call){.op = OP_COUNT});
}

/* ================================ TMR messages ================================ */

static void reply(const dashio_rx_msg_t *msg, const char *fmt, ...)
{
	char buf[DASHIO_MAX_DEVICE_ID_LEN + DASHIO_TASK_CLOCK_TZ_LEN + 48];
	int len = snprintf(buf, sizeof(buf), "\t%s\tTMR\t", dashio_device_id());
	va_list ap;

	va_start(ap, fmt);
	len += vsnprintf(&buf[len], sizeof(buf) - len, fmt, ap);
	va_end(ap);
	if (len > 0 && (size_t)len < sizeof(buf) - 1) {
		buf[len++] = '\n';
		(void)dashio_send_to(&msg->dashio_from_connection, buf, len);
	}
}

static void reply_entry(const dashio_rx_msg_t *msg, const struct dashio_task_clock_entry *e)
{
	char text[48];

	if (dashio_task_clock_entry_text(e, k_uptime_get(), text, sizeof(text)) > 0) {
		reply(msg, "%s\t%s", e->id, text);
	}
}

static void reply_fail(const dashio_rx_msg_t *msg, int err)
{
	reply(msg, "FAIL\t%s", (err == -ENOSPC) ? "FULL" : (err == -ENOENT) ? "NOT_FOUND" : "BAD");
}

static void list(const dashio_rx_msg_t *msg)
{
	for (int i = 0; i < task_clock.count; i++) {
		reply_entry(msg, &task_clock.entries[i]);
	}
	if (task_clock.tz_text[0] != '\0') {
		reply(msg, "TZ\t%s", task_clock.tz_text);
	}
	reply(msg, "END");
}

/* SET <entry> AT <time> <days>, or SET <entry> INT <seconds> <REPEAT|ONCE> */
static int set(const dashio_rx_msg_t *msg, const dashio_tmr_msg_t *t)
{
	const struct dashio_task_clock_entry *e = NULL;
	int err = -EINVAL;

	if (t->argc != 4) {
		return -EINVAL;
	}
	if (strcmp(t->args[1], "AT") == 0) {
		e = set_alert(t->args[0], t->args[2], t->args[3], &err);
	} else if (strcmp(t->args[1], "INT") == 0) {
		int32_t secs = dashio_task_clock_parse_secs(t->args[2]);
		bool repeat = strcmp(t->args[3], "REPEAT") == 0;

		if (secs > 0 && (repeat || strcmp(t->args[3], "ONCE") == 0)) {
			e = set_interval(t->args[0], (uint32_t)secs, repeat, &err);
		}
	}
	if (e == NULL) {
		return err;
	}
	reply_entry(msg, e);
	return 0;
}

static int set_tz(const dashio_rx_msg_t *msg, const dashio_tmr_msg_t *t)
{
	int err;

	if (t->argc > 1) {
		return -EINVAL;
	}
	err = set_zone((t->argc == 1) ? t->args[0] : "");
	if (err == 0) {
		reply(msg, "TZ\t%s", task_clock.tz_text);
	}
	return err;
}

static enum dashio_msg_result tmr_msg(dashio_rx_msg_t *msg)
{
	const char *sub = msg->control_id;
	const dashio_tmr_msg_t *t = &msg->control_data.tmr;
	int err;

	if (sub == NULL) {
		list(msg);
		return DASHIO_MSG_DONE;
	}
	if (strcmp(sub, "SET") == 0) {
		err = set(msg, t);
	} else if (strcmp(sub, "TZ") == 0) {
		err = set_tz(msg, t);
	} else if (t->argc != 1) {
		err = -EINVAL;
	} else if (strcmp(sub, "DEL") == 0) {
		err = delete_entry(t->args[0]);
		if (err == 0) {
			reply(msg, "DEL\t%s", t->args[0]);
		}
	} else if (strcmp(sub, "START") == 0 || strcmp(sub, "STOP") == 0) {
		err = start_stop(t->args[0], sub[3] == 'R', 0);
		err = (err == -EINVAL) ? -ENOENT : err; /* An alert can't start or stop */
		if (err == 0) {
			reply_entry(msg, dashio_task_clock_find(&task_clock, t->args[0]));
		}
	} else {
		err = -EINVAL;
	}
	if (err != 0) {
		LOG_WRN("TMR %s: %d", sub, err);
		reply_fail(msg, err);
	}
	reschedule();
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(tmr, DASHIO_CONTROL_TIMER, tmr_msg);
