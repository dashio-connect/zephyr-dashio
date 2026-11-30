/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file dashio_tasks.h
 * @brief Tasks (CONFIG_DASHIO_TASKS): per-control logic the Dash app provisions
 *
 * A task runs each time its control's state is sent, or a message for it arrives from the app,
 * or on a CLK schedule, and acts: an alarm, an event log entry, another control's state, a time
 * graph point, or a function in the firmware. The specification is dash_docs
 * `Tasks/DashIO_Tasks.md`; docs/tasks.md describes this library's side.
 */

#ifndef DASHIO_TASKS_H
#define DASHIO_TASKS_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __ZEPHYR__
#include <zephyr/sys/iterable_sections.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** What a task's node gave: a number, a string, or nothing */
enum dashio_task_value_type {
	DASHIO_TASK_NOTHING = 0,
	DASHIO_TASK_NUMBER,
	DASHIO_TASK_TEXT,
};

/** A value passed to a call: text is valid only during the call */
struct dashio_task_value {
	enum dashio_task_value_type type;
	float number;     /**< DASHIO_TASK_NUMBER */
	const char *text; /**< DASHIO_TASK_TEXT */
};

/**
 * @brief A function a task's `call` output runs, with the values of the node's inputs
 *
 * Runs on the library's work queue: keep it short, and hand longer work to a thread of your own.
 */
typedef void (*dashio_task_call_fn)(const struct dashio_task_value *args, size_t count);

/** @cond INTERNAL */
struct dashio_task_call {
	const char *name;
	dashio_task_call_fn fn;
};
/** @endcond */

#ifdef __ZEPHYR__
/**
 * @brief Make a function available to tasks' `call` outputs, by name
 *
 * The Dash app lists the names the device has (REQUEST INFO). At file scope:
 * @code
 * static void pump_on(const struct dashio_task_value *args, size_t count) { ... }
 * DASHIO_TASK_CALL_DEFINE(pump_on, pump_on);
 * @endcode
 *
 * @param _name The name a task uses, as a C identifier
 * @param _fn A dashio_task_call_fn
 */
#define DASHIO_TASK_CALL_DEFINE(_name, _fn)                                                        \
	static const STRUCT_SECTION_ITERABLE(dashio_task_call, dashio_task_call_##_name) = {       \
		.name = #_name, .fn = (_fn)}
#endif

/**
 * @brief How many tasks are loaded
 */
int dashio_task_count(void);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_TASKS_H */
