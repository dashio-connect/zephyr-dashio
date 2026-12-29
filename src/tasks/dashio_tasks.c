/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Tasks (CONFIG_DASHIO_TASKS): the library's side of dashio_task_engine.c.
 *
 * - Triggers. The tx manager calls dashio_task_state_sent() when it sends a control's state, and
 *   the DCM calls dashio_task_app_message() after the app's handler. Each looks the control up in
 *   trigger_keys (a spinlock, never held while a task runs: a run's outputs send states, under the
 *   tx manager's pool_lock, which the hook is called under) and queues a run. Runs, CLK schedules
 *   and provisioning all happen on the DCM's work queue, so the task set needs no lock.
 * - A state sent by a task's output doesn't run a task: no task triggers another.
 * - Tasks between devices (CONFIG_DASHIO_TASK_REMOTE): a remote trigger has a slot in remote_slots
 *   (under key_lock too) with the other device's last state, which dashio_remote_state() keeps and
 *   a ctrl node reads. A run's outputs carry its hop count: send's in the command's tx meta, set's
 *   in the state's (dashio_task_tx_hops()), so the devices' tasks can't loop for ever.
 * - The clock (CONFIG_DASHIO_TASK_CLOCK): its entries and TMR messages are dashio_tasks_clock.c's,
 *   which runs the clock's task here when one is due, and takes the tmr output.
 * - Provisioning (DATA TSK, or dashio_tasks_load() from firmware, run on the DCM's queue too): an
 *   update compiles into the other of two sets, and is swapped in on its last good chunk. The JSON
 * is kept in settings in two banks, dashio_cfg/task/a|b/<n>, with dashio_cfg/task/active saying
 * which bank holds how many, written last.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/iterable_sections.h>
#include <strings.h>
#include <time.h>
#include <zephyr/sys/clock.h>

#include <dashio.h>
#include <dashio_conn.h>
#include <dashio_controls.h>
#include <dashio_data.h>
#include <dashio_internals.h>
#include <dashio_tasks.h>

#include "dashio_task_engine.h"
#include "dashio_tasks_priv.h"

LOG_MODULE_REGISTER(dashio_tasks, CONFIG_DASHIO_TASKS_LOG_LEVEL);

BUILD_ASSERT(DASHIO_TASK_ID_LEN == DASHIO_CONTROL_ID_LEN, "The engine's control ID length");
BUILD_ASSERT(DASHIO_TASK_DEV_LEN == DASHIO_REMOTE_DEVICE_ID_LEN, "The engine's device ID length");

#define TASK_KEY_FMT     "dashio_cfg/task/%c/%d"
#define TASK_ACTIVE_KEY  "dashio_cfg/task/active"
#define TASK_DATA_TYPE   "TSK"
#define CHUNK_TIMEOUT    K_SECONDS(10)
#define CHUNK_RETRIES    3

/* ================================ Types ================================ */

static const struct {
	dashio_controls_t control;
	uint8_t task;
} type_map[] = {
	{DASHIO_CONTROL_BUTTON, DASHIO_TASK_CTRL_BTTN},
	{DASHIO_CONTROL_SLIDER, DASHIO_TASK_CTRL_SLDR},
	{DASHIO_CONTROL_KNOB, DASHIO_TASK_CTRL_KNOB},
	{DASHIO_CONTROL_TEXT, DASHIO_TASK_CTRL_TEXT},
	{DASHIO_CONTROL_SELECTOR, DASHIO_TASK_CTRL_SLCTR},
	{DASHIO_CONTROL_COLOR, DASHIO_TASK_CTRL_CLR},
	{DASHIO_CONTROL_DIAL, DASHIO_TASK_CTRL_DIAL},
	{DASHIO_CONTROL_DIRECTION, DASHIO_TASK_CTRL_DIR},
	{DASHIO_CONTROL_BAR, DASHIO_TASK_CTRL_BAR},
	{DASHIO_CONTROL_KNOB_DIAL, DASHIO_TASK_CTRL_KBDL},
	{DASHIO_CONTROL_TEXT_CAPTION, DASHIO_TASK_CTRL_TXTC},
};

static uint8_t task_type(dashio_controls_t control)
{
	for (size_t i = 0; i < ARRAY_SIZE(type_map); i++) {
		if (type_map[i].control == control) {
			return type_map[i].task;
		}
	}
	return DASHIO_TASK_CTRL_NONE;
}

static dashio_controls_t control_type(uint8_t task)
{
	for (size_t i = 0; i < ARRAY_SIZE(type_map); i++) {
		if (type_map[i].task == task) {
			return type_map[i].control;
		}
	}
	return DASHIO_CONTROL_INVALID;
}

/* The read-back message a trigger type also has: SLDR's BAR, KNOB's KBDL, TEXT's TXTC */
static uint8_t second_type(uint8_t task)
{
	switch (task) {
	case DASHIO_TASK_CTRL_SLDR:
		return DASHIO_TASK_CTRL_BAR;
	case DASHIO_TASK_CTRL_KNOB:
		return DASHIO_TASK_CTRL_KBDL;
	case DASHIO_TASK_CTRL_TEXT:
		return DASHIO_TASK_CTRL_TXTC;
	default:
		return DASHIO_TASK_CTRL_NONE;
	}
}

/* ================================ The sets ================================ */

static DASHIO_PSRAM_BSS struct dashio_task_set sets[2];
static struct dashio_task_set *active = &sets[0];
#if CONFIG_DASHIO_TASK_RUNS > 0
/* What happened: the recent runs and each task's last, for REQUEST RUNS and TRACE */
static DASHIO_PSRAM_BSS struct dashio_task_record record;
#define RECORD (&record)
#else
#define RECORD NULL
#endif
static uint8_t active_bank; /* 0: settings bank 'a', 1: 'b' */
static uint8_t active_stored; /* How many tasks the active bank holds */

static struct dashio_task_set *staging(void)
{
	return (active == &sets[0]) ? &sets[1] : &sets[0];
}

/* A message type and control ID that runs a task, for the hooks */
struct trigger_key {
	uint64_t key; /* make_combined_key() */
	uint8_t msg_type;
	uint8_t from;
	char id[DASHIO_CONTROL_ID_LEN + 1];
};

static struct trigger_key trigger_keys[2 * CONFIG_DASHIO_TASK_MAX_TASKS];
static size_t trigger_key_count;
static struct k_spinlock key_lock;

#if IS_ENABLED(CONFIG_DASHIO_TASK_REMOTE)
/* Another device's control that a task triggers on, and its last state */
struct remote_slot {
	char dev[DASHIO_TASK_DEV_LEN + 1];
	uint8_t msg_type; /* The trigger's type; its read-back type finds it too */
	char id[DASHIO_CONTROL_ID_LEN + 1];
	char fields[CONFIG_DASHIO_TASK_MSG_LEN]; /* Tab separated, "" until it's sent one */
};

static DASHIO_PSRAM_BSS struct remote_slot remote_slots[CONFIG_DASHIO_TASK_MAX_TASKS];
static size_t remote_slot_count;

static struct remote_slot *remote_find(const char *dev, uint8_t msg_type, const char *id)
{
	for (size_t i = 0; i < remote_slot_count; i++) {
		struct remote_slot *r = &remote_slots[i];

		if ((r->msg_type == msg_type || second_type(r->msg_type) == msg_type) &&
		    strcmp(r->dev, dev) == 0 && strcmp(r->id, id) == 0) {
			return r;
		}
	}
	return NULL;
}

/*
 * The active set's remote triggers into remote_slots. Their states are cleared, as the tasks'
 * are: the connection asks for them again on DASHIO_APP_EVT_TASKS_LOADED.
 */
static void index_remote(void)
{
	K_SPINLOCK(&key_lock) {
		remote_slot_count = 0;
		for (int i = 0; i < active->task_count; i++) {
			const struct dashio_task_trigger *t = &active->tasks[i].trigger;
			struct remote_slot *r = &remote_slots[remote_slot_count];

			if (t->dev[0] == '\0') {
				continue;
			}
			strcpy(r->dev, t->dev);
			strcpy(r->id, t->id);
			r->msg_type = t->type;
			r->fields[0] = '\0';
			remote_slot_count++;
		}
	}
}
#endif

static void index_triggers(void)
{
	struct trigger_key keys[ARRAY_SIZE(trigger_keys)];
	size_t count = 0;

	for (int i = 0; i < active->task_count; i++) {
		const struct dashio_task_trigger *t = &active->tasks[i].trigger;
		uint8_t types[2] = {t->type, second_type(t->type)};

		if (t->type == DASHIO_TASK_CTRL_CLK || t->dev[0] != '\0') {
			continue;
		}
		for (int j = 0; j < 2 && types[j] != DASHIO_TASK_CTRL_NONE; j++) {
			struct trigger_key *k = &keys[count++];

			k->key = make_combined_key(control_type(types[j]),
						   fnv1a_hash(t->id, strlen(t->id)));
			k->msg_type = types[j];
			k->from = t->from;
			strcpy(k->id, t->id);
		}
	}
	K_SPINLOCK(&key_lock) {
		memcpy(trigger_keys, keys, count * sizeof(keys[0]));
		trigger_key_count = count;
	}
#if IS_ENABLED(CONFIG_DASHIO_TASK_REMOTE)
	index_remote();
#endif
}

static bool find_trigger(uint64_t key, uint8_t from, struct trigger_key *found)
{
	bool ok = false;

	K_SPINLOCK(&key_lock) {
		for (size_t i = 0; i < trigger_key_count; i++) {
			if (trigger_keys[i].key == key && (trigger_keys[i].from & from)) {
				*found = trigger_keys[i];
				ok = true;
				break;
			}
		}
	}
	return ok;
}

int dashio_task_count(void)
{
	return active->task_count;
}

/* ================================ Runs ================================ */

struct task_run {
	bool has_fields; /* An app's button press has none */
	uint8_t source;
	uint8_t msg_type;
	uint8_t hops;
	char id[DASHIO_CONTROL_ID_LEN + 1];
	char dev[DASHIO_TASK_DEV_LEN + 1]; /* A remote trigger's device; "" for the device's own */
	char fields[CONFIG_DASHIO_TASK_MSG_LEN]; /* Tab separated */
};

K_MSGQ_DEFINE(task_runs, sizeof(struct task_run), CONFIG_DASHIO_TASK_QUEUE_LEN, 4);

static void run_work_handler(struct k_work *work);
static K_WORK_DEFINE(run_work, run_work_handler);
static bool in_run; /* A task is running on the DCM's queue: its outputs trigger nothing */

static bool sent_by_task(void)
{
	return in_run && k_current_get() == k_work_queue_thread_get(&dashio_dcm_work_q);
}

/* Fields cut to fit, keeping whole ones: field 0, the value, is first */
static size_t fit_fields(const char *fields, size_t len, size_t size)
{
	if (len >= size) {
		len = size - 1;
		while (len > 0 && fields[len] != '\t') {
			len--;
		}
	}
	return len;
}

/* A run for the task triggered by msg_type and id (on dev, NULL: the device's own) */
static void queue_run(const char *dev, uint8_t msg_type, const char *id, uint8_t source,
		      uint8_t hops, const char *fields, size_t len, bool has_fields)
{
	struct task_run run = {
		.has_fields = has_fields, .source = source, .msg_type = msg_type, .hops = hops};

	strcpy(run.id, id);
	strcpy(run.dev, (dev != NULL) ? dev : "");
	len = fit_fields(fields, len, sizeof(run.fields));
	memcpy(run.fields, fields, len);
	run.fields[len] = '\0';
	if (k_msgq_put(&task_runs, &run, K_NO_WAIT) != 0) {
		LOG_WRN("Task for %s %s %s dropped: CONFIG_DASHIO_TASK_QUEUE_LEN runs waiting",
			run.dev, dashio_task_ctrl_name(run.msg_type), run.id);
		return;
	}
	dashio_work_submit(&run_work);
}

/* Where field n starts in \t<device ID>\t<type>\t<control ID>\t<field 0>...: len if it has none */
static size_t field_start(const char *message, size_t len, int field)
{
	size_t at = 0;

	for (int tabs = 0; at < len && tabs < 4 + field; at++) {
		tabs += (message[at] == '\t');
	}
	return at;
}

void dashio_task_state_sent(uint64_t key, const char *message, size_t len)
{
	struct trigger_key trigger;

	if (sent_by_task() || !find_trigger(key, DASHIO_TASK_FROM_DEVICE, &trigger)) {
		return;
	}
	size_t at = field_start(message, len, 0);
	size_t end = len;

	while (end > at && (message[end - 1] == '\n' || message[end - 1] == '\r')) {
		end--;
	}
	queue_run(NULL, trigger.msg_type, trigger.id, DASHIO_TASK_FROM_DEVICE, 0, &message[at],
		  end - at, true);
}

void dashio_task_app_message(const dashio_rx_msg_t *msg)
{
	struct trigger_key trigger;
	char fields[32] = "";
	const char *text = fields;

	if (task_type(msg->control_type) == DASHIO_TASK_CTRL_NONE ||
	    !find_trigger(make_combined_key(msg->control_type, msg->control_id_hash),
			  DASHIO_TASK_FROM_APP, &trigger)) {
		return;
	}
	switch (msg->control_type) {
	case DASHIO_CONTROL_SLIDER:
	case DASHIO_CONTROL_KNOB:
		snprintk(fields, sizeof(fields), "%.5g", (double)msg->control_data.rx_float_value);
		break;
	case DASHIO_CONTROL_SELECTOR:
		snprintk(fields, sizeof(fields), "%d", msg->control_data.rx_int_value);
		break;
	case DASHIO_CONTROL_TEXT:
	case DASHIO_CONTROL_COLOR:
	case DASHIO_CONTROL_BUTTON: /* A press has no text, ON or OFF from another device */
		text = (msg->control_data.text != NULL) ? msg->control_data.text : "";
		break;
	default:
		break;
	}
	uint8_t source = DASHIO_TASK_FROM_APP;
	uint8_t hops = 0;

	if (msg->remote) {
		/* A command from another device, which runs app tasks */
		source |= DASHIO_TASK_FROM_REMOTE;
		hops = msg->hops;
	}
	queue_run(NULL, trigger.msg_type, trigger.id, source, hops, text, strlen(text),
		  msg->control_type != DASHIO_CONTROL_BUTTON || msg->control_data.text != NULL);
}

static const struct dashio_task_io task_io;

static uint8_t out_hops; /* The hop count of what a task's output sends */

#if IS_ENABLED(CONFIG_DASHIO_TASK_REMOTE)
uint8_t dashio_task_tx_hops(void)
{
	return sent_by_task() ? out_hops : 0;
}
#endif

static void run_task(int index, const struct dashio_task_msg *msg)
{
	in_run = true;
	dashio_task_run(active, index, msg, &task_io, RECORD);
	in_run = false;
}

static void run_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	struct task_run run;

	while (k_msgq_get(&task_runs, &run, K_NO_WAIT) == 0) {
		int index =
			dashio_task_find(active, run.dev[0] ? run.dev : NULL, run.msg_type, run.id);

		if (index < 0) {
			continue; /* The tasks were replaced meanwhile */
		}
		struct dashio_task_msg msg = {
			.source = run.source, .type = run.msg_type, .hops = run.hops};
		char *field = run.fields;

		while (run.has_fields && msg.field_count < DASHIO_TASK_MAX_FIELDS) {
			msg.fields[msg.field_count++] = field;
			field = strchr(field, '\t');
			if (field == NULL) {
				break;
			}
			*field++ = '\0';
		}
		run_task(index, &msg);
	}
}

#if IS_ENABLED(CONFIG_DASHIO_TASK_CLOCK)
void dashio_tasks_run_clock(const char *id, const char *kind)
{
	int index = dashio_task_find(active, NULL, DASHIO_TASK_CTRL_CLK, "");
	struct dashio_task_msg msg = {.source = DASHIO_TASK_FROM_CLK,
				      .type = DASHIO_TASK_CTRL_CLK,
				      .field_count = 2,
				      .fields = {id, kind}};

	if (index >= 0) {
		run_task(index, &msg);
	}
}
#endif

/* ================================ CLK ================================ */

static struct k_work_delayable clk_works[CONFIG_DASHIO_TASK_MAX_TASKS];

static time_t utc_now(void)
{
	struct timespec now;

	return sys_clock_gettime(SYS_CLOCK_REALTIME, &now) == 0 ? now.tv_sec : 0;
}

/* Schedule a CLK task's next run; after_run: it has just run, so not again within a minute */
static void clk_schedule(int index, bool after_run)
{
	const struct dashio_task_trigger *t = &active->tasks[index].trigger;

	if (t->type != DASHIO_TASK_CTRL_CLK || t->id[0] == '\0') {
		return; /* Not a schedule: a control, or the clock's task */
	}
	if (t->every_s != 0) {
		dashio_work_reschedule(&clk_works[index], K_SECONDS(t->every_s));
	} else if (dashio_clock_valid()) {
		int64_t from = (int64_t)utc_now() + (after_run ? 60 : 0);
		int64_t wait = ((int64_t)t->at_s - from % 86400 + 86400) % 86400;

		dashio_work_reschedule(&clk_works[index], K_SECONDS(wait + (after_run ? 60 : 0)));
	} /* else: when the clock is set */
}

static void clk_work_handler(struct k_work *work)
{
	int index = k_work_delayable_from_work(work) - clk_works;

	if (index < active->task_count) {
		run_task(index, NULL);
		clk_schedule(index, true);
	}
}

static void clk_restart(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(clk_works); i++) {
		k_work_cancel_delayable(&clk_works[i]);
	}
	for (int i = 0; i < active->task_count; i++) {
		clk_schedule(i, false);
	}
}

