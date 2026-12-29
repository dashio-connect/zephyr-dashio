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
 * graph point, or a function in the firmware. docs/tasks.md describes it.
 */

#ifndef DASHIO_TASKS_H
#define DASHIO_TASKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

/**
 * @brief Replace the device's tasks with tasks from the firmware
 *
 * As an upload from the app does: all of them or none, each checked as the app's are, stored,
 * and run from then on. They survive a restart, and a later upload from the app replaces them.
 * An upload under way is stopped. For tasks the device ships with, load them only when it has
 * none (dashio_task_count() is 0 after dashio_init()), so the user's changes are kept.
 *
 * Call it after dashio_init(), from any thread. It waits while the tasks are stored.
 *
 * @param tasks The tasks' JSON, as the app sends them; the caller keeps them
 * @param count How many; 0 removes every task
 * @param err_code If not NULL, the ERR code the app would have been sent: 0, a task's refusal
 *	(500-508), or 301 if storing failed
 * @return 0; -EINVAL for a task refused; -E2BIG for too many tasks, or one too long or too
 *	big; -EAGAIN before dashio_init(); or a settings error
 */
int dashio_tasks_load(const char *const *tasks, size_t count, int *err_code);

/**
 * @name The clock's entries, from the firmware (CONFIG_DASHIO_TASK_CLOCK)
 *
 * As the app's TMR messages do (docs/tasks.md, "The clock"): alerts at a time of day on chosen
 * weekdays, and intervals, kept in settings and changed by the app later. A device that only the
 * bus reaches gets its entries this way, with its tasks from dashio_tasks_load(). For entries the
 * device ships with, set them only when it has none (dashio_tasks_clock_count() is 0 after
 * dashio_init()), so the user's changes are kept.
 *
 * Call them after dashio_init(), from any thread: they run on the library's queue, and wait. An
 * entry's ID is 1 to 8 characters, not a TMR word (SET, DEL, START, STOP, TZ, END, FAIL).
 * Each returns 0, -EINVAL for a field that's wrong, or -EAGAIN before dashio_init().
 * @{
 */

/**
 * @brief Add an alert, or change the entry with that ID
 *
 * @param id   The entry's ID
 * @param time `HH:MM` or `HH:MM:SS`, in the clock's time zone (UTC without one)
 * @param days The weekdays as digits, 0 Monday to 6 Sunday: `"01234"` is Monday to Friday
 * @return As above, or -ENOSPC when the clock is full (CONFIG_DASHIO_TASK_CLOCK_ENTRIES)
 */
int dashio_tasks_clock_set_alert(const char *id, const char *time, const char *days);

/**
 * @brief Add an interval, or change the entry with that ID
 *
 * A change stops it; then a repeating one runs again from now, and one that runs once waits to
 * be started (dashio_tasks_clock_start(), or a task's tmr output).
 *
 * @param id      The entry's ID
 * @param seconds 1 to 86400
 * @param repeat  true to run all the time, false for a delay that runs once when started
 * @return As above, or -ENOSPC when the clock is full
 */
int dashio_tasks_clock_set_interval(const char *id, uint32_t seconds, bool repeat);

/**
 * @brief Remove an entry
 *
 * @return As above, or -ENOENT if there's none with that ID
 */
int dashio_tasks_clock_delete(const char *id);

/**
 * @brief Start an interval, as a task's tmr output does: again from the full time if it's running
 *
 * @param id      The entry's ID
 * @param seconds For this time only, 1 to 86400; 0 for the entry's own
 * @return As above (-EINVAL for an alert), or -ENOENT if there's none with that ID
 */
int dashio_tasks_clock_start(const char *id, uint32_t seconds);

/**
 * @brief Stop an interval
 *
 * @return As dashio_tasks_clock_start()
 */
int dashio_tasks_clock_stop(const char *id);

/**
 * @brief Set the clock's time zone, for its alerts
 *
 * @param zone A POSIX TZ string, with the rules for daylight saving if it has any
 *	(`"NZST-12NZDT,M9.5.0,M4.1.0/3"`); `""` for UTC
 */
int dashio_tasks_clock_set_zone(const char *zone);

/** @brief How many entries the clock has: -EAGAIN before dashio_init() */
int dashio_tasks_clock_count(void);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_TASKS_H */
