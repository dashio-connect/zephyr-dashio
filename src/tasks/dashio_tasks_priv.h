/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Between dashio_tasks.c and the clock's side, dashio_tasks_clock.c. Both on the DCM's queue. */

#ifndef DASHIO_TASKS_PRIV_H
#define DASHIO_TASKS_PRIV_H

#include <stdbool.h>
#include <stdint.h>

/* Run the clock's task, if there is one, for the entry @p id that's due (@p kind "AT", "INT") */
void dashio_tasks_run_clock(const char *id, const char *kind);

/* The clock's time zone's offset east of UTC at @p utc, in seconds: the time node's local time */
int32_t dashio_tasks_clock_offset(int64_t utc);

/* The clock's entries from settings, from dashio_tasks_init() */
void dashio_tasks_clock_init(void);

/* The tmr output: start (for secs this time, 0 for its own) or stop interval @p id */
void dashio_tasks_clock_timer(const char *id, bool start, uint32_t secs);

#endif /* DASHIO_TASKS_PRIV_H */