static void tasks_event(const struct dashio_app_event_msg *evt)
{
	if (evt->event != DASHIO_APP_EVT_CLOCK_SET) {
		return;
	}
	for (int i = 0; i < active->task_count; i++) {
		if (active->tasks[i].trigger.at_s >= 0) {
			clk_schedule(i, false); /* A daily time, from the new clock */
		}
	}
}
DASHIO_EVENT_HANDLER_DEFINE(tasks, 5, tasks_event);

/* ================================ What tasks read and do ================================ */

/* Field n of a stored message, into buf */
static int message_field(const char *message, size_t len, int field, char *buf, size_t size)
{
	size_t at = field_start(message, len, field);

	if (at >= len) {
		return -ENOENT;
	}
	size_t end = at;

	while (end < len && message[end] != '\t' && message[end] != '\n') {
		end++;
	}
	size_t n = MIN(end - at, size - 1);

	memcpy(buf, &message[at], n);
	buf[n] = '\0';
	return (int)n;
}

static char state_copy[CONFIG_DASHIO_MAX_STATE_LENGTH];

#if IS_ENABLED(CONFIG_DASHIO_TASK_REMOTE)
/* Field n of a remote slot's state, into buf */
static int remote_field(const char *dev, uint8_t type, const char *id, int field, char *buf,
			size_t len)
{
	char fields[CONFIG_DASHIO_TASK_MSG_LEN];
	int err = -ENOENT;

	K_SPINLOCK(&key_lock) {
		const struct remote_slot *r = remote_find(dev, type, id);

		if (r != NULL && r->fields[0] != '\0') {
			strcpy(fields, r->fields);
			err = 0;
		}
	}
	if (err != 0) {
		return err;
	}
	const char *at = fields;

	for (int i = 0; i < field; i++) {
		at = strchr(at, '\t');
		if (at == NULL) {
			return -ENOENT;
		}
		at++;
	}
	size_t n = strcspn(at, "\t");

	n = MIN(n, len - 1);
	memcpy(buf, at, n);
	buf[n] = '\0';
	return (int)n;
}
#endif

