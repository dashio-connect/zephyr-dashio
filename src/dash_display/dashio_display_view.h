/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* The screen's views: called only from the screen's thread, which owns LVGL */

#ifndef DASHIO_DISPLAY_VIEW_H
#define DASHIO_DISPLAY_VIEW_H

#include <stdbool.h>
#include <stdint.h>

#include "dashio_display_msg.h"

/* Set up the screen and show the first view. 0, or -ENODEV if there's no display. */
int dashio_display_view_init(void);

/*
 * Turn the screen off (display_blanking_on()) or on. While it's off LVGL doesn't draw, and a tap
 * or key only wakes it: the controls don't get it.
 */
void dashio_display_view_sleep(bool sleep);

/* Show a view, by its index in the layout, with its controls' last values */
void dashio_display_view_show(uint16_t index);

/* Show the view step views on (negative: back), wrapping around */
void dashio_display_view_next(int step);

/* Show a message from the device on the control it's for, if that's on the screen */
void dashio_display_view_msg(const struct dashio_display_msg *msg);

/*
 * Run LVGL, and do what a tap asked for (another view, a Menu's controls): returns the
 * milliseconds until it next needs to run
 */
uint32_t dashio_display_view_run(void);

#endif /* DASHIO_DISPLAY_VIEW_H */
