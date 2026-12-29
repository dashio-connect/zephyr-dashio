/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * The task engine on the host (run.sh): compiling, refusals, each op, and the spec's examples.
 * Outputs are recorded as lines of text in `out`. Then the clock (dashio_task_clock.c): its
 * entries, and time zones against the host's own libc.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <time.h>

#include "dashio_task_clock.h"
#include "dashio_task_engine.h"

static int failures;
static int checks;

#define CHECK(cond, ...)                                                                           \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			printf("FAIL %s:%d: ", __FILE__, __LINE__);                                \
			printf(__VA_ARGS__);                                                       \
			printf("\n");                                                              \
		}                                                                                  \
	} while (0)

/* ---------------- A fake device ---------------- */

static char out[4096];
static int64_t uptime_now;
static int64_t utc_now = -1;
static char ctrl_state[64] = "";

static void record(const char *fmt, ...)
{
	va_list ap;
	size_t len = strlen(out);

	va_start(ap, fmt);
	vsnprintf(&out[len], sizeof(out) - len, fmt, ap);
	va_end(ap);
	strncat(out, "\n", sizeof(out) - strlen(out) - 1);
}

static char remote_state[64] = ""; /* Another device's control, for ctrl with dev */

static int io_ctrl(const char *dev, uint8_t type, const char *id, int field, char *buf, size_t len)
{
	const char *state = (dev != NULL) ? remote_state : ctrl_state;

	if (state[0] == '\0') {
		return -1;
	}
	return snprintf(buf, len, "%s", state);
}

static bool io_now(int64_t *utc)
{
	*utc = utc_now;
	return utc_now >= 0;
}

static int64_t io_uptime(void)
{
	return uptime_now;
}

static void io_alarm(const char *id, const char *title, const char *text)
{
	record("alarm %s [%s] %s", id, title, text);
}

static void io_log(const char *id, int color, const char *text)
{
	record("log %s %d %s", id, color, text);
}

static bool show_hops; /* Record the outputs' hop counts too */

static void io_set(uint8_t type, const char *id, const struct dashio_task_value *v, uint8_t hops)
{
	char h[8] = "";

	if (show_hops) {
		snprintf(h, sizeof(h), " h%u", hops);
	}
	if (v->type == DASHIO_TASK_NUMBER) {
		record("set %s %s %g%s", dashio_task_ctrl_name(type), id, (double)v->number, h);
	} else {
		record("set %s %s '%s'%s", dashio_task_ctrl_name(type), id, v->text, h);
	}
}

static void io_send(const char *dev, uint8_t type, const char *id,
		    const struct dashio_task_value *v, uint8_t hops)
{
	if (v == NULL) {
		record("send %s %s %s press h%u", dev, dashio_task_ctrl_name(type), id, hops);
	} else if (v->type == DASHIO_TASK_NUMBER) {
		record("send %s %s %s %g h%u", dev, dashio_task_ctrl_name(type), id,
		       (double)v->number, hops);
	} else {
		record("send %s %s %s '%s' h%u", dev, dashio_task_ctrl_name(type), id, v->text,
		       hops);
	}
}

static const char *io_device_id(void)
{
	return "SELF";
}

static void io_store(const char *id, const char *line, const char *name, int color, char axis,
		     float v)
{
	record("store %s %s %s %d %c %g", id, line, name, color, axis, (double)v);
}

static const char *const calls[] = {"pump_on", "beep"};

static int io_call_find(const char *name)
{
	for (int i = 0; i < 2; i++) {
		if (strcmp(name, calls[i]) == 0) {
			return i;
		}
	}
	return -1;
}

static void io_call(int index, const struct dashio_task_value *args, size_t count)
{
	char line[128];
	int len = snprintf(line, sizeof(line), "call %s", calls[index]);

	for (size_t i = 0; i < count; i++) {
		len += (args[i].type == DASHIO_TASK_NUMBER)
			       ? snprintf(&line[len], sizeof(line) - len, " %g", (double)args[i].number)
			       : snprintf(&line[len], sizeof(line) - len, " '%s'", args[i].text);
	}
	record("%s", line);
}

static void io_timer(const char *id, bool start, uint32_t secs)
{
	record("tmr %s %s %u", start ? "start" : "stop", id, secs);
}

static struct dashio_task_clock_tz io_zone; /* The clock's zone for the time node's local */

static int32_t io_local_offset(int64_t utc)
{
	return dashio_task_clock_tz_offset(&io_zone, utc);
}

static const struct dashio_task_io io = {
	.timer = io_timer,
	.local_offset = io_local_offset,
	.ctrl = io_ctrl,
	.now = io_now,
	.uptime_ms = io_uptime,
	.alarm = io_alarm,
	.log = io_log,
	.set = io_set,
	.store = io_store,
	.call_find = io_call_find,
	.call = io_call,
	.send = io_send,
	.device_id = io_device_id,
};

/* A device without tasks between devices */
static const struct dashio_task_io io_local = {
	.ctrl = io_ctrl,
	.set = io_set,
	.call_find = io_call_find,
	.call = io_call,
};

static struct dashio_task_set set;
static struct dashio_task_record rec; /* Every run's, for RUNS and TRACE */

static int add(const char *json)
{
	char buf[4096];

	snprintf(buf, sizeof(buf), "%s", json);
	return dashio_task_add(&set, buf, strlen(buf), &io);
}

static void reset(void)
{
	dashio_task_set_clear(&set);
	dashio_task_record_clear(&rec);
	out[0] = '\0';
	uptime_now = 0;
	utc_now = -1;
	ctrl_state[0] = '\0';
	remote_state[0] = '\0';
	show_hops = false;
}

/* Run the task for a message from dev (NULL: the device's own control): fields separated by '|' */
static void msg_hops(const char *dev, const char *type, const char *id, uint8_t source,
		     const char *fields, uint8_t hops)
{
	static char copy[256];
	struct dashio_task_msg m = {
		.source = source, .type = (uint8_t)dashio_task_ctrl_parse(type), .hops = hops};
	int index = dashio_task_find(&set, dev, m.type, id);

	snprintf(copy, sizeof(copy), "%s", fields);
	for (char *f = copy; fields[0] != '\0' && m.field_count < DASHIO_TASK_MAX_FIELDS;) {
		m.fields[m.field_count++] = f;
		f = strchr(f, '|');
		if (f == NULL) {
			break;
		}
		*f++ = '\0';
	}
	if (index >= 0) {
		const struct dashio_task_trigger *t = &set.tasks[index].trigger;

		if (t->from & source) {
			dashio_task_run(&set, index, &m, &io, &rec);
		}
	}
}

static void msg(const char *type, const char *id, uint8_t source, const char *fields)
{
	msg_hops(NULL, type, id, source, fields, 0);
}

static void clk(const char *id)
{
	dashio_task_run(&set, dashio_task_find(&set, NULL, DASHIO_TASK_CTRL_CLK, id), NULL, &io,
			&rec);
}

/* The clock's task, for an entry that's due */
static void clock_due(const char *entry, const char *kind)
{
	struct dashio_task_msg m = {.source = DASHIO_TASK_FROM_CLK,
				    .type = DASHIO_TASK_CTRL_CLK,
				    .field_count = 2,
				    .fields = {entry, kind}};

	dashio_task_run(&set, dashio_task_find(&set, NULL, DASHIO_TASK_CTRL_CLK, ""), &m, &io,
			&rec);
}

static int add_local(const char *json)
{
	char buf[1024];

	snprintf(buf, sizeof(buf), "%s", json);
	return dashio_task_add(&set, buf, strlen(buf), &io_local);
}

#define OUT_IS(expected) CHECK(strcmp(out, expected) == 0, "out:\n%s\nexpected:\n%s", out, expected)

/* ---------------- Tests ---------------- */

