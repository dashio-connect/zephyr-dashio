/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The task engine: compiles a task's JSON into nodes and runs them. It calls nothing in the kernel
 * or the rest of the library: what it reads and does goes through struct dashio_task_io, so it
 * builds on the host too (tests/tasks_host). dashio_tasks.c is the library's side.
 */

#ifndef DASHIO_TASK_ENGINE_H
#define DASHIO_TASK_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <dashio_tasks.h>

#ifndef CONFIG_DASHIO_TASK_MAX_TASKS
#define CONFIG_DASHIO_TASK_MAX_TASKS 8
#endif
#ifndef CONFIG_DASHIO_TASK_MAX_NODES
#define CONFIG_DASHIO_TASK_MAX_NODES 64
#endif
#ifndef CONFIG_DASHIO_TASK_MAX_TASK_NODES
#define CONFIG_DASHIO_TASK_MAX_TASK_NODES 24
#endif
#ifndef CONFIG_DASHIO_TASK_TEXT_SIZE
#define CONFIG_DASHIO_TASK_TEXT_SIZE 1024
#endif
#ifndef CONFIG_DASHIO_TASK_MAX_TEXT_LEN
#define CONFIG_DASHIO_TASK_MAX_TEXT_LEN 64
#endif
#ifndef CONFIG_DASHIO_TASK_MEDIAN_FILTERS
#define CONFIG_DASHIO_TASK_MEDIAN_FILTERS 4
#endif
#ifndef CONFIG_DASHIO_TASK_RUN_TEXT_SIZE
#define CONFIG_DASHIO_TASK_RUN_TEXT_SIZE 512
#endif
#ifndef CONFIG_DASHIO_TASK_RUNS
#define CONFIG_DASHIO_TASK_RUNS 16
#endif
#ifndef CONFIG_DASHIO_TASK_TRACE_TEXT
#define CONFIG_DASHIO_TASK_TRACE_TEXT 16
#endif

#define DASHIO_TASK_ID_LEN     8 /* DASHIO_CONTROL_ID_LEN */
#define DASHIO_TASK_MAX_INPUTS 4
#define DASHIO_TASK_MAX_FIELDS 8 /* A trigger message's fields after the control ID */
#define DASHIO_TASK_MEDIAN_MAX 9
#define DASHIO_TASK_DEV_LEN    16 /* A device ID, for tasks between devices */
#define DASHIO_TASK_MAX_HOPS   4  /* A message with this hop count or more runs no task */
#define DASHIO_TASK_RUN_OUTS   32 /* The outputs a run's record has */

/* The spec's ERR codes */
enum dashio_task_err {
	DASHIO_TASK_ERR_JSON = 500,     /* Bad JSON, a field missing or of the wrong type */
	DASHIO_TASK_ERR_OP = 501,       /* Unknown or unsupported op */
	DASHIO_TASK_ERR_INPUTS = 502,   /* An input not before the node, or the wrong number */
	DASHIO_TASK_ERR_LIMITS = 503,   /* Too many tasks or nodes, or a text too long */
	DASHIO_TASK_ERR_DUPLICATE = 504, /* Two tasks with the same trigger */
	DASHIO_TASK_ERR_CALL = 505,     /* A call the device doesn't have */
	DASHIO_TASK_ERR_TRIGGER = 506,  /* A bad trigger */
	DASHIO_TASK_ERR_CTRL = 507,     /* A ctrl node the device can't read */
	DASHIO_TASK_ERR_SEND = 508,     /* A bad send */
	DASHIO_TASK_ERR_TMR = 509,      /* A bad tmr, or one on a device without the clock */
};

/* Control and message types a task knows: the first eight can be triggers */
enum dashio_task_ctrl {
	DASHIO_TASK_CTRL_NONE = 0,
	DASHIO_TASK_CTRL_BTTN,
	DASHIO_TASK_CTRL_SLDR,
	DASHIO_TASK_CTRL_KNOB,
	DASHIO_TASK_CTRL_TEXT,
	DASHIO_TASK_CTRL_SLCTR,
	DASHIO_TASK_CTRL_CLR,
	DASHIO_TASK_CTRL_DIAL,
	DASHIO_TASK_CTRL_DIR,
	DASHIO_TASK_CTRL_BAR,  /* SLDR's read-back */
	DASHIO_TASK_CTRL_KBDL, /* KNOB's dial */
	DASHIO_TASK_CTRL_TXTC, /* TEXT's caption */
	DASHIO_TASK_CTRL_CLK,  /* The virtual control: a schedule, or the clock (id "") */
	DASHIO_TASK_CTRL_COUNT,
};

/*
 * Where a run's message came from. A trigger's `from` is a mask: DEVICE and APP for the device's
 * own control (a command from another device counts as the app's), REMOTE for another device's.
 */