static int io_ctrl(const char *dev, uint8_t type, const char *id, int field, char *buf, size_t len)
{
#if IS_ENABLED(CONFIG_DASHIO_TASK_REMOTE)
	if (dev != NULL) {
		return remote_field(dev, type, id, field, buf, len);
	}
#else
	ARG_UNUSED(dev); /* The engine refuses ctrl with dev */
#endif
	int n = dashio_state_read(control_type(type), id, state_copy, sizeof(state_copy));

	return (n < 0) ? n : message_field(state_copy, n, field, buf, len);
}

static bool io_now(int64_t *utc)
{
	*utc = utc_now();
	return dashio_clock_valid();
}

static int64_t io_uptime(void)
{
	return k_uptime_get();
}

static dashio_color_t color_of(int color)
{
	return (color >= 0 && color <= DASHIO_COLOR_SNOW) ? (dashio_color_t)color
							   : DASHIO_COLOR_WHITE;
}

static void io_alarm(const char *id, const char *title, const char *text)
{
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
	int err = dashio_send_alarm(id, title, text);

	if (err != 0) {
		LOG_WRN("Task alarm %s not sent: %d", id, err);
	}
#else
	ARG_UNUSED(title);
	ARG_UNUSED(text);
	LOG_WRN("Task alarm %s: alarms go through the Dash server, which this build hasn't", id);
#endif
}