static void test_refusals(void)
{
	static const struct {
		const char *json;
		int err;
	} cases[] = {
		{"", DASHIO_TASK_ERR_JSON},
		{"{\"nodes\":[{\"op\":\"const\",\"value\":1}]}", DASHIO_TASK_ERR_JSON},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"}}", DASHIO_TASK_ERR_JSON},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[]}", DASHIO_TASK_ERR_JSON},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"sqrt\",\"in\":[]}]}",
		 DASHIO_TASK_ERR_OP},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"in\":[]}]}",
		 DASHIO_TASK_ERR_JSON},
		/* An input from itself, from later, and the wrong number of inputs */
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"abs\",\"in\":[0]}]}",
		 DASHIO_TASK_ERR_INPUTS},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\"},"
		 "{\"op\":\"abs\",\"in\":[2]},{\"op\":\"input\"}]}",
		 DASHIO_TASK_ERR_INPUTS},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\"},"
		 "{\"op\":\"add\",\"in\":[0]}]}",
		 DASHIO_TASK_ERR_INPUTS},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\"},"
		 "{\"op\":\"and\",\"in\":[0,0,0,0,0]}]}",
		 DASHIO_TASK_ERR_INPUTS},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\",\"in\":[0]}]}",
		 DASHIO_TASK_ERR_INPUTS},
		/* Triggers */
		{"{\"trigger\":{\"type\":\"TGRPH\",\"id\":\"T\"},\"nodes\":[{\"op\":\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		{"{\"trigger\":{\"type\":\"BAR\",\"id\":\"S\"},\"nodes\":[{\"op\":\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K123456789\"},\"nodes\":[{\"op\":\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\",\"from\":\"phone\"},\"nodes\":[{\"op\":"
		 "\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\",\"every\":5},\"nodes\":[{\"op\":"
		 "\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		{"{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\"},\"nodes\":[{\"op\":\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		{"{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"every\":5,\"at\":\"06:00\"},\"nodes\":[{"
		 "\"op\":\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		{"{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"every\":0},\"nodes\":[{\"op\":"
		 "\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		/* No daily time: that's one of the clock's alerts */
		{"{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"at\":\"06:30\"},\"nodes\":[{\"op\":"
		 "\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\",\"at\":\"06:30\"},\"nodes\":[{\"op\":"
		 "\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		/* Fields */
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"const\",\"value\":1,"
		 "\"text\":\"a\"}]}",
		 DASHIO_TASK_ERR_JSON},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"const\",\"value\":"
		 "\"1\"}]}",
		 DASHIO_TASK_ERR_JSON},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\"},{\"op\":"
		 "\"median\",\"in\":[0],\"n\":4}]}",
		 DASHIO_TASK_ERR_JSON},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\"},{\"op\":"
		 "\"gt\",\"in\":[0]}]}",
		 DASHIO_TASK_ERR_JSON},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\"},{\"op\":"
		 "\"set\",\"in\":[0,0],\"type\":\"TGRPH\",\"id\":\"X\"}]}",
		 DASHIO_TASK_ERR_JSON},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\"},{\"op\":"
		 "\"alarm\",\"in\":[0],\"id\":\"A1\",\"text\":\"0123456789012345678901234567890123456789"
		 "01234567890123456789012345\"}]}",
		 DASHIO_TASK_ERR_LIMITS},
		{"{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\"},{\"op\":"
		 "\"call\",\"in\":[0],\"name\":\"explode\"}]}",
		 DASHIO_TASK_ERR_CALL},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		reset();
		int err = add(cases[i].json);

		CHECK(err == cases[i].err, "case %zu: %d, expected %d", i, err, cases[i].err);
		CHECK(set.task_count == 0 && set.node_count == 0 && set.text_used == 0 &&
			      set.median_count == 0,
		      "case %zu left the set changed", i);
	}

	/* Too many nodes for a task */
	reset();
	char json[2048] = "{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[";

	for (int i = 0; i <= CONFIG_DASHIO_TASK_MAX_TASK_NODES; i++) {
		strcat(json, i == 0 ? "{\"op\":\"input\"}" : ",{\"op\":\"input\"}");
	}
	strcat(json, "]}");
	CHECK(add(json) == DASHIO_TASK_ERR_LIMITS, "too many nodes");

	/* A duplicate trigger, and a failed task leaving the set as it was */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\"},"
		  "{\"op\":\"median\",\"in\":[0],\"n\":3}]}") == 0,
	      "first");
	uint16_t text_used = set.text_used;

	CHECK(add("{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K1\"},\"nodes\":[{\"op\":\"input\"}]}") ==
		      DASHIO_TASK_ERR_DUPLICATE,
	      "duplicate");
	CHECK(add("{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K2\"},\"nodes\":[{\"op\":\"input\"},"
		  "{\"op\":\"median\",\"in\":[0],\"n\":3},{\"op\":\"log\",\"in\":[1],\"id\":\"L\","
		  "\"text\":\"x\"},{\"op\":\"nope\"}]}") == DASHIO_TASK_ERR_OP,
	      "bad last node");
	CHECK(set.task_count == 1 && set.node_count == 2 && set.median_count == 1 &&
		      set.text_used == text_used,
	      "a failed task changed the set: %d tasks, %d nodes", set.task_count, set.node_count);
	/* CLK schedules and controls are separate */
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"id\":\"K1\",\"every\":60},\"nodes\":[{\"op\":"
		  "\"const\",\"value\":1}]}") == 0,
	      "CLK with a control's ID");
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"every\":86400},\"nodes\":[{"
		  "\"op\":\"const\",\"value\":1}]}") == 0 &&
		      set.tasks[2].trigger.every_s == 86400,
	      "every, up to a day");
}

/* The spec's first example */
static void test_spec_example(void)
{
	reset();
	strcpy(ctrl_state, "30");
	CHECK(add("{\"trigger\":{\"type\":\"DIAL\",\"id\":\"TEMP\",\"from\":\"device\"},"
		  "\"nodes\":["
		  "{\"op\":\"input\",\"field\":0},"
		  "{\"op\":\"median\",\"in\":[0],\"n\":5},"
		  "{\"op\":\"ctrl\",\"type\":\"KNOB\",\"id\":\"SETPT\"},"
		  "{\"op\":\"gt\",\"in\":[1,2],\"reset\":2},"
		  "{\"op\":\"edge\",\"in\":[3],\"on\":\"rise\"},"
		  "{\"op\":\"format\",\"in\":[1],\"text\":\"Temperature {0} \\u00b0C\"},"
		  "{\"op\":\"alarm\",\"in\":[4,5],\"id\":\"A1\",\"title\":\"Over temperature\"},"
		  "{\"op\":\"edge\",\"in\":[3],\"on\":\"change\"},"
		  "{\"op\":\"set\",\"in\":[7,3],\"type\":\"BTTN\",\"id\":\"FAN\"}"
		  "]}") == 0,
	      "add");
	/* Four readings: the median has nothing yet */
	const char *readings[] = {"25", "26", "27", "28"};

	for (int i = 0; i < 4; i++) {
		msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, readings[i]);
	}
	OUT_IS("");
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "29"); /* median 27: under */
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "35");
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "36"); /* median 29 */
	OUT_IS("");
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "90"); /* A spike: median 35, over */
	OUT_IS("alarm A1 [Over temperature] Temperature 35 \xc2\xb0" "C\nset BTTN FAN 1\n");
	out[0] = '\0';
	/* 29 is under 30 but not 2 under: still on, and no second alarm */
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "29");
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "29"); /* median 35, 36, 90, 29, 29: 35 */
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "29"); /* 36, 90, 29, 29, 29: 29 */
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "27");
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "27"); /* 29, 29, 29, 27, 27: 29 */
	OUT_IS("");
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "27"); /* 29, 29, 27, 27, 27: 27, off */
	OUT_IS("set BTTN FAN 0\n");
	out[0] = '\0';
	/* From the app: not this task's */
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_APP, "99");
	OUT_IS("");
	/* No setpoint yet: the comparison gives nothing, and so does everything after it */
	ctrl_state[0] = '\0';
	msg("DIAL", "TEMP", DASHIO_TASK_FROM_DEVICE, "99");
	OUT_IS("");
}

/* The spec's CLK example, and CLK runs having no message */
static void test_clk(void)
{
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"id\":\"CLK1\",\"every\":3600},\"nodes\":["
		  "{\"op\":\"ctrl\",\"type\":\"DIAL\",\"id\":\"TEMP\"},"
		  "{\"op\":\"store\",\"in\":[0,0],\"id\":\"TG1\",\"line\":\"L1\"},"
		  "{\"op\":\"input\"},{\"op\":\"source\"},{\"op\":\"msg\"},"
		  "{\"op\":\"format\",\"in\":[3,4],\"text\":\"{0} {1}\"},"
		  "{\"op\":\"log\",\"in\":[5,5],\"id\":\"EL\",\"color\":4},"
		  "{\"op\":\"log\",\"in\":[2],\"id\":\"EL\",\"text\":\"never\"}"
		  "]}") == 0,
	      "add");
	clk("CLK1");
	OUT_IS("log EL 4 clk CLK\n");
	out[0] = '\0';
	strcpy(ctrl_state, "21.5");
	clk("CLK1");
	OUT_IS("store TG1 L1 L1 -1 L 21.5\nlog EL 4 clk CLK\n");
}

/* A trigger is the control: both message types, and input's msg picks one */
static void test_message_types(void)
{
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"SLDR\",\"id\":\"S1\",\"from\":\"both\"},\"nodes\":["
		  "{\"op\":\"input\",\"msg\":\"BAR\",\"field\":1},"
		  "{\"op\":\"input\",\"msg\":\"SLDR\"},"
		  "{\"op\":\"msg\"},{\"op\":\"source\"},"
		  "{\"op\":\"format\",\"in\":[2,3],\"text\":\"{0}/{1}\"},"
		  "{\"op\":\"log\",\"in\":[4,4],\"id\":\"EL\"},"
		  "{\"op\":\"call\",\"in\":[0,0],\"name\":\"beep\"},"
		  "{\"op\":\"call\",\"in\":[1,1,4],\"name\":\"pump_on\"}"
		  "]}") == 0,
	      "add");
	msg("BAR", "S1", DASHIO_TASK_FROM_DEVICE, "10|20");
	msg("SLDR", "S1", DASHIO_TASK_FROM_APP, "7.5");
	msg("SLDR", "S2", DASHIO_TASK_FROM_APP, "1");
	msg("KNOB", "S1", DASHIO_TASK_FROM_APP, "1");
	OUT_IS("log EL -1 BAR/device\ncall beep '20' '20'\n"
	       "log EL -1 SLDR/app\ncall pump_on '7.5' '7.5' 'SLDR/app'\n");

	/* An app's button press has no fields: const and source */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\",\"from\":\"app\"},\"nodes\":["
		  "{\"op\":\"input\"},{\"op\":\"const\",\"value\":1},"
		  "{\"op\":\"call\",\"in\":[1],\"name\":\"beep\"},"
		  "{\"op\":\"call\",\"in\":[0],\"name\":\"pump_on\"}]}") == 0,
	      "add");
	msg("BTTN", "B", DASHIO_TASK_FROM_APP, "");
	msg("BTTN", "B", DASHIO_TASK_FROM_DEVICE, "ON");
	OUT_IS("call beep 1\n");
}