enum dashio_task_source {
	DASHIO_TASK_FROM_DEVICE = 1,
	DASHIO_TASK_FROM_APP = 2,
	DASHIO_TASK_FROM_CLK = 4,
	DASHIO_TASK_FROM_REMOTE = 8, /* Another device: its command, or its state */
};

struct dashio_task_trigger {
	uint8_t type; /* enum dashio_task_ctrl: a trigger type or CLK */
	uint8_t from; /* Mask of DASHIO_TASK_FROM_DEVICE and _APP, or _REMOTE */
	char id[DASHIO_TASK_ID_LEN + 1];
	char dev[DASHIO_TASK_DEV_LEN + 1]; /* Another device's ID; "" for the device's own */
	uint32_t every_s; /* CLK: every this many seconds, or 0 */
	int32_t at_s;     /* CLK: once a day at this many seconds past UTC midnight, or -1 */
	/* CLK with neither, and id "": the clock's task, run when one of its entries is due */
};

/*
 * A run's message: its type and fields after the control ID. NULL for a CLK schedule's run. A
 * command from another device has source APP | REMOTE: it runs `from` "app" tasks, and `source`
 * says "remote". The clock's run has source CLK, type CLK, and the entry's ID and kind.
 */
struct dashio_task_msg {
	uint8_t source; /* A mask of enum dashio_task_source */
	uint8_t type;   /* enum dashio_task_ctrl */
	uint8_t hops;   /* Its hop count: 0 but from another device */
	uint8_t field_count;
	const char *fields[DASHIO_TASK_MAX_FIELDS];
};

/* What a task reads and does, given by the library (or a test) */
struct dashio_task_io {
	/*
	 * A field of a control's current state into buf: its length, or negative if there's none.
	 * dev: another device's control, a remote trigger's last state; NULL for the device's own.
	 */
	int (*ctrl)(const char *dev, uint8_t type, const char *id, int field, char *buf,
		    size_t len);
	/* UTC seconds; false until the clock is set */
	bool (*now)(int64_t *utc);
	/* The clock's zone: its offset east of UTC at @p utc, in s. NULL: no clock (no `local`) */
	int32_t (*local_offset)(int64_t utc);
	int64_t (*uptime_ms)(void);
	void (*alarm)(const char *id, const char *title, const char *text);
	void (*log)(const char *id, int color, const char *text);
	/* hops: the state's hop count, as other devices receive it */
	void (*set)(uint8_t type, const char *id, const struct dashio_task_value *value,
		    uint8_t hops);
	void (*store)(const char *id, const char *line, const char *name, int color, char axis,
		      float value);
	/* The index of a call by name, or negative */
	int (*call_find)(const char *name);
	void (*call)(int index, const struct dashio_task_value *args, size_t count);
	/*
	 * Tasks between devices: a command to another device's control, with its hop count. value
	 * NULL: a button press. NULL: the device doesn't have them (no `dev`, no `send`).
	 */
	void (*send)(const char *dev, uint8_t type, const char *id,
		     const struct dashio_task_value *value, uint8_t hops);
	/* The device's own ID, which `dev` mustn't be; NULL: not checked */
	const char *(*device_id)(void);
	/*
	 * The clock: start (for secs this time, 0 for the entry's own) or stop the interval id.
	 * NULL: the device has no clock (no clock trigger, no `tmr`).
	 */
	void (*timer)(const char *id, bool start, uint32_t secs);
};

/* A compiled node. Its state is kept between runs, and cleared when the task is loaded. */
struct dashio_task_node {
	uint8_t op;
	uint8_t input_count;
	uint8_t in[DASHIO_TASK_MAX_INPUTS];
	uint8_t kind;   /* Per op: msg filter, ctrl type, edge, time part, gate mode, axis */
	int8_t field;   /* input and ctrl: the field; round: dp; median: n; time: 1 local */
	int16_t extra;  /* color (-1: not given), call index, median window */
	uint16_t str1;  /* Texts: offsets into the set's text + 1 (0: none); ctrl, send: str2 dev */
	uint16_t str2;
	uint16_t str3;
	float p1;
	float p2;
	float reset;
	union {
		bool on; /* Comparisons with a reset */
		struct {
			bool seen;
			bool truth;
			uint8_t type;
			float number;
			uint32_t text_hash;
		} edge;
		struct {
			uint8_t count;
			uint8_t next;
		} median;
		struct {
			bool started;
			bool pending;
			float last;       /* The last sample */
			float last_sent;  /* The last value passed */
			float noise;      /* < 0: not yet estimated */
			float band;
			float counter_s;  /* The rate limit's counter */
			int64_t at_ms;    /* When the counter was last brought up to date */
		} gate;
		struct {
			bool passed;
			int64_t at_ms;
		} rate;
	} state;
};

struct dashio_task {
	struct dashio_task_trigger trigger;
	uint16_t first; /* Its first node in the set */
	uint8_t count;
};