static void io_log(const char *id, int color, const char *text)
{
	const char *lines[] = {text};
	int err = dashio_send_event_log(id, color_of(color), lines, 1);

	if (err != 0 && err != -ENOTCONN) {
		LOG_WRN("Task log %s not sent: %d", id, err);
	}
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
	char *stored[] = {(char *)text};

	(void)dashio_store_event_log(id, dashio_color_to_str(color_of(color)), stored, 1);
#endif
}

static void io_set(uint8_t type, const char *id, const struct dashio_task_value *v, uint8_t hops)
{
	float f = 0.0f;
	bool number = dashio_task_value_number(v, &f);
	int err = -EINVAL;

	out_hops = hops; /* For the state's tx meta: dashio_task_tx_hops() */

	switch (type) {
	case DASHIO_TASK_CTRL_BTTN: {
		bool on = number ? f != 0.0f : strcmp(v->text, "ON") == 0;

		err = dashio_send_button(id, on ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
		break;
	}
	case DASHIO_TASK_CTRL_TEXT: {
		char text[CONFIG_DASHIO_TASK_MAX_TEXT_LEN + 1];

		if (v->type == DASHIO_TASK_NUMBER) {
			snprintk(text, sizeof(text), "%.5g", (double)v->number);
		} else {
			snprintk(text, sizeof(text), "%s", v->text);
		}
		err = dashio_send_text_box(id, text, DASHIO_COLOR_WHITE);
		break;
	}
	case DASHIO_TASK_CTRL_SLDR:
		err = number ? dashio_send_single_bar(id, f) : -EINVAL;
		break;
	case DASHIO_TASK_CTRL_KNOB:
		err = number ? dashio_send_knob_dial(id, f) : -EINVAL;
		break;
	case DASHIO_TASK_CTRL_SLCTR:
		err = (number && f >= 0.0f && f <= 255.0f)
			      ? dashio_send_selector_position(id, (uint8_t)f)
			      : -EINVAL;
		break;
	case DASHIO_TASK_CTRL_DIAL:
		err = number ? dashio_send_dial(id, f) : -EINVAL;
		break;
	case DASHIO_TASK_CTRL_DIR:
		err = number ? dashio_send_direction(id, f) : -EINVAL;
		break;
	default:
		break;
	}
	if (err != 0) {
		LOG_WRN("Task set %s %s: %d", dashio_task_ctrl_name(type), id, err);
	}
}

static void io_store(const char *id, const char *line, const char *name, int color, char axis,
		     float value)
{
	int err = dashio_send_time_graph_line(id, line, name, color_of(color), axis, value);

	if (err != 0 && err != -ENOTCONN) {
		LOG_WRN("Task point %s %s not sent: %d", id, line, err);
	}
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
	(void)dashio_store_time_graph_float(id, line, value); /* If the firmware registered it */
#endif
}

static int io_call_find(const char *name)
{
	int index = 0;

	STRUCT_SECTION_FOREACH(dashio_task_call, call) {
		if (strcmp(call->name, name) == 0) {
			return index;
		}
		index++;
	}
	return -1;
}

static void io_call(int index, const struct dashio_task_value *args, size_t count)
{
	struct dashio_task_call *call;

	STRUCT_SECTION_GET(dashio_task_call, index, &call);
	call->fn(args, count);
}

#if IS_ENABLED(CONFIG_DASHIO_TASK_REMOTE)
/* The text of a command's value, as the app would send it; false if the type can't take it */
static bool command_value(uint8_t type, const struct dashio_task_value *v, char *buf, size_t size)
{
	float f = 0.0f;
	bool number = dashio_task_value_number(v, &f);

	switch (type) {
	case DASHIO_TASK_CTRL_BTTN:
		snprintk(buf, size, "%s",
			 (number ? f != 0.0f : strcmp(v->text, "ON") == 0) ? "ON" : "OFF");
		return true;
	case DASHIO_TASK_CTRL_SLDR:
	case DASHIO_TASK_CTRL_KNOB:
		snprintk(buf, size, "%.5g", (double)f);
		return number;
	case DASHIO_TASK_CTRL_SLCTR:
		snprintk(buf, size, "%d", (int)f);
		return number && f >= 0.0f && f <= 255.0f;
	case DASHIO_TASK_CTRL_TEXT:
		if (v->type == DASHIO_TASK_NUMBER) {
			snprintk(buf, size, "%.5g", (double)v->number);
		} else {
			snprintk(buf, size, "%s", v->text);
		}
		return true;
	case DASHIO_TASK_CTRL_CLR:
		snprintk(buf, size, "%s", (v->type == DASHIO_TASK_NUMBER) ? "" : v->text);
		return v->type != DASHIO_TASK_NUMBER;
	default:
		return false;
	}
}

static void io_send(const char *dev, uint8_t type, const char *id,
		    const struct dashio_task_value *v, uint8_t hops)
{
	char value[CONFIG_DASHIO_TASK_MAX_TEXT_LEN + 1] = "";
	char message[DASHIO_TASK_DEV_LEN + DASHIO_CONTROL_ID_LEN + sizeof(value) + 16];
	int err;

	if (v != NULL && !command_value(type, v, value, sizeof(value))) {
		err = -EINVAL;
	} else {
		int len = snprintk(message, sizeof(message), "\t%s\t%s\t%s%s%s\n", dev,
				   dashio_task_ctrl_name(type), id, (v != NULL) ? "\t" : "", value);

		err = (len < (int)sizeof(message)) ? dashio_send_remote_command(message, len, hops)
						   : -EMSGSIZE;
	}
	if (err != 0) {
		LOG_WRN("Task send %s %s %s: %d", dev, dashio_task_ctrl_name(type), id, err);
	}
}

static const char *io_device_id(void)
{
	return dashio_device_id();
}

static uint8_t remote_type(const char *name, size_t len)
{
	for (uint8_t t = 1; t < DASHIO_TASK_CTRL_COUNT; t++) {
		const char *n = dashio_task_ctrl_name(t);

		if (strlen(n) == len && strncmp(n, name, len) == 0) {
			return t;
		}
	}
	return DASHIO_TASK_CTRL_NONE;
}

int dashio_remote_state(const char *message, size_t len, uint8_t hops)
{
	/* \t<device ID>\t<type>\t<control ID>\t<fields>\n */
	const char *part[4];
	size_t part_len[3];
	size_t at = 0;

	while (len > 0 && (message[len - 1] == '\n' || message[len - 1] == '\r')) {
		len--;
	}
	for (int i = 0; i < 4; i++) {
		if (at >= len || message[at] != '\t') {
			return -EINVAL;
		}
		part[i] = &message[++at];
		while (at < len && message[at] != '\t') {
			at++;
		}
		if (i < 3) {
			part_len[i] = &message[at] - part[i];
		}
	}
	if (part_len[0] == 0 || part_len[0] > DASHIO_TASK_DEV_LEN || part_len[2] == 0 ||
	    part_len[2] > DASHIO_CONTROL_ID_LEN) {
		return -EINVAL;
	}
	uint8_t type = remote_type(part[1], part_len[1]);
	char dev[DASHIO_TASK_DEV_LEN + 1];
	char id[DASHIO_CONTROL_ID_LEN + 1];
	const char *fields = part[3];
	size_t fields_len = fit_fields(fields, &message[len] - fields, CONFIG_DASHIO_TASK_MSG_LEN);
	bool found = false;
	bool changed = false;

	memcpy(dev, part[0], part_len[0]);
	dev[part_len[0]] = '\0';
	memcpy(id, part[2], part_len[2]);
	id[part_len[2]] = '\0';
	K_SPINLOCK(&key_lock) {
		struct remote_slot *r = remote_find(dev, type, id);

		if (r != NULL) {
			found = true;
			changed = strlen(r->fields) != fields_len ||
				  strncmp(r->fields, fields, fields_len) != 0;
			memcpy(r->fields, fields, fields_len);
			r->fields[fields_len] = '\0';
		}
	}
	if (!found) {
		return -ENOENT;
	}
	if (changed && hops < DASHIO_TASK_MAX_HOPS) {
		queue_run(dev, type, id, DASHIO_TASK_FROM_REMOTE, hops, fields, fields_len, true);
	}
	return 0;
}

size_t dashio_remote_wanted(struct dashio_remote_ctrl *out, size_t max)
{
	size_t count = 0;

	K_SPINLOCK(&key_lock) {
		for (size_t i = 0; i < remote_slot_count; i++) {
			const struct remote_slot *r = &remote_slots[i];

			if (count < max) {
				strcpy(out[count].device_id, r->dev);
				out[count].control_type = control_type(r->msg_type);
				strcpy(out[count].control_id, r->id);
			}
			count++;
		}
	}
	return count;
}
#endif

static const struct dashio_task_io task_io = {
	.ctrl = io_ctrl,
	.now = io_now,
	.uptime_ms = io_uptime,
	.alarm = io_alarm,
	.log = io_log,
	.set = io_set,
	.store = io_store,
	.call_find = io_call_find,
	.call = io_call,
#if IS_ENABLED(CONFIG_DASHIO_TASK_REMOTE)
	.send = io_send,
	.device_id = io_device_id,
#endif
#if IS_ENABLED(CONFIG_DASHIO_TASK_CLOCK)
	.timer = dashio_tasks_clock_timer,
	.local_offset = dashio_tasks_clock_offset,
#endif
};

/* ================================ Settings ================================ */

struct task_active {
	uint8_t version;
	uint8_t bank;
	uint8_t count;
};

static DASHIO_PSRAM_BSS char json_buf[CONFIG_DASHIO_TASK_JSON_SIZE + 1];
static bool tasks_ready; /* dashio_tasks_init() has run: dashio_tasks_load() can */

static void task_key(char *key, size_t size, uint8_t bank, int n)
{
	snprintk(key, size, TASK_KEY_FMT, bank ? 'b' : 'a', n);
}

/* A stored task's JSON into json_buf: its length, or negative */
static int load_json(uint8_t bank, int n)
{
	char key[32];

	task_key(key, sizeof(key), bank, n);
	ssize_t len = settings_load_one(key, json_buf, sizeof(json_buf) - 1);

	if (len < 0) {
		return (int)len;
	}
	json_buf[len] = '\0';
	return (int)len;
}

static void delete_bank(uint8_t bank, int from, int to)
{
	char key[32];

	for (int n = from; n <= to; n++) {
		task_key(key, sizeof(key), bank, n);
		(void)settings_delete(key);
	}
}

void dashio_tasks_init(void)
{
	struct task_active stored;

	for (size_t i = 0; i < ARRAY_SIZE(clk_works); i++) {
		k_work_init_delayable(&clk_works[i], clk_work_handler);
	}
	dashio_task_set_clear(active);
#if CONFIG_DASHIO_TASK_RUNS > 0
	dashio_task_record_clear(&record);
#endif
#if IS_ENABLED(CONFIG_DASHIO_TASK_CLOCK)
	dashio_tasks_clock_init();
#endif
	if (settings_load_one(TASK_ACTIVE_KEY, &stored, sizeof(stored)) == sizeof(stored) &&
	    stored.version == 1) {
		active_bank = stored.bank ? 1 : 0;
		active_stored = MIN(stored.count, CONFIG_DASHIO_TASK_MAX_TASKS);
	}
	for (int n = 1; n <= active_stored; n++) {
		int len = load_json(active_bank, n);
		int err = (len < 0) ? len : dashio_task_add(active, json_buf, len, &task_io);

		if (err != 0) {
			/* E.g. a call this firmware no longer has */
			LOG_ERR("Stored task %d not loaded: %d", n, err);
		}
	}
	int err = dashio_task_set_check(active);

	if (err != 0) {
		LOG_ERR("Stored tasks read a remote control they don't trigger on: %d", err);
	}
	LOG_INF("%d tasks", active->task_count);
	index_triggers();
	clk_restart();
	dashio_app_event(DASHIO_APP_EVT_TASKS_LOADED, NULL, 0);
	tasks_ready = true;
}

/* ================================ Provisioning: DATA TSK ================================ */

static struct {
	bool receiving;
	uint8_t expected; /* The chunk wanted next, from 1 */
	uint8_t total;
	uint8_t retries;
	dashio_connection_t from;
} xfer;

static void xfer_timeout(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(xfer_timer, xfer_timeout);

static DASHIO_PSRAM_BSS char reply[CONFIG_DASHIO_TASK_JSON_SIZE + 160];

static void send_reply(const dashio_connection_t *to, const char *type, const char *json,
		       const char *data)
{
	int err = dashio_send_data_msg(to, TASK_DATA_TYPE, type, json, data);

	if (err != 0) {
		LOG_WRN("DATA TSK %s not sent: %d", type, err);
	}
}

static void send_err(const dashio_connection_t *to, int code)
{
	char text[12];

	snprintk(text, sizeof(text), "%d", code);
	send_reply(to, "ERR", text, NULL);
}

static void xfer_end(void)
{
	if (xfer.receiving) {
		xfer.receiving = false;
		k_work_cancel_delayable(&xfer_timer);
		delete_bank(!active_bank, 1, xfer.expected - 1); /* What came of it */
	}
}

static void xfer_timeout(struct k_work *work)
{
	ARG_UNUSED(work);
	LOG_WRN("Task update stopped: no chunk %d in 10 s", xfer.expected);
	xfer_end();
}

/* The staged set becomes the tasks: count of them, in the bank that isn't active */
static int commit(int count)
{
	uint8_t bank = !active_bank;
	struct task_active stored = {.version = 1, .bank = bank, .count = (uint8_t)count};
	int err = settings_save_one(TASK_ACTIVE_KEY, &stored, sizeof(stored));

	if (err != 0) {
		return err;
	}
	delete_bank(active_bank, 1, active_stored);
	delete_bank(bank, count + 1, CONFIG_DASHIO_TASK_MAX_TASKS); /* Left from before */
	active = staging();
#if CONFIG_DASHIO_TASK_RUNS > 0
	dashio_task_record_clear(&record); /* A task's index may now be another's */
#endif
	active_bank = bank;
	active_stored = (uint8_t)count;
	k_msgq_purge(&task_runs);
	index_triggers();
	clk_restart();
	LOG_INF("%d tasks loaded", active->task_count);
	dashio_app_event(DASHIO_APP_EVT_TASKS_LOADED, NULL, 0);
	return 0;
}

struct tsk_request {
	const char *appID;
	const char *action;
	const char *devType;
	int32_t numChunks;
	int32_t task; /* TRACE's */
};

static const struct json_obj_descr tsk_request_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct tsk_request, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tsk_request, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tsk_request, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tsk_request, numChunks, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct tsk_request, task, JSON_TOK_NUMBER),
};