static void test_ops(void)
{
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"TEXT\",\"id\":\"T\",\"from\":\"both\"},\"nodes\":["
		  "{\"op\":\"input\"},"                                       /* 0 */
		  "{\"op\":\"const\",\"value\":4},"                           /* 1 */
		  "{\"op\":\"div\",\"in\":[0,1]},"                            /* 2 */
		  "{\"op\":\"scale\",\"in\":[2],\"scale\":10,\"offset\":-1}," /* 3 */
		  "{\"op\":\"round\",\"in\":[3],\"dp\":1},"                   /* 4 */
		  "{\"op\":\"min\",\"in\":[4,1]},{\"op\":\"max\",\"in\":[4,1]}," /* 5, 6 */
		  "{\"op\":\"sub\",\"in\":[1,0]},{\"op\":\"abs\",\"in\":[7]}," /* 7, 8 */
		  "{\"op\":\"mul\",\"in\":[8,1]},{\"op\":\"add\",\"in\":[9,1]}," /* 9, 10 */
		  "{\"op\":\"const\",\"value\":0},{\"op\":\"div\",\"in\":[0,11]}," /* 11, 12 */
		  "{\"op\":\"format\",\"in\":[4,5,6,10],\"text\":\"{0} {1} {2} {3} {4}\"}," /* 13 */
		  "{\"op\":\"log\",\"in\":[13,13],\"id\":\"L\"},"
		  "{\"op\":\"log\",\"in\":[12],\"id\":\"L\",\"text\":\"div 0\"}"
		  "]}") == 0,
	      "add");
	msg("TEXT", "T", DASHIO_TASK_FROM_APP, "1.3");
	/* 1.3/4 = 0.325, x10 - 1 = 2.25, round 2.3 (float), |4 - 1.3| x 4 + 4 = 14.8 */
	OUT_IS("log L -1 2.3 2.3 4 14.8 {4}\n");
	out[0] = '\0';
	msg("TEXT", "T", DASHIO_TASK_FROM_APP, "abc"); /* Not a number: nothing */
	msg("TEXT", "T", DASHIO_TASK_FROM_APP, "");
	OUT_IS("");

	/* Comparisons, logic, if, match */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K\",\"from\":\"app\"},\"nodes\":["
		  "{\"op\":\"input\"},"                                         /* 0 */
		  "{\"op\":\"equ\",\"in\":[0],\"p1\":5},"                       /* 1 */
		  "{\"op\":\"lt\",\"in\":[0],\"p1\":3,\"reset\":1},"            /* 2 */
		  "{\"op\":\"btw\",\"in\":[0],\"p1\":2,\"p2\":6},"              /* 3 */
		  "{\"op\":\"and\",\"in\":[1,3]},{\"op\":\"or\",\"in\":[1,2]}," /* 4, 5 */
		  "{\"op\":\"not\",\"in\":[3]},"                                /* 6 */
		  "{\"op\":\"match\",\"in\":[0],\"text\":\"5\"},"               /* 7 */
		  "{\"op\":\"if\",\"in\":[2,0]},"                               /* 8 */
		  "{\"op\":\"format\",\"in\":[1,2,3,4],\"text\":\"{0}{1}{2}{3}\"}," /* 9 */
		  "{\"op\":\"format\",\"in\":[5,6,7],\"text\":\"{0}{1}{2}\"},"  /* 10 */
		  "{\"op\":\"format\",\"in\":[9,10],\"text\":\"{0} {1}\"},"     /* 11 */
		  "{\"op\":\"log\",\"in\":[11,11],\"id\":\"L\"},"
		  "{\"op\":\"log\",\"in\":[8],\"id\":\"L\",\"text\":\"if\"}"
		  "]}") == 0,
	      "add");
	msg("KNOB", "K", DASHIO_TASK_FROM_APP, "5");   /* equ, btw, and, or, match */
	msg("KNOB", "K", DASHIO_TASK_FROM_APP, "2.5"); /* lt on, btw, if */
	msg("KNOB", "K", DASHIO_TASK_FROM_APP, "3.5"); /* lt stays on: not 1 above */
	msg("KNOB", "K", DASHIO_TASK_FROM_APP, "4");   /* lt off */
	msg("KNOB", "K", DASHIO_TASK_FROM_APP, "5.0"); /* equ but not match */
	OUT_IS("log L -1 1011 101\n"
	       "log L -1 0110 100\nlog L -1 if\n"
	       "log L -1 0110 100\nlog L -1 if\n"
	       "log L -1 0010 000\n"
	       "log L -1 1011 100\n");

	/* and/or count nothing as false; other ops give nothing */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K\",\"from\":\"app\"},\"nodes\":["
		  "{\"op\":\"input\",\"field\":3},{\"op\":\"const\",\"value\":1},"
		  "{\"op\":\"and\",\"in\":[0,1]},{\"op\":\"or\",\"in\":[0,1]},"
		  "{\"op\":\"not\",\"in\":[0]},"
		  "{\"op\":\"format\",\"in\":[2,3],\"text\":\"{0}{1}\"},"
		  "{\"op\":\"log\",\"in\":[5,5],\"id\":\"L\"},"
		  "{\"op\":\"log\",\"in\":[4],\"id\":\"L\",\"text\":\"not\"}]}") == 0,
	      "add");
	msg("KNOB", "K", DASHIO_TASK_FROM_APP, "1");
	OUT_IS("log L -1 01\n");
}

static void test_edges_and_filters(void)
{
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"SLCTR\",\"id\":\"S\",\"from\":\"app\"},\"nodes\":["
		  "{\"op\":\"input\"},"
		  "{\"op\":\"edge\",\"in\":[0],\"on\":\"rise\"},"
		  "{\"op\":\"edge\",\"in\":[0],\"on\":\"fall\"},"
		  "{\"op\":\"edge\",\"in\":[0],\"on\":\"change\"},"
		  "{\"op\":\"log\",\"in\":[1],\"id\":\"L\",\"text\":\"rise\"},"
		  "{\"op\":\"log\",\"in\":[2],\"id\":\"L\",\"text\":\"fall\"},"
		  "{\"op\":\"log\",\"in\":[3],\"id\":\"L\",\"text\":\"change\"}]}") == 0,
	      "add");
	/* Text: "0" is true, so the selector's index is a change, never a rise or fall */
	msg("SLCTR", "S", DASHIO_TASK_FROM_APP, "1"); /* First run: never an edge */
	msg("SLCTR", "S", DASHIO_TASK_FROM_APP, "1");
	msg("SLCTR", "S", DASHIO_TASK_FROM_APP, "2");
	msg("SLCTR", "S", DASHIO_TASK_FROM_APP, "|"); /* An empty field 0 */
	msg("SLCTR", "S", DASHIO_TASK_FROM_APP, "3");
	OUT_IS("log L -1 change\nlog L -1 fall\nlog L -1 change\nlog L -1 rise\nlog L -1 change\n");

	/* rate */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"DIAL\",\"id\":\"D\"},\"nodes\":["
		  "{\"op\":\"input\"},{\"op\":\"rate\",\"in\":[0],\"s\":10},"
		  "{\"op\":\"log\",\"in\":[1,1],\"id\":\"L\"}]}") == 0,
	      "add");
	for (int t = 0; t <= 25; t += 5) {
		char v[8];

		uptime_now = t * 1000;
		snprintf(v, sizeof(v), "%d", t);
		msg("DIAL", "D", DASHIO_TASK_FROM_DEVICE, v);
	}
	OUT_IS("log L -1 0\nlog L -1 10\nlog L -1 20\n");

	/*
	 * gate (fast: 5 s a pass, at most 30 s ahead): a steady value passes once, a step after it
	 * passes at once, and noise passes no faster than the rate limit
	 */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"DIAL\",\"id\":\"D\"},\"nodes\":["
		  "{\"op\":\"input\"},{\"op\":\"gate\",\"in\":[0],\"mode\":\"fast\"},"
		  "{\"op\":\"log\",\"in\":[1,1],\"id\":\"L\"}]}") == 0,
	      "add");
	int passes[3] = {0};
	int step_at = -1;
	uint32_t lcg = 1;

	for (int t = 0; t < 700; t++) {
		char v[16];
		double x = (t < 100) ? 20.0 : 25.0;

		if (t >= 400) {
			lcg = lcg * 1664525u + 1013904223u;
			x += ((lcg >> 8) % 2001 - 1000) * 0.001;
		}
		uptime_now = t * 1000LL;
		snprintf(v, sizeof(v), "%.3f", x);
		out[0] = '\0';
		msg("DIAL", "D", DASHIO_TASK_FROM_DEVICE, v);
		if (out[0] != '\0') {
			passes[t < 100 ? 0 : t < 400 ? 1 : 2]++;
			if (t >= 100 && step_at < 0) {
				step_at = t;
			}
		}
	}
	CHECK(passes[0] == 1, "a steady value passed %d times", passes[0]);
	CHECK(step_at == 100 && passes[1] == 1, "the step passed at %d s, %d times", step_at,
	      passes[1]);
	CHECK(passes[2] <= 300 / 5 + 6, "noise passed %d times in 300 s", passes[2]);

	/* The median's window, more than one in a set */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"DIAL\",\"id\":\"D\"},\"nodes\":["
		  "{\"op\":\"input\"},{\"op\":\"median\",\"in\":[0],\"n\":3},"
		  "{\"op\":\"median\",\"in\":[0],\"n\":5},"
		  "{\"op\":\"log\",\"in\":[1,1],\"id\":\"A\"},"
		  "{\"op\":\"log\",\"in\":[2,2],\"id\":\"B\"}]}") == 0,
	      "add");
	const char *seq[] = {"5", "1", "9", "2", "8", "3"};

	for (int i = 0; i < 6; i++) {
		msg("DIAL", "D", DASHIO_TASK_FROM_DEVICE, seq[i]);
	}
	OUT_IS("log A -1 5\nlog A -1 2\nlog A -1 8\nlog B -1 5\nlog A -1 3\nlog B -1 3\n");
}