/* All of the device's tasks */
struct dashio_task_set {
	struct dashio_task tasks[CONFIG_DASHIO_TASK_MAX_TASKS];
	uint8_t task_count;
	uint16_t node_count;
	uint16_t text_used;
	uint8_t median_count;
	struct dashio_task_node nodes[CONFIG_DASHIO_TASK_MAX_NODES];
	char text[CONFIG_DASHIO_TASK_TEXT_SIZE];
	float median[CONFIG_DASHIO_TASK_MEDIAN_FILTERS][DASHIO_TASK_MEDIAN_MAX];
};

void dashio_task_set_clear(struct dashio_task_set *set);

/*
 * Compile a task's JSON (changed in place) and add it to the set: 0, or an enum dashio_task_err.
 * A task that fails leaves the set as it was.
 */
int dashio_task_add(struct dashio_task_set *set, char *json, size_t len,
		    const struct dashio_task_io *io);

/*
 * After the last task: 0, or ERR 507 if a ctrl node reads another device's control that isn't one
 * of the set's remote triggers
 */
int dashio_task_set_check(const struct dashio_task_set *set);

/*
 * The task triggered by a message of this type for this control (dev NULL: own), or -1. The
 * clock's task: CLK with id "".
 */
int dashio_task_find(const struct dashio_task_set *set, const char *dev, uint8_t msg_type,
		     const char *id);

struct dashio_task_record;

/*
 * Run a task. msg is NULL for a CLK schedule's run. One with DASHIO_TASK_MAX_HOPS or more runs
 * nothing. rec, if not NULL, gets the run (struct dashio_task_record, below).
 */
void dashio_task_run(struct dashio_task_set *set, int index, const struct dashio_task_msg *msg,
		     const struct dashio_task_io *io, struct dashio_task_record *rec);

/* ---- What happened: the record of recent runs, and each task's last, node by node ---- */

/* What an output did in a run */
enum dashio_task_out {
	DASHIO_TASK_OUT_FALSE = 0, /* Its first input wasn't true */
	DASHIO_TASK_OUT_ACTED = 1,
	DASHIO_TASK_OUT_NOTHING = 2, /* An input gave nothing */
	DASHIO_TASK_OUT_UNUSABLE = 3 /* A value it couldn't use */
};

struct dashio_task_run_rec {
	int64_t ms;   /* Uptime */
	int64_t utc;  /* -1: the clock wasn't set */
	uint64_t out; /* 2 bits for each output, an enum dashio_task_out, the first in bits 0-1 */
	const char *source; /* As the source and msg nodes give them */
	const char *msg;
	uint8_t task;
	uint8_t hops;
	uint8_t out_count;
	bool stopped; /* At the hop limit: it did nothing */
};

struct dashio_task_trace_value {
	uint8_t type; /* enum dashio_task_value_type */
	float number;
	char text[CONFIG_DASHIO_TASK_TRACE_TEXT + 1];
};

struct dashio_task_record {
	struct dashio_task_run_rec runs[CONFIG_DASHIO_TASK_RUNS > 0 ? CONFIG_DASHIO_TASK_RUNS : 1];
	uint16_t next;  /* Where the next run goes */
	uint16_t count; /* Runs kept */
	struct {
		int64_t ms;
		int64_t utc;
		bool ran;
	} last[CONFIG_DASHIO_TASK_MAX_TASKS];
	/* Each task's last run, by node in the set */
	struct dashio_task_trace_value values[CONFIG_DASHIO_TASK_MAX_NODES];
};

/* Forget every run: at start-up, and when another set of tasks goes live */
void dashio_task_record_clear(struct dashio_task_record *rec);

/*
 * The RUNS request's reply into buf: the runs, oldest first, as many of the newest as fit. Its
 * length, or -ENOMEM if not even none fit. now_utc < 0: the clock isn't set.
 */
int dashio_task_runs_json(const struct dashio_task_record *rec, int64_t now_ms, int64_t now_utc,
			  char *buf, size_t len);

/* The TRACE request's reply for a task into buf: its length, -EINVAL (no such task) or -ENOMEM */
int dashio_task_trace_json(const struct dashio_task_set *set, const struct dashio_task_record *rec,
			   int task, char *buf, size_t len);

/* The trigger type a message type belongs to (BAR: SLDR), or NONE */
uint8_t dashio_task_trigger_type(uint8_t msg_type);

const char *dashio_task_ctrl_name(uint8_t type);
int dashio_task_ctrl_parse(const char *name);

/* A value as a number: a number, or text that is one whole. False otherwise. */
bool dashio_task_value_number(const struct dashio_task_value *v, float *f);

/* The ops this engine has, for REQUEST INFO */
const char *dashio_task_op_name(int index);

#endif /* DASHIO_TASK_ENGINE_H */
