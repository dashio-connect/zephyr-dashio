/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_DISPLAY_TEXT_H
#define DASHIO_DISPLAY_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "dashio_display_layout.h"

/*
 * A TextBox's text as the Dash app shows it, by the box's format (TextBoxControl's DrawText):
 * - NUM: the number at the box's precision; with precision off, as Swift prints a Double
 *   ("42.5", "42.0"); nothing if it isn't a number. *units is set when the units follow it.
 * - DATETIME, DTLONG: an ISO 8601 date and time, date or time, as "21 Oct 2021 at 9:21:55 PM"
 *   (long: "21 October 2021 at 9:21:55 PM UTC+13"), in the screen's time zone, offset_min ahead
 *   of UTC; one without a zone is shown as it is. Anything else as it came.
 * - INTVL: whole seconds as "0 hrs : 3 mins : 51 secs" (the hours at most 23).
 * - SUBS: each of the box's substitutions made, in turn.
 * - NONE, LOG: as it came.
 */
void dashio_display_text_format(char *buf, size_t size, const char *raw,
				const struct dashio_display_text *p, int32_t offset_min,
				bool *units);

/*
 * An ISO 8601 date and time ("2026-12-15T08:56:00Z"), as seconds since 1970 UTC; one without a
 * zone is taken as UTC. False for anything else, a date or a time alone included.
 */
bool dashio_display_text_epoch(const char *iso, int64_t *secs);

/*
 * A time, seconds since 1970 UTC, as the app's NiceDateTime shows it in the screen's time zone:
 * a long date and a medium time, "15 December 2026 at 8:56:05 AM" (an Event Log's events), or
 * without the seconds, a short time (where a scrolled Time Graph starts)
 */
void dashio_display_text_nice_time(char *buf, size_t size, int64_t secs, int32_t offset_min,
				   bool seconds);

#endif /* DASHIO_DISPLAY_TEXT_H */