static void test_time_and_text(void)
{
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"every\":60},\"nodes\":["
		  "{\"op\":\"time\",\"part\":\"day_s\"},{\"op\":\"time\",\"part\":\"weekday\"},"
		  "{\"op\":\"format\",\"in\":[0,1],\"text\":\"{0} {1}\"},"
		  "{\"op\":\"log\",\"in\":[2,2],\"id\":\"L\"},"
		  "{\"op\":\"const\",\"text\":\"a\\tb\\\"c\\u00e9\\\\\"},"
		  "{\"op\":\"log\",\"in\":[4,4],\"id\":\"L\"}]}") == 0,
	      "add");
	clk("C"); /* No clock yet */
	utc_now = 1764547200 + 3723; /* Mon 1 Dec 2025 01:02:03 UTC */
	clk("C");
	OUT_IS("log L -1 a b\"c\xc3\xa9\\\nlog L -1 3723 0\nlog L -1 a b\"c\xc3\xa9\\\n");
}

/* The time node in the clock's time zone, across midnight there, in summer and winter */
static void test_time_local(void)
{
	static const char *const task =
		"{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"every\":60},\"nodes\":["
		"{\"op\":\"time\",\"part\":\"day_s\",\"local\":true},"
		"{\"op\":\"time\",\"part\":\"weekday\",\"local\":true},"
		"{\"op\":\"time\",\"part\":\"day_s\",\"local\":false},"
		"{\"op\":\"time\",\"part\":\"weekday\"},"
		"{\"op\":\"format\",\"in\":[0,1,2,3],\"text\":\"{0} {1} {2} {3}\"},"
		"{\"op\":\"log\",\"in\":[4,4],\"id\":\"L\"}]}";

	reset();
	CHECK(add_local("{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":["
			"{\"op\":\"time\",\"part\":\"day_s\",\"local\":true}]}") ==
		      DASHIO_TASK_ERR_JSON,
	      "local without the clock");
	CHECK(add("{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":["
		  "{\"op\":\"time\",\"part\":\"day_s\",\"local\":1}]}") != 0,
	      "local not a boolean");

	/* No zone: local is UTC */
	memset(&io_zone, 0, sizeof(io_zone));
	CHECK(add(task) == 0, "add");
	utc_now = 1764504000; /* Sun 30 Nov 2025 12:00 UTC */
	clk("C");
	OUT_IS("log L -1 43200 6 43200 6\n");

	CHECK(dashio_task_clock_tz_parse("NZST-12NZDT,M9.5.0,M4.1.0/3", &io_zone) == 0, "NZ");
	out[0] = '\0';
	clk("C"); /* Mon 01:00 NZDT */
	OUT_IS("log L -1 3600 0 43200 6\n");
	out[0] = '\0';
	utc_now = 1782909000; /* Wed 1 Jul 2026 12:30 UTC, Thu 00:30 NZST */
	clk("C");
	OUT_IS("log L -1 1800 3 45000 2\n");
	memset(&io_zone, 0, sizeof(io_zone));
}

/* UTF-8 in a text, raw or escaped, and a raw text too long for its node */
static void test_utf8(void)
{
	char json[2048];
	size_t n;

	reset();
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"every\":60},\"nodes\":["
		  "{\"op\":\"const\",\"text\":\"\xc2\xb0"
		  "C \\u00b0C\"},"
		  "{\"op\":\"log\",\"in\":[0,0],\"id\":\"L\"},"
		  "{\"op\":\"const\",\"text\":\"\xf0\x9f\x98\x80 \\ud83d\\ude00 \\ud83d \\ude00\"},"
		  "{\"op\":\"log\",\"in\":[2,2],\"id\":\"L\"}]}") == 0,
	      "add");
	clk("C");
	/* Raw UTF-8 as it is; an escape and a pair as UTF-8; half a pair '?' */
	OUT_IS("log L -1 \xc2\xb0"
	       "C \xc2\xb0"
	       "C\nlog L -1 \xf0\x9f\x98\x80 \xf0\x9f\x98\x80 ? ?\n");

	/* 500 two-byte characters: refused for its length, and nothing written past the text */
	reset();
	n = (size_t)snprintf(json, sizeof(json),
			     "{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"every\":60},"
			     "\"nodes\":[{\"op\":\"const\",\"text\":\"");
	for (int i = 0; i < 500; i++) {
		json[n++] = (char)0xc2;
		json[n++] = (char)0xb0;
	}
	snprintf(&json[n], sizeof(json) - n, "\"},{\"op\":\"log\",\"in\":[0,0],\"id\":\"L\"}]}");
	CHECK(add(json) == DASHIO_TASK_ERR_LIMITS, "a long raw text");
}

static int add_with(const char *json, const struct dashio_task_io *with)
{
	char buf[4096];

	snprintf(buf, sizeof(buf), "%s", json);
	return dashio_task_add(&set, buf, strlen(buf), with);
}

#define NODES_SEND_R1                                                                              \
	"\"nodes\":[{\"op\":\"const\",\"value\":1},"                                               \
	"{\"op\":\"send\",\"in\":[0],\"dev\":\"RELAY1\",\"type\":\"BTTN\",\"id\":\"R1\"}]"

/* ---------------- What happened: RUNS and TRACE ---------------- */

#define JSON_IS(got, expected)                                                                     \
	CHECK(strcmp(got, expected) == 0, "json:\n%s\nexpected:\n%s", got, expected)

