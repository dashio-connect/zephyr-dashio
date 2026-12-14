/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The display gallery on the device's screen: config_1.c64's controls, showing the values
 * gallery.py gives them (src/values.inc), to compare with the Dash app's screenshots of the same.
 */

#include <dashio.h>

int main(void)
{
	if (!dashio_init("DisplayGallery", "Display gallery")) {
		return 0;
	}
#include "values.inc"
	return 0;
}
