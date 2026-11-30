/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * The task engine on the host (run.sh): compiling, refusals, each op, and the spec's examples.
 * Outputs are recorded as lines of text in `out`.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static int io_ctrl(uint8_t type, const char *id, int field, char *buf, size_t len)
{
	if (ctrl_state[0] == '\0') {
		return -1;
	}
	return snprintf(buf, len, "%s", ctrl_state);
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

static void io_set(uint8_t type, const char *id, const struct dashio_task_value *v)
{
	if (v->type == DASHIO_TASK_NUMBER) {
		record("set %s %s %g", dashio_task_ctrl_name(type), id, (double)v->number);
	} else {
		record("set %s %s '%s'", dashio_task_ctrl_name(type), id, v->text);
	}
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

static const struct dashio_task_io io = {
	.ctrl = io_ctrl,
	.now = io_now,
	.uptime_ms = io_uptime,
	.alarm = io_alarm,
	.log = io_log,
	.set = io_set,
	.store = io_store,
	.call_find = io_call_find,
	.call = io_call,
};

static struct dashio_task_set set;

static int add(const char *json)
{
	char buf[4096];

	snprintf(buf, sizeof(buf), "%s", json);
	return dashio_task_add(&set, buf, strlen(buf), &io);
}

static void reset(void)
{
	dashio_task_set_clear(&set);
	out[0] = '\0';
	uptime_now = 0;
	utc_now = -1;
	ctrl_state[0] = '\0';
}

/* Run the task for a message: fields separated by '|' */
static void msg(const char *type, const char *id, uint8_t source, const char *fields)
{
	static char copy[256];
	struct dashio_task_msg m = {.source = source, .type = (uint8_t)dashio_task_ctrl_parse(type)};
	int index = dashio_task_find(&set, m.type, id);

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
			dashio_task_run(&set, index, &m, &io);
		}
	}
}

static void clk(const char *id)
{
	dashio_task_run(&set, dashio_task_find(&set, DASHIO_TASK_CTRL_CLK, id), NULL, &io);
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
		{"{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"at\":\"24:00\"},\"nodes\":[{\"op\":"
		 "\"input\"}]}",
		 DASHIO_TASK_ERR_TRIGGER},
		{"{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"at\":\"6:00\"},\"nodes\":[{\"op\":"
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
	CHECK(add("{\"trigger\":{\"type\":\"CLK\",\"id\":\"C\",\"at\":\"06:30:15\"},\"nodes\":[{"
		  "\"op\":\"const\",\"value\":1}]}") == 0 &&
		      set.tasks[2].trigger.at_s == 6 * 3600 + 30 * 60 + 15,
	      "at");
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

int main(void)
{
	test_refusals();
	test_spec_example();
	test_clk();
	test_message_types();
	test_ops();
	test_edges_and_filters();
	test_time_and_text();
	printf("%d checks, %d failed\n", checks, failures);
	return failures != 0;
}