static void test_record(void)
{
	char json[4096];
	int n;

	reset();
	CHECK(dashio_task_runs_json(&rec, 5, -1, json, sizeof(json)) > 0, "runs");
	JSON_IS(json, "{\"action\":\"RUNS\",\"ms\":5,\"runs\":[]}");
	/* Each output's outcome: acted, an input nothing, its first input false, a value it can't
	 * use */
	CHECK(add("{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":["
		  "{\"op\":\"input\"},{\"op\":\"const\",\"value\":1},"
		  "{\"op\":\"const\",\"text\":\"a\\\"b "
		  "\\u00e9\\u00e9\\u00e9\\u00e9\\u00e9\\u00e9\\u00e9\"},"
		  "{\"op\":\"log\",\"in\":[1,2],\"id\":\"L\"},"
		  "{\"op\":\"log\",\"in\":[0,2],\"id\":\"L\"},"
		  "{\"op\":\"const\",\"value\":0},{\"op\":\"log\",\"in\":[5,2],\"id\":\"L\"},"
		  "{\"op\":\"store\",\"in\":[1,2],\"id\":\"TG1\",\"line\":\"L1\"},"
		  "{\"op\":\"div\",\"in\":[1,5]},{\"op\":\"scale\",\"in\":[1],\"scale\":1e30},"
		  "{\"op\":\"mul\",\"in\":[9,9]}]}") == 0,
	      "add B");
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"every\":60},\"nodes\":["
		  "{\"op\":\"const\",\"value\":2.5},{\"op\":\"log\",\"in\":[0,0],\"id\":\"L\"}]"
		  "}") == 0,
	      "add C");
	CHECK(dashio_task_trace_json(&set, &rec, 1, json, sizeof(json)) > 0, "trace before");
	JSON_IS(json, "{\"action\":\"TRACE\",\"task\":1,\"values\":[]}");
	CHECK(dashio_task_trace_json(&set, &rec, 2, json, sizeof(json)) == -EINVAL, "no task 2");
	CHECK(dashio_task_trace_json(&set, &rec, -1, json, sizeof(json)) == -EINVAL, "no task -1");

	uptime_now = 1000;
	msg("BTTN", "B", DASHIO_TASK_FROM_DEVICE, "");
	uptime_now = 2000;
	utc_now = 1798480800;
	clk("C");
	uptime_now = 3000;
	msg_hops(NULL, "BTTN", "B", DASHIO_TASK_FROM_DEVICE, "", DASHIO_TASK_MAX_HOPS);
	CHECK(dashio_task_runs_json(&rec, 3500, 1798480801, json, sizeof(json)) > 0, "runs");
	JSON_IS(json,
		"{\"action\":\"RUNS\",\"ms\":3500,\"utc\":1798480801,\"runs\":["
		"{\"ms\":1000,\"task\":0,\"source\":\"device\",\"msg\":\"BTTN\",\"hops\":0,"
		"\"out\":\"1-0!\"},"
		"{\"ms\":2000,\"utc\":1798480800,\"task\":1,\"source\":\"clk\",\"msg\":\"CLK\","
		"\"hops\":0,\"out\":\"1\"},"
		"{\"ms\":3000,\"utc\":1798480800,\"task\":0,\"source\":\"device\",\"msg\":\"BTTN\","
		"\"hops\":4,\"out\":\"\",\"stopped\":\"hops\"}]}");

	/*
	 * The trace: the stopped run left the last one's. Texts escaped, and cut at a character's
	 * boundary. A number out of range is nothing, as everywhere.
	 */
	CHECK(dashio_task_trace_json(&set, &rec, 0, json, sizeof(json)) > 0, "trace B");
	JSON_IS(json,
		"{\"action\":\"TRACE\",\"task\":0,\"ms\":1000,\"values\":[null,1,"
		"\"a\\\"b "
		"\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\",null,null,0,null,null,null,"
		"1e+30,null]}");
	CHECK(dashio_task_trace_json(&set, &rec, 1, json, sizeof(json)) > 0, "trace C");
	JSON_IS(json, "{\"action\":\"TRACE\",\"task\":1,\"ms\":2000,\"utc\":1798480800,"
		      "\"values\":[2.5,null]}");

	/* Too small for every run: the newest that fit; too small for any */
	n = dashio_task_runs_json(&rec, 3500, -1, json, 200);
	CHECK(n > 0 && n < 200 && strstr(json, "\"ms\":1000") == NULL &&
		      strstr(json, "\"stopped\":\"hops\"") != NULL,
	      "newest that fit: %s", json);
	CHECK(dashio_task_runs_json(&rec, 3500, -1, json, 20) == -ENOMEM, "none fit");
	CHECK(dashio_task_trace_json(&set, &rec, 0, json, 40) == -ENOMEM, "trace too long");

	/* The ring: the oldest given up */
	for (int i = 0; i < CONFIG_DASHIO_TASK_RUNS + 3; i++) {
		uptime_now = 10000 + i;
		clk("C");
	}
	CHECK(dashio_task_runs_json(&rec, 0, -1, json, sizeof(json)) > 0 &&
		      strstr(json, "\"ms\":10002,") == NULL &&
		      strstr(json, "\"ms\":10003,") != NULL && strstr(json, "BTTN") == NULL,
	      "ring: %s", json);
	dashio_task_record_clear(&rec);
	CHECK(dashio_task_runs_json(&rec, 0, -1, json, sizeof(json)) > 0 &&
		      strstr(json, "\"runs\":[]") != NULL,
	      "cleared");
	utc_now = -1;
}