struct tsk_chunk {
	const char *appID;
	const char *assetID;
	const char *hash;
	int32_t chunkNum;
};

static const struct json_obj_descr tsk_chunk_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct tsk_chunk, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tsk_chunk, assetID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tsk_chunk, hash, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tsk_chunk, chunkNum, JSON_TOK_NUMBER),
};

/* A DATA TSK message's JSON, copied into buf (parsing writes into it), into val */
static bool parse_json(const dashio_rx_msg_t *msg, char *buf, size_t size,
		       const struct json_obj_descr *descr, size_t descr_len, void *val)
{
	const char *src = msg->control_data.dashio_data.json_str;

	snprintk(buf, size, "%s", (src != NULL) ? src : "");
	return json_obj_parse(buf, strlen(buf), descr, descr_len, val) >= 0;
}

#define PARSE_JSON(msg, buf, descr, val)                                                           \
	parse_json(msg, buf, sizeof(buf), descr, ARRAY_SIZE(descr), val)

/* A task's FNV-1a hash, as the Data Updater sends it: 16 hex digits */
static void format_hash(char hash[17], const char *json, size_t len)
{
	uint64_t h = fnv1a_hash(json, len);

	snprintk(hash, 17, "%08x%08x", (uint32_t)(h >> 32), (uint32_t)h);
}

