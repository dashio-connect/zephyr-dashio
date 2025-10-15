/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

 #include "dashio_controls.h"
#include "dashio_controls_lookup.c" // Gperf Generated file

dashio_controls_t parse_dashio_control(const char *str)
{
	if (!str) {
		return DASHIO_CONTROL_INVALID;
	}

	const struct dashio_control_lookup *result = in_word_set(str, strlen(str));
	return result ? (dashio_controls_t)result->cmd_id : DASHIO_CONTROL_INVALID;
}