/* Tasks between devices: remote triggers, ctrl with dev, send, hop counts */
static void test_remote(void)
{
	static const struct {
		const char *json;
		int err;
	} refused[] = {
		/* A remote trigger: not CLK, no `from`, not the device's own ID, not too long */
		{"{\"trigger\":{\"dev\":\"R\",\"type\":\"CLK\",\"id\":\"C\",\"every\":5}"
		 "," NODES_SEND_R1 "}",
		 506},
		{"{\"trigger\":{\"dev\":\"R\",\"type\":\"BTTN\",\"id\":\"B\",\"from\":\"app\"}"
		 "," NODES_SEND_R1 "}",
		 506},
		{"{\"trigger\":{\"dev\":\"SELF\",\"type\":\"BTTN\",\"id\":\"B\"}," NODES_SEND_R1
		 "}",
		 506},
		{"{\"trigger\":{\"dev\":\"\",\"type\":\"BTTN\",\"id\":\"B\"}," NODES_SEND_R1 "}",
		 506},
		{"{\"trigger\":{\"dev\":\"ABCDEFGHIJKLMNOPQ\",\"type\":\"BTTN\",\"id\":\"B\"}"
		 "," NODES_SEND_R1 "}",
		 506},
		/* send: a dev, another's, a type that takes commands, a value but for BTTN */
		{"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":[{\"op\":\"const\","
		 "\"value\":1},{\"op\":\"send\",\"in\":[0],\"type\":\"BTTN\",\"id\":\"R1\"}]}",
		 508},
		{"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":[{\"op\":\"const\","
		 "\"value\":1},{\"op\":\"send\",\"in\":[0],\"dev\":\"SELF\",\"type\":\"BTTN\","
		 "\"id\":\"R1\"}]}",
		 508},
		{"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":[{\"op\":\"const\","
		 "\"value\":1},{\"op\":\"send\",\"in\":[0,0],\"dev\":\"R\",\"type\":\"DIAL\","
		 "\"id\":\"D\"}]}",
		 508},
		{"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":[{\"op\":\"const\","
		 "\"value\":1},{\"op\":\"send\",\"in\":[0],\"dev\":\"R\",\"type\":\"SLDR\","
		 "\"id\":\"S\"}]}",
		 508},
		{"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":[{\"op\":\"const\","
		 "\"value\":1},{\"op\":\"send\",\"in\":[0,0,0],\"dev\":\"R\",\"type\":\"SLDR\","
		 "\"id\":\"S\"}]}",
		 502},
		/* ctrl with dev: another device's */
		{"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":[{\"op\":\"ctrl\","
		 "\"dev\":\"SELF\",\"type\":\"BTTN\",\"id\":\"R1\"}]}",
		 507},
	};

	for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
		reset();
		int err = add(refused[i].json);

		CHECK(err == refused[i].err, "refused[%zu]: %d, not %d", i, err, refused[i].err);
		CHECK(set.task_count == 0 && set.node_count == 0 && set.text_used == 0,
		      "refused[%zu] left the set changed", i);
	}

	/* A device without them refuses dev and send */
	reset();
	CHECK(add_with("{\"trigger\":{\"dev\":\"R\",\"type\":\"BTTN\",\"id\":\"B\"},"
		       "\"nodes\":[{\"op\":\"input\"}]}",
		       &io_local) == 506,
	      "local dev");
	CHECK(add_with("{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"}," NODES_SEND_R1 "}",
		       &io_local) == 508,
	      "local send");
	CHECK(add_with("{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":[{\"op\":"
		       "\"ctrl\",\"dev\":\"R\",\"type\":\"BTTN\",\"id\":\"R1\"}]}",
		       &io_local) == 507,
	      "local ctrl dev");

	/* The same control on two devices is two triggers; twice on one isn't */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"BTTN\",\"id\":\"R1\"}," NODES_SEND_R1 "}") == 0, "own");
	CHECK(add("{\"trigger\":{\"dev\":\"RELAY1\",\"type\":\"BTTN\",\"id\":\"R1\"},"
		  "\"nodes\":[{\"op\":\"input\"}]}") == 0,
	      "remote");
	CHECK(add("{\"trigger\":{\"dev\":\"RELAY1\",\"type\":\"BTTN\",\"id\":\"R1\"},"
		  "\"nodes\":[{\"op\":\"input\"}]}") == 504,
	      "remote twice");
	CHECK(dashio_task_find(&set, NULL, DASHIO_TASK_CTRL_BTTN, "R1") == 0, "find own");
	CHECK(dashio_task_find(&set, "RELAY1", DASHIO_TASK_CTRL_BTTN, "R1") == 1, "find remote");
	CHECK(dashio_task_find(&set, "OTHER", DASHIO_TASK_CTRL_BTTN, "R1") < 0, "find other");

	/* ctrl with dev reads only one of the set's remote triggers: checked once the set's in */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":[{\"op\":\"ctrl\","
		  "\"dev\":\"RELAY1\",\"type\":\"BTTN\",\"id\":\"R1\"},{\"op\":\"not\",\"in\":[0]},"
		  "{\"op\":\"const\",\"value\":1},{\"op\":\"send\",\"in\":[2,1],\"dev\":\"RELAY1\","
		  "\"type\":\"BTTN\",\"id\":\"R1\"}]}") == 0,
	      "toggle");
	CHECK(dashio_task_set_check(&set) == 507, "no remote trigger for the ctrl");
	CHECK(add("{\"trigger\":{\"dev\":\"RELAY1\",\"type\":\"BTTN\",\"id\":\"R1\"},"
		  "\"nodes\":[{\"op\":\"input\"}]}") == 0,
	      "its remote trigger, after it");
	CHECK(dashio_task_set_check(&set) == 0, "the set's fine");
	/* A toggle: the relay's last state, inverted */
	remote_state[0] = '\0';
	msg("BTTN", "B", DASHIO_TASK_FROM_DEVICE, "ON");
	OUT_IS(""); /* No state yet: nothing */
	snprintf(remote_state, sizeof(remote_state), "ON");
	msg("BTTN", "B", DASHIO_TASK_FROM_DEVICE, "ON");
	OUT_IS("send RELAY1 BTTN R1 0 h1\n");

	/* source gives remote; a press, and values */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\",\"from\":\"app\"},\"nodes\":["
		  "{\"op\":\"source\"},{\"op\":\"const\",\"value\":1},"
		  "{\"op\":\"log\",\"in\":[1,0],\"id\":\"L\"},"
		  "{\"op\":\"send\",\"in\":[1],\"dev\":\"R\",\"type\":\"BTTN\",\"id\":\"P\"},"
		  "{\"op\":\"send\",\"in\":[1,1],\"dev\":\"R\",\"type\":\"KNOB\",\"id\":\"K\"},"
		  "{\"op\":\"send\",\"in\":[1,0],\"dev\":\"R\",\"type\":\"TEXT\",\"id\":\"T\"}]"
		  "}") == 0,
	      "source");
	msg("BTTN", "B", DASHIO_TASK_FROM_APP, "");
	msg_hops(NULL, "BTTN", "B", DASHIO_TASK_FROM_REMOTE | DASHIO_TASK_FROM_APP, "", 2);
	OUT_IS("log L -1 app\nsend R BTTN P press h1\nsend R KNOB K 1 h1\nsend R TEXT T 'app' h1\n"
	       "log L -1 remote\nsend R BTTN P press h3\nsend R KNOB K 1 h3\nsend R TEXT T "
	       "'remote' h3\n");

	/* Hop counts: a message with 4 or more runs nothing */
	out[0] = '\0';
	msg_hops(NULL, "BTTN", "B", DASHIO_TASK_FROM_APP, "", 3);
	msg_hops(NULL, "BTTN", "B", DASHIO_TASK_FROM_APP, "", 4);
	OUT_IS("log L -1 app\nsend R BTTN P press h4\nsend R KNOB K 1 h4\nsend R TEXT T 'app' "
	       "h4\n");
}

/* The spec's switch and relay, as three task sets on two devices */
static void test_switch_and_relay(void)
{
	const char *sw_button = "{\"trigger\":{\"type\":\"BTTN\",\"id\":\"SW\"},\"nodes\":["
				"{\"op\":\"input\"},{\"op\":\"match\",\"in\":[0],\"text\":\"ON\"},"
				"{\"op\":\"const\",\"value\":1},"
				"{\"op\":\"send\",\"in\":[2,1],\"dev\":\"RELAY1\",\"type\":"
				"\"BTTN\",\"id\":\"R1\"}]}";
	const char *relay =
		"{\"trigger\":{\"type\":\"BTTN\",\"id\":\"R1\",\"from\":\"app\"},\"nodes\":["
		"{\"op\":\"input\"},{\"op\":\"match\",\"in\":[0],\"text\":\"ON\"},"
		"{\"op\":\"const\",\"value\":1},{\"op\":\"call\",\"in\":[2,1],\"name\":\"pump_on\"}"
		","
		"{\"op\":\"set\",\"in\":[2,1],\"type\":\"BTTN\",\"id\":\"R1\"}]}";
	const char *sw_led =
		"{\"trigger\":{\"dev\":\"RELAY1\",\"type\":\"BTTN\",\"id\":\"R1\"},\"nodes\":["
		"{\"op\":\"input\"},{\"op\":\"match\",\"in\":[0],\"text\":\"ON\"},"
		"{\"op\":\"const\",\"value\":1},{\"op\":\"call\",\"in\":[2,1],\"name\":\"beep\"},"
		"{\"op\":\"set\",\"in\":[2,1],\"type\":\"BTTN\",\"id\":\"LED\"}]}";

	/* The switch: its button goes ON */
	reset();
	show_hops = true;
	CHECK(add(sw_button) == 0 && add(sw_led) == 0 && dashio_task_set_check(&set) == 0,
	      "switch");
	msg("BTTN", "SW", DASHIO_TASK_FROM_DEVICE, "ON");
	OUT_IS("send RELAY1 BTTN R1 1 h1\n");

	/* The relay: the command, from another device at hop 1 */
	reset();
	show_hops = true;
	CHECK(add(relay) == 0, "relay");
	msg_hops(NULL, "BTTN", "R1", DASHIO_TASK_FROM_APP, "ON", 1);
	msg_hops(NULL, "BTTN", "R1", DASHIO_TASK_FROM_APP, "", 1); /* An app's press: nothing */
	OUT_IS("call pump_on 1 1\nset BTTN R1 1 h2\n");

	/* The switch again: the relay's R1 state at hop 2, ON then OFF */
	reset();
	show_hops = true;
	CHECK(add(sw_button) == 0 && add(sw_led) == 0, "switch again");
	msg_hops("RELAY1", "BTTN", "R1", DASHIO_TASK_FROM_REMOTE, "ON", 2);
	msg_hops("RELAY1", "BTTN", "R1", DASHIO_TASK_FROM_REMOTE, "OFF", 2);
	OUT_IS("call beep 1 1\nset BTTN LED 1 h3\ncall beep 1 0\nset BTTN LED 0 h3\n");
}

/* ---------------- The clock ---------------- */

/* The clock's trigger and the tmr output in the engine */
static void test_clock_tasks(void)
{
	static const char *const one = "{\"op\":\"const\",\"value\":1}";
	char json[512];

	reset();
	/* Without the clock: no clock trigger, no tmr */
	CHECK(add_local("{\"trigger\":{\"type\":\"CLK\"},\"nodes\":[{\"op\":\"input\"}]}") ==
		      DASHIO_TASK_ERR_TRIGGER,
	      "clock trigger without the clock");
	snprintf(json, sizeof(json),
		 "{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":[%s,"
		 "{\"op\":\"tmr\",\"in\":[0],\"id\":\"OFF\",\"do\":\"start\"}]}",
		 one);
	CHECK(add_local(json) == DASHIO_TASK_ERR_TMR, "tmr without the clock");

	/* With it: tmr's refusals */
	static const struct {
		const char *node;
		int err;
	} bad[] = {
		{"{\"op\":\"tmr\",\"in\":[0],\"id\":\"OFF\"}", DASHIO_TASK_ERR_TMR},
		{"{\"op\":\"tmr\",\"in\":[0],\"id\":\"OFF\",\"do\":\"go\"}", DASHIO_TASK_ERR_TMR},
		{"{\"op\":\"tmr\",\"in\":[0],\"do\":\"stop\"}", DASHIO_TASK_ERR_JSON},
		{"{\"op\":\"tmr\",\"in\":[0],\"id\":\"TOOLONGID\",\"do\":\"stop\"}",
		 DASHIO_TASK_ERR_LIMITS},
		{"{\"op\":\"tmr\",\"id\":\"OFF\",\"do\":\"stop\"}", DASHIO_TASK_ERR_INPUTS},
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		snprintf(json, sizeof(json),
			 "{\"trigger\":{\"type\":\"BTTN\",\"id\":\"B\"},\"nodes\":[%s,%s]}", one,
			 bad[i].node);
		int err = add(json);

		CHECK(err == bad[i].err, "tmr case %zu: got %d, wanted %d", i, err, bad[i].err);
	}
	/* The clock's trigger: no dev, no from, one of them, and schedules still need an id */
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"dev\":\"OTHER\"},\"nodes\":[{\"op\":\"input\"}]"
		  "}") == DASHIO_TASK_ERR_TRIGGER,
	      "clock with dev");
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"from\":\"app\"},\"nodes\":[{\"op\":\"input\"}]"
		  "}") == DASHIO_TASK_ERR_TRIGGER,
	      "clock with from");
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"every\":60},\"nodes\":[{\"op\":\"input\"}]}") ==
		      DASHIO_TASK_ERR_TRIGGER,
	      "a schedule without an id");
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"at\":\"06:00\"},\"nodes\":[{\"op\":\"input\"}]"
		  "}") == DASHIO_TASK_ERR_TRIGGER,
	      "a daily time, not the clock's task");
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\"},\"nodes\":[{\"op\":\"input\"}]}") ==
		      DASHIO_TASK_ERR_TRIGGER,
	      "an id without a schedule");

	/* The run: the entry's ID and kind, source clk, msg CLK */
	CHECK(add("{\"trigger\":{\"type\":\"CLK\"},\"nodes\":["
		  "{\"op\":\"input\"},{\"op\":\"input\",\"field\":1},{\"op\":\"source\"},"
		  "{\"op\":\"msg\"},"
		  "{\"op\":\"format\",\"in\":[0,1,2,3],\"text\":\"{0} {1} {2} {3}\"},"
		  "{\"op\":\"log\",\"in\":[4,4],\"id\":\"EL\"}]}") == 0,
	      "the clock's task");
	CHECK(add("{\"trigger\":{\"type\":\"CLK\"},\"nodes\":[{\"op\":\"input\"}]}") ==
		      DASHIO_TASK_ERR_DUPLICATE,
	      "a second clock task");
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"id\":\"C1\",\"every\":60},\"nodes\":["
		  "{\"op\":\"input\"}]}") == 0,
	      "a schedule beside the clock");
	clock_due("WAKE", "AT");
	OUT_IS("log EL -1 WAKE AT clk CLK\n");

	/* tmr: start, start for in[1] seconds, stop; not for a time out of range */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"KNOB\",\"id\":\"K\"},\"nodes\":["
		  "{\"op\":\"const\",\"value\":1},{\"op\":\"input\"},"
		  "{\"op\":\"tmr\",\"in\":[0],\"id\":\"OFF\",\"do\":\"start\"},"
		  "{\"op\":\"tmr\",\"in\":[0,1],\"id\":\"FAN\",\"do\":\"start\"},"
		  "{\"op\":\"tmr\",\"in\":[0],\"id\":\"PUMP\",\"do\":\"stop\"}]}") == 0,
	      "tmr");
	msg("KNOB", "K", DASHIO_TASK_FROM_DEVICE, "30");
	OUT_IS("tmr start OFF 0\ntmr start FAN 30\ntmr stop PUMP 0\n");
	out[0] = '\0';
	msg("KNOB", "K", DASHIO_TASK_FROM_DEVICE, "0.5");
	OUT_IS("tmr start OFF 0\ntmr stop PUMP 0\n");
	out[0] = '\0';
	msg("KNOB", "K", DASHIO_TASK_FROM_DEVICE, "86401");
	OUT_IS("tmr start OFF 0\ntmr stop PUMP 0\n");

	/* The spec's staircase light */
	reset();
	CHECK(add("{\"trigger\":{\"type\":\"BTTN\",\"id\":\"STAIR\",\"from\":\"app\"},\"nodes\":["
		  "{\"op\":\"const\",\"value\":1},"
		  "{\"op\":\"call\",\"in\":[0,0],\"name\":\"beep\"},"
		  "{\"op\":\"set\",\"in\":[0,0],\"type\":\"BTTN\",\"id\":\"LIGHT\"},"
		  "{\"op\":\"tmr\",\"in\":[0],\"id\":\"OFF\",\"do\":\"start\"}]}") == 0,
	      "the stair button's task");
	CHECK(add("{\"trigger\":{\"type\":\"CLK\"},\"nodes\":["
		  "{\"op\":\"input\"},"
		  "{\"op\":\"match\",\"in\":[0],\"text\":\"OFF\"},"
		  "{\"op\":\"match\",\"in\":[0],\"text\":\"WAKE\"},"
		  "{\"op\":\"const\",\"value\":0},{\"op\":\"const\",\"value\":1},"
		  "{\"op\":\"call\",\"in\":[1,3],\"name\":\"beep\"},"
		  "{\"op\":\"set\",\"in\":[1,3],\"type\":\"BTTN\",\"id\":\"LIGHT\"},"
		  "{\"op\":\"call\",\"in\":[2,4],\"name\":\"beep\"},"
		  "{\"op\":\"set\",\"in\":[2,4],\"type\":\"BTTN\",\"id\":\"LIGHT\"},"
		  "{\"op\":\"tmr\",\"in\":[2],\"id\":\"OFF\",\"do\":\"start\"}]}") == 0,
	      "the stair clock's task");
	msg("BTTN", "STAIR", DASHIO_TASK_FROM_APP, "");
	OUT_IS("call beep 1 1\nset BTTN LIGHT 1\ntmr start OFF 0\n");
	out[0] = '\0';
	clock_due("OFF", "INT");
	OUT_IS("call beep 1 0\nset BTTN LIGHT 0\n");
	out[0] = '\0';
	clock_due("WAKE", "AT");
	OUT_IS("call beep 1 1\nset BTTN LIGHT 1\ntmr start OFF 0\n");
}