/* REQUEST INFO's reply: the device's limits, ops and calls */
static void send_info(const dashio_connection_t *to)
{
	size_t len = snprintk(reply, sizeof(reply),
			      "{\"action\":\"INFO\",\"chunkSize\":%d,\"maxTasks\":%d,"
			      "\"maxNodes\":%d,\"maxTaskNodes\":%d,\"maxText\":%d,"
			      "\"maxInputs\":%d,\"ops\":[",
			      CONFIG_DASHIO_TASK_JSON_SIZE, CONFIG_DASHIO_TASK_MAX_TASKS,
			      CONFIG_DASHIO_TASK_MAX_NODES, CONFIG_DASHIO_TASK_MAX_TASK_NODES,
			      CONFIG_DASHIO_TASK_MAX_TEXT_LEN, DASHIO_TASK_MAX_INPUTS);

	for (int i = 0; dashio_task_op_name(i) != NULL && len < sizeof(reply); i++) {
		if ((!IS_ENABLED(CONFIG_DASHIO_TASK_REMOTE) &&
		     strcmp(dashio_task_op_name(i), "send") == 0) ||
		    (!IS_ENABLED(CONFIG_DASHIO_TASK_CLOCK) &&
		     strcmp(dashio_task_op_name(i), "tmr") == 0)) {
			continue; /* Refused with 508, 509 */
		}
		len += snprintk(&reply[len], sizeof(reply) - len, "%s\"%s\"", i ? "," : "",
				dashio_task_op_name(i));
	}
	if (len < sizeof(reply)) {
		len += snprintk(&reply[len], sizeof(reply) - len, "],\"calls\":[");
	}
	int i = 0;

	STRUCT_SECTION_FOREACH(dashio_task_call, call) {
		if (len < sizeof(reply)) {
			len += snprintk(&reply[len], sizeof(reply) - len, "%s\"%s\"", i++ ? "," : "",
					call->name);
		}
	}
	if (len < sizeof(reply)) {
		bool remote = IS_ENABLED(CONFIG_DASHIO_TASK_REMOTE);
		bool clock = IS_ENABLED(CONFIG_DASHIO_TASK_CLOCK);

		len += snprintk(&reply[len], sizeof(reply) - len, "],\"types\":[%s%s%s]",
				remote ? "\"REMOTE\"" : "", (remote && clock) ? "," : "",
				clock ? "\"CLOCK\"" : "");
	}
#if IS_ENABLED(CONFIG_DASHIO_TASK_CLOCK)
	if (len < sizeof(reply)) {
		len += snprintk(&reply[len], sizeof(reply) - len, ",\"maxClock\":%d",
				CONFIG_DASHIO_TASK_CLOCK_ENTRIES);
	}
#endif
#if CONFIG_DASHIO_TASK_RUNS > 0
	if (len < sizeof(reply)) {
		len += snprintk(&reply[len], sizeof(reply) - len,
				",\"maxRuns\":%d,\"maxTraceText\":%d", CONFIG_DASHIO_TASK_RUNS,
				CONFIG_DASHIO_TASK_TRACE_TEXT);
	}
#endif
	if (len < sizeof(reply)) {
		len += snprintk(&reply[len], sizeof(reply) - len, "}");
	}
	if (len >= sizeof(reply)) {
		LOG_ERR("REQUEST INFO doesn't fit: too many calls?");
		send_err(to, DASHIO_DATA_MEM_OVERFLOW_ERROR);
		return;
	}
	send_reply(to, "REQUEST", reply, NULL);
}

