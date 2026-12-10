/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include <dashio_internals.h>

#include "dashio_display_layout.h"

/* The control a message type is for: a Knob's dial, a Slider's bar and a TextBox's caption too */
static dashio_controls_t control_of(dashio_controls_t type)
{
	switch (type) {
	case DASHIO_CONTROL_KNOB_DIAL:
		return DASHIO_CONTROL_KNOB;
	case DASHIO_CONTROL_BAR:
		return DASHIO_CONTROL_SLIDER;
	case DASHIO_CONTROL_TEXT_CAPTION:
		return DASHIO_CONTROL_TEXT;
	default:
		return type;
	}
}

dashio_controls_t dashio_display_second_type(dashio_controls_t control_type)
{
	switch (control_type) {
	case DASHIO_CONTROL_KNOB:
		return DASHIO_CONTROL_KNOB_DIAL;
	case DASHIO_CONTROL_SLIDER:
		return DASHIO_CONTROL_BAR;
	case DASHIO_CONTROL_TEXT:
		return DASHIO_CONTROL_TEXT_CAPTION;
	default:
		return DASHIO_CONTROL_INVALID;
	}
}

const struct dashio_display_control *
dashio_display_layout_find(const struct dashio_display_layout *layout, dashio_controls_t type,
			   const char *control_id)
{
	if (control_id == NULL) {
		return NULL;
	}
	dashio_controls_t control_type = control_of(type);
	uint64_t hash = fnv1a_hash(control_id, strlen(control_id));

	for (uint16_t i = 0; i < layout->num_controls; i++) {
		const struct dashio_display_control *c = &layout->controls[i];

		if (c->id_hash == hash && c->type == control_type &&
		    strcmp(c->id, control_id) == 0) {
			return c;
		}
	}
	return NULL;
}