/* POSIX TZ strings, and their offsets against the host's libc, every 15 minutes for two years */
static void test_clock_tz(void)
{
	static const char *const good[] = {
		"",
		"UTC0",
		"NZST-12NZDT,M9.5.0,M4.1.0/3",
		"EST5EDT,M3.2.0,M11.1.0",
		"GMT0BST,M3.5.0/1,M10.5.0",
		"CET-1CEST,M3.5.0,M10.5.0/3",
		"AEST-10AEDT,M10.1.0,M4.1.0/3",
		"<+0545>-5:45",
		"LHST-10:30LHDT-11,M10.1.0,M4.1.0",
		"<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45",
		"XXX3YYY,J60/2,J300/2",
		"XXX3YYY,59,299",
	};
	static const char *const bad[] = {
		"NZST",
		"NZ-12",
		"NZST-12NZDT",
		"NZST-12NZDT,M13.1.0,M4.1.0",
		"NZST-25",
		"NZST-12NZDT,M9.6.0,M4.1.0",
		"NZST-12NZDT,M9.5.7,M4.1.0",
		"NZST-12NZDT,M9.5.0",
		"<+05-5",
		"NZST-12x",
		"NZST-12NZDT,J0,J100",
		"NZST-12NZDT,M9.5.0,M4.1.0/3:6",
	};
	struct dashio_task_clock_tz tz;

	/* Negative rule times (Greenland's): not every libc takes them, so checked here alone */
	CHECK(dashio_task_clock_tz_parse("<-02>2<-01>,M3.5.0/-1,M10.5.0/0", &tz) == 0 &&
		      tz.start.time_s == -3600 && tz.std_east == -7200 && tz.dst_east == -3600,
	      "negative rule times");
	CHECK(dashio_task_clock_tz_offset(&tz, 1767225600) == -7200 &&
		      dashio_task_clock_tz_offset(&tz, 1767225600 + 180 * 86400) == -3600,
	      "Greenland's winter and summer");
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(dashio_task_clock_tz_parse(bad[i], &tz) != 0, "%s parsed", bad[i]);
	}
	for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
		int err = dashio_task_clock_tz_parse(good[i], &tz);

		CHECK(err == 0, "%s didn't parse: %d", good[i], err);
		if (err != 0 || good[i][0] == '\0') {
			continue;
		}
		setenv("TZ", good[i], 1);
		tzset();
		int wrong = 0;
		const int64_t from = 1767225600; /* 2026-01-01 */

		for (int64_t t = from; t < from + 2 * 366 * 86400LL; t += 900) {
			time_t tt = (time_t)t;
			struct tm tm;

			localtime_r(&tt, &tm);
			if (tm.tm_gmtoff != dashio_task_clock_tz_offset(&tz, t) && wrong++ == 0) {
				printf("  %s at %lld: libc %ld, ours %d\n", good[i], (long long)t,
				       (long)tm.tm_gmtoff, dashio_task_clock_tz_offset(&tz, t));
			}
		}
		CHECK(wrong == 0, "%s: %d offsets differ from libc's", good[i], wrong);
	}
	unsetenv("TZ");
	tzset();
}

/* When an alert is next due: days, the same second, daylight saving's two changes */
static void test_clock_next(void)
{
	struct dashio_task_clock_tz nz;
	const int64_t tue_0630 = 1798479000; /* Tuesday 2026-12-29 06:30 NZDT */
	const uint8_t weekdays = 0x1f;

	CHECK(dashio_task_clock_tz_parse("NZST-12NZDT,M9.5.0,M4.1.0/3", &nz) == 0, "NZ");
	CHECK(dashio_task_clock_next_at(&nz, 6 * 3600 + 1800, weekdays, tue_0630 - 1) == tue_0630,
	      "just before");
	CHECK(dashio_task_clock_next_at(&nz, 6 * 3600 + 1800, weekdays, tue_0630) ==
		      tue_0630 + 86400,
	      "at the second: the next day");
	CHECK(dashio_task_clock_next_at(&nz, 6 * 3600 + 1800, weekdays, 1798740000) == 1798997400,
	      "Friday after it: Monday");
	CHECK(dashio_task_clock_next_at(&nz, 6 * 3600 + 1800, 0x60, tue_0630) == 1798824600,
	      "weekends: Saturday 2027-01-02");
	CHECK(dashio_task_clock_next_at(&nz, 6 * 3600 + 1800, 0x40, tue_0630) == 1798911000,
	      "Sundays: 2027-01-03");
	CHECK(dashio_task_clock_next_at(&nz, 6 * 3600 + 1800, 0, tue_0630) == -1, "no days");

	/* 02:30 on 5 April 2026 comes twice: due the first time, and not again that day */
	CHECK(dashio_task_clock_next_at(&nz, 2 * 3600 + 1800, 0x7f, 1775309400 - 3600) ==
		      1775309400,
	      "the first 02:30");
	CHECK(dashio_task_clock_next_at(&nz, 2 * 3600 + 1800, 0x7f, 1775309400) == 1775399400,
	      "not the second 02:30: the next day's");
	/* 02:30 on 27 September 2026 is skipped: due when the clock jumps past it */
	CHECK(dashio_task_clock_next_at(&nz, 2 * 3600 + 1800, 0x7f, 1790424000) == 1790431200,
	      "the skipped 02:30");

	/* UTC: midnight */
	struct dashio_task_clock_tz utc;

	CHECK(dashio_task_clock_tz_parse("", &utc) == 0, "UTC");
	CHECK(dashio_task_clock_next_at(&utc, 0, 0x7f, 1767225600 - 1) == 1767225600, "midnight");
	CHECK(dashio_task_clock_next_at(&utc, 0, 0x7f, 1767225600) == 1767225600 + 86400,
	      "the next midnight");
}