#if CONFIG_DASHIO_TASK_RUNS > 0
/* REQUEST RUNS and TRACE: what happened */
static void send_record(const dashio_connection_t *to, const struct tsk_request *req)
{
	int len;

	if (strcmp(req->action, "RUNS") == 0) {
		int64_t utc;

		len = dashio_task_runs_json(&record, k_uptime_get(), io_now(&utc) ? utc : -1, reply,
					    sizeof(reply));
	} else {
		len = dashio_task_trace_json(active, &record, (int)req->task, reply, sizeof(reply));
		if (len == -EINVAL) {
			send_err(to, DASHIO_TASK_ERR_JSON); /* No such task */
			return;
		}
	}
	if (len < 0) {
		send_err(to, DASHIO_DATA_MEM_OVERFLOW_ERROR);
		return;
	}
	send_reply(to, "REQUEST", reply, NULL);
}
#endif

static void handle_request(const dashio_rx_msg_t *msg)
{
	const dashio_connection_t *from = &msg->dashio_from_connection;
	char json[160];
	struct tsk_request req = {.numChunks = INT32_MIN, .task = -1};

	if (!PARSE_JSON(msg, json, tsk_request_descr, &req) || req.action == NULL) {
		send_err(from, DASHIO_JSON_PARSE_ERROR);
		return;
	}
	if (req.devType != NULL && strcmp(req.devType, dashio_device.device_type) != 0) {
		send_err(from, DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR);
		return;
	}
#if CONFIG_DASHIO_TASK_RUNS > 0
	if (strcmp(req.action, "RUNS") == 0 || strcmp(req.action, "TRACE") == 0) {
		send_record(from, &req);
		return;
	}
#endif
	if (strcmp(req.action, "INFO") == 0) {
		send_info(from);
		return;
	}
	if (strcmp(req.action, "UPD") != 0) {
		LOG_WRN("TSK REQUEST action %s unknown", req.action);
		dashio_data_not_supported(from, "TSK", DASHIO_DATA_MSG_REQUEST);
		return;
	}
	if (req.numChunks == INT32_MIN || req.numChunks < 0) {
		send_err(from, DASHIO_DATA_NO_CHUNKS_ERROR);
		return;
	}
	if (req.numChunks > CONFIG_DASHIO_TASK_MAX_TASKS) {
		send_err(from, DASHIO_TASK_ERR_LIMITS);
		return;
	}
	xfer_end(); /* A new request replaces one under way */
	dashio_task_set_clear(staging());
	if (req.numChunks == 0) {
		/* Remove every task */
		int err = commit(0);

		if (err != 0) {
			send_err(from, DASHIO_NVS_STORE_ERROR);
		} else {
			send_reply(from, "STATUS", "SUCCESS", NULL);
		}
		return;
	}
	xfer.receiving = true;
	xfer.expected = 1;
	xfer.total = (uint8_t)req.numChunks;
	xfer.retries = 0;
	xfer.from = *from;
	dashio_work_reschedule(&xfer_timer, CHUNK_TIMEOUT);
	snprintk(reply, sizeof(reply), "{\"action\":\"UPD\",\"chunkSize\":%d}",
		 CONFIG_DASHIO_TASK_JSON_SIZE);
	send_reply(from, "REQUEST", reply, NULL);
}

static void ask_chunk(const dashio_connection_t *to, int chunk)
{
	char json[24];

	snprintk(json, sizeof(json), "{\"chunkNum\":%d}", chunk);
	send_reply(to, "UPDATE", json, NULL);
}

static void handle_update(const dashio_rx_msg_t *msg)
{
	const dashio_connection_t *from = &msg->dashio_from_connection;
	const dashio_data_msg_t *data = &msg->control_data.dashio_data;
	char json[160];
	struct tsk_chunk chunk = {.chunkNum = INT32_MIN};

	/* One transfer at a time: from the connection that asked for it */
	if (!xfer.receiving || from->connection != xfer.from.connection) {
		send_err(from, DASHIO_DATA_NOT_RECEIVING_ERROR);
		return;
	}
	if (!PARSE_JSON(msg, json, tsk_chunk_descr, &chunk) || chunk.chunkNum != xfer.expected) {
		send_err(from, DASHIO_DATA_CHUNK_ORDER_ERROR);
		xfer_end();
		return;
	}
	if (data->payload == NULL) {
		/* Longer than CONFIG_DASHIO_TASK_JSON_SIZE, or no task in it */
		send_err(from, data->payload_len > 0 ? DASHIO_TASK_ERR_LIMITS
						     : DASHIO_DATA_MESSAGE_ERROR);
		xfer_end();
		return;
	}
	const char *task_json = (const char *)data->payload;
	size_t len = data->payload_len;
	char hash[17];

	format_hash(hash, task_json, len);
	if (chunk.hash != NULL && strcasecmp(chunk.hash, hash) != 0) {
		if (++xfer.retries > CHUNK_RETRIES) {
			send_err(from, DASHIO_DATA_MESSAGE_ERROR);
			xfer_end();
		} else {
			ask_chunk(from, xfer.expected); /* Again */
			dashio_work_reschedule(&xfer_timer, CHUNK_TIMEOUT);
		}
		return;
	}
	xfer.retries = 0;

	/* Compiling changes the text: compile a copy, store the original */
	memcpy(json_buf, task_json, len);
	json_buf[len] = '\0';
	int err = dashio_task_add(staging(), json_buf, len, &task_io);

	if (err != 0) {
		LOG_WRN("Task %d refused: %d", xfer.expected, err);
		send_err(from, err);
		xfer_end();
		return;
	}
	char key[32];

	task_key(key, sizeof(key), !active_bank, xfer.expected);
	if (settings_save_one(key, task_json, len) != 0) {
		send_err(from, DASHIO_NVS_STORE_ERROR);
		xfer_end();
		return;
	}
	if (xfer.expected < xfer.total) {
		xfer.expected++;
		dashio_work_reschedule(&xfer_timer, CHUNK_TIMEOUT);
		ask_chunk(from, xfer.expected);
		return;
	}
	xfer.receiving = false;
	k_work_cancel_delayable(&xfer_timer);
	err = dashio_task_set_check(staging());
	if (err != 0) {
		LOG_WRN("Tasks refused: %d", err);
		delete_bank(!active_bank, 1, xfer.total);
		send_err(from, err);
		return;
	}
	if (commit(xfer.total) != 0) {
		delete_bank(!active_bank, 1, xfer.total);
		send_err(from, DASHIO_NVS_STORE_ERROR);
		return;
	}
	send_reply(from, "STATUS", "SUCCESS", NULL);
}

static void handle_get(const dashio_rx_msg_t *msg)
{
	const dashio_connection_t *from = &msg->dashio_from_connection;
	char json[160];
	struct tsk_chunk chunk = {.chunkNum = INT32_MIN};

	if (!PARSE_JSON(msg, json, tsk_chunk_descr, &chunk) || chunk.chunkNum == INT32_MIN) {
		send_err(from, DASHIO_JSON_PARSE_ERROR);
		return;
	}
	if (active_stored == 0) {
		snprintk(reply, sizeof(reply),
			 "{\"chunkNum\":%d,\"numChunks\":0,\"assetID\":\"" TASK_DATA_TYPE "\"}",
			 chunk.chunkNum);
		send_reply(from, "GET", reply, NULL);
		return;
	}
	if (chunk.chunkNum < 1 || chunk.chunkNum > active_stored) {
		send_err(from, DASHIO_DATA_CHUNK_ORDER_ERROR);
		return;
	}
	int len = load_json(active_bank, chunk.chunkNum);

	if (len < 0) {
		send_err(from, DASHIO_NVS_OPEN_ERROR);
		return;
	}
	char hash[17];

	format_hash(hash, json_buf, len);
	snprintk(reply, sizeof(reply),
		 "{\"chunkNum\":%d,\"numChunks\":%d,\"assetID\":\"" TASK_DATA_TYPE
		 "\",\"hash\":\"%s\"}",
		 chunk.chunkNum, active_stored, hash);
	send_reply(from, "GET", reply, json_buf);
}

/* ================================ Provisioning: from firmware ================================ */

/* As an upload from the app, all at once, on the DCM's queue: 0, or negative with *code set */
static int load_tasks(const char *const *tasks, size_t count, int *code)
{
	int err = 0;
	size_t n;

	xfer_end(); /* As a new upload, it replaces one under way */
	dashio_task_set_clear(staging());
	if (count > CONFIG_DASHIO_TASK_MAX_TASKS) {
		*code = DASHIO_TASK_ERR_LIMITS;
		return -E2BIG;
	}
	for (n = 0; n < count && err == 0; n++) {
		size_t len = (tasks[n] != NULL) ? strlen(tasks[n]) : 0;
		char key[32];

		if (len == 0 || len > CONFIG_DASHIO_TASK_JSON_SIZE) {
			*code = (len == 0) ? DASHIO_TASK_ERR_JSON : DASHIO_TASK_ERR_LIMITS;
			err = (len == 0) ? -EINVAL : -E2BIG;
			break;
		}
		memcpy(json_buf, tasks[n], len); /* Compiling changes the text */
		json_buf[len] = '\0';
		*code = dashio_task_add(staging(), json_buf, len, &task_io);
		if (*code != 0) {
			LOG_WRN("Task %zu refused: %d", n + 1, *code);
			err = (*code == DASHIO_TASK_ERR_LIMITS) ? -E2BIG : -EINVAL;
			break;
		}
		task_key(key, sizeof(key), !active_bank, (int)n + 1);
		err = settings_save_one(key, tasks[n], len);
		if (err != 0) {
			*code = DASHIO_NVS_STORE_ERROR;
		}
	}
	if (err == 0) {
		*code = dashio_task_set_check(staging());
		err = (*code != 0) ? -EINVAL : commit((int)count);
		if (*code == 0 && err != 0) {
			*code = DASHIO_NVS_STORE_ERROR;
		}
	}
	if (err != 0) {
		delete_bank(!active_bank, 1, (int)MIN(n + 1, count)); /* What came of it */
	}
	return err;
}

static struct {
	struct k_work work;
	struct k_sem done;
	const char *const *tasks;
	size_t count;
	int code;
	int err;
} load_req;
static K_MUTEX_DEFINE(load_lock); /* One caller at a time */

static void load_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	load_req.err = load_tasks(load_req.tasks, load_req.count, &load_req.code);
	k_sem_give(&load_req.done);
}

int dashio_tasks_load(const char *const *tasks, size_t count, int *err_code)
{
	int code = 0;
	int err;

	if (!tasks_ready || (count > 0 && tasks == NULL)) {
		return tasks_ready ? -EINVAL : -EAGAIN;
	}
	if (k_current_get() == k_work_queue_thread_get(&dashio_dcm_work_q)) {
		err = load_tasks(tasks, count, &code); /* E.g. a control's handler */
	} else {
		k_mutex_lock(&load_lock, K_FOREVER);
		k_work_init(&load_req.work, load_work_handler);
		k_sem_init(&load_req.done, 0, 1);
		load_req.tasks = tasks;
		load_req.count = count;
		(void)dashio_work_submit(&load_req.work);
		k_sem_take(&load_req.done, K_FOREVER);
		err = load_req.err;
		code = load_req.code;
		k_mutex_unlock(&load_lock);
	}
	if (err_code != NULL) {
		*err_code = code;
	}
	return err;
}

void dashio_task_data_message(const dashio_rx_msg_t *msg)
{
	switch (msg->control_data.dashio_data.data_message_type) {
	case DASHIO_DATA_MSG_REQUEST:
		handle_request(msg);
		break;
	case DASHIO_DATA_MSG_UPDATE:
		handle_update(msg);
		break;
	case DASHIO_DATA_MSG_GET:
		handle_get(msg);
		break;
	case DASHIO_DATA_MSG_CANCEL:
		LOG_INF("Task update cancelled");
		xfer_end();
		break;
	default:
		send_err(&msg->dashio_from_connection, DASHIO_DATA_MESSAGE_ERROR);
		break;
	}
}