/* The entries: fields, the table by ID, intervals, alerts, what's due, the replies' text */
static void test_clock_entries(void)
{
	static struct dashio_task_clock c;
	const struct dashio_task_clock_entry *due;
	char text[64];
	int err = 0;

	CHECK(dashio_task_clock_parse_time("06:30") == 23400, "06:30");
	CHECK(dashio_task_clock_parse_time("23:59:59") == 86399, "23:59:59");
	CHECK(dashio_task_clock_parse_time("24:00") < 0 &&
		      dashio_task_clock_parse_time("6:30") < 0 &&
		      dashio_task_clock_parse_time("06:30:5") < 0 &&
		      dashio_task_clock_parse_time("06-30") < 0,
	      "bad times");
	CHECK(dashio_task_clock_parse_days("01234") == 0x1f &&
		      dashio_task_clock_parse_days("60") == 0x41,
	      "days");
	CHECK(dashio_task_clock_parse_days("") < 0 && dashio_task_clock_parse_days("7") < 0 &&
		      dashio_task_clock_parse_days("00") < 0,
	      "bad days");
	CHECK(dashio_task_clock_parse_secs("1") == 1 &&
		      dashio_task_clock_parse_secs("86400") == 86400,
	      "secs");
	CHECK(dashio_task_clock_parse_secs("0") < 0 && dashio_task_clock_parse_secs("86401") < 0 &&
		      dashio_task_clock_parse_secs("1.5") < 0 &&
		      dashio_task_clock_parse_secs("") < 0,
	      "bad secs");
	CHECK(dashio_task_clock_id_ok("OFF") && !dashio_task_clock_id_ok("END") &&
		      !dashio_task_clock_id_ok("TZ") && !dashio_task_clock_id_ok("") &&
		      !dashio_task_clock_id_ok("TOOLONGID") && !dashio_task_clock_id_ok("A\tB") &&
		      !dashio_task_clock_id_ok("A\n") && dashio_task_clock_id_ok("pump 1"),
	      "IDs");

	dashio_task_clock_init(&c);
	/* Kept in order of ID */
	CHECK(dashio_task_clock_set_int(&c, "OFF", 120, false, 0, &err) != NULL, "OFF");
	CHECK(dashio_task_clock_set_int(&c, "BEAT", 10, true, 0, &err) != NULL, "BEAT");
	CHECK(dashio_task_clock_set_at(&c, "WAKE", 23400, 0x1f, -1, &err) != NULL, "WAKE");
	CHECK(c.count == 3 && strcmp(c.entries[0].id, "BEAT") == 0 &&
		      strcmp(c.entries[1].id, "OFF") == 0 && strcmp(c.entries[2].id, "WAKE") == 0,
	      "order");
	CHECK(dashio_task_clock_set_int(&c, "END", 10, true, 0, &err) == NULL && err == -EINVAL,
	      "a reserved ID");
	CHECK(dashio_task_clock_set_int(&c, "X", 0, true, 0, &err) == NULL && err == -EINVAL,
	      "0 seconds");
	CHECK(dashio_task_clock_set_at(&c, "X", 23400, 0, -1, &err) == NULL && err == -EINVAL,
	      "no days");

	/* The replies' text */
	dashio_task_clock_entry_text(&c.entries[0], 2500, text, sizeof(text));
	CHECK(strcmp(text, "INT\t10\tREPEAT\tRUN\t8") == 0, "BEAT: %s", text);
	dashio_task_clock_entry_text(&c.entries[1], 2500, text, sizeof(text));
	CHECK(strcmp(text, "INT\t120\tONCE\tSTOP\t0") == 0, "OFF: %s", text);
	dashio_task_clock_entry_text(&c.entries[2], 2500, text, sizeof(text));
	CHECK(strcmp(text, "AT\t06:30\t01234") == 0, "WAKE: %s", text);
	CHECK(dashio_task_clock_entry_text(&c.entries[2], 0, text, 8) < 0, "too small");

	/* No time yet: the alert isn't due; the REPEAT is every 10 s */
	CHECK(dashio_task_clock_wait_ms(&c, 0, -1) == 10000, "wait for BEAT");
	CHECK(dashio_task_clock_take_due(&c, 9999, -1) == NULL, "nothing at 9.999 s");
	due = dashio_task_clock_take_due(&c, 10000, -1);
	CHECK(due != NULL && strcmp(due->id, "BEAT") == 0, "BEAT at 10 s");
	CHECK(dashio_task_clock_take_due(&c, 10000, -1) == NULL, "once");
	CHECK(dashio_task_clock_wait_ms(&c, 10000, -1) == 10000, "and again in 10 s");

	/* ONCE: started, restarted from the full time, for another time, stopped */
	CHECK(dashio_task_clock_start(&c, "OFF", 0, 15000) == 0, "start OFF");
	CHECK(dashio_task_clock_start(&c, "OFF", 0, 60000) == 0, "restart OFF");
	CHECK(c.entries[1].due_ms == 180000, "from the full time");
	CHECK(dashio_task_clock_start(&c, "OFF", 5, 60000) == 0 && c.entries[1].due_ms == 65000,
	      "for 5 s this time");
	CHECK(c.entries[1].secs == 120, "the entry unchanged");
	CHECK(dashio_task_clock_start(&c, "WAKE", 0, 0) == -EINVAL, "an alert can't start");
	CHECK(dashio_task_clock_start(&c, "NONE", 0, 0) == -ENOENT, "no such entry");

	/* Falling behind: BEAT is due at 20 s, then 30 s; at 66 s, both are due, BEAT first */
	due = dashio_task_clock_take_due(&c, 66000, -1);
	CHECK(due != NULL && strcmp(due->id, "BEAT") == 0, "BEAT first by ID");
	due = dashio_task_clock_take_due(&c, 66000, -1);
	CHECK(due != NULL && strcmp(due->id, "OFF") == 0, "then OFF");
	CHECK(dashio_task_clock_take_due(&c, 66000, -1) == NULL, "BEAT once, not caught up");
	CHECK(!c.entries[1].running, "OFF stopped");
	CHECK(c.entries[0].due_ms == 76000, "BEAT 10 s on from now");
	CHECK(dashio_task_clock_stop(&c, "BEAT") == 0 &&
		      dashio_task_clock_wait_ms(&c, 66000, -1) == -1,
	      "nothing running");

	/* The time: WAKE in NZ time; a change of zone moves it */
	struct dashio_task_clock_tz nz;
	const int64_t tue_0630 = 1798479000;

	dashio_task_clock_tz_parse("NZST-12NZDT,M9.5.0,M4.1.0/3", &nz);
	dashio_task_clock_tz_set(&c, "NZST-12NZDT,M9.5.0,M4.1.0/3", &nz, tue_0630 - 60);
	CHECK(dashio_task_clock_wait_ms(&c, 66000, tue_0630 - 60) == 60000, "WAKE in a minute");
	CHECK(dashio_task_clock_take_due(&c, 66000, tue_0630 - 1) == NULL, "not yet");
	due = dashio_task_clock_take_due(&c, 66000, tue_0630);
	CHECK(due != NULL && strcmp(due->id, "WAKE") == 0, "WAKE at 06:30");
	CHECK(c.entries[2].due_utc == tue_0630 + 86400, "then tomorrow");
	/* The clock jumps forward two days: due once, then the next after now */
	due = dashio_task_clock_take_due(&c, 66000, tue_0630 + 2 * 86400 + 10);
	CHECK(due != NULL && c.entries[2].due_utc == tue_0630 + 3 * 86400, "no catching up");
	dashio_task_clock_time_set(&c, tue_0630);
	CHECK(c.entries[2].due_utc == tue_0630, "a time set at the second: due now");

	/* Changing an interval stops it; a REPEAT runs again from then */
	CHECK(dashio_task_clock_start(&c, "OFF", 0, 70000) == 0, "OFF running");
	CHECK(dashio_task_clock_set_int(&c, "OFF", 30, false, 71000, &err) != NULL &&
		      !c.entries[1].running,
	      "a changed ONCE stopped");
	CHECK(dashio_task_clock_set_int(&c, "BEAT", 5, true, 71000, &err) != NULL &&
		      c.entries[0].running && c.entries[0].due_ms == 76000,
	      "a changed REPEAT runs from now");

	/* Full, and removing */
	for (int i = c.count; i < CONFIG_DASHIO_TASK_CLOCK_ENTRIES; i++) {
		char id[8];

		snprintf(id, sizeof(id), "E%d", i);
		CHECK(dashio_task_clock_set_int(&c, id, 10, false, 0, &err) != NULL, "%s", id);
	}
	CHECK(dashio_task_clock_set_int(&c, "MORE", 10, false, 0, &err) == NULL && err == -ENOSPC,
	      "full");
	CHECK(dashio_task_clock_set_int(&c, "OFF", 60, false, 0, &err) != NULL,
	      "a change when full");
	CHECK(dashio_task_clock_del(&c, "OFF") == 0 && dashio_task_clock_find(&c, "OFF") == NULL &&
		      c.count == CONFIG_DASHIO_TASK_CLOCK_ENTRIES - 1,
	      "removed");
	CHECK(dashio_task_clock_del(&c, "OFF") == -ENOENT, "removed already");
	for (int i = 1; i < c.count; i++) {
		CHECK(strcmp(c.entries[i - 1].id, c.entries[i].id) < 0, "still in order");
	}
}

int main(void)
{
	test_refusals();
	test_spec_example();
	test_clk();
	test_message_types();
	test_ops();
	test_edges_and_filters();
	test_time_and_text();
	test_time_local();
	test_utf8();
	test_record();
	test_remote();
	test_switch_and_relay();
	test_clock_tasks();
	test_clock_tz();
	test_clock_next();
	test_clock_entries();
	printf("%d checks, %d failed\n", checks, failures);
	return failures != 0;
}
