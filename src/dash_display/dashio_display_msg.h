/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Decoding the messages a device sends to the Dash app, for the screen: the other direction from
 * the receive parser. No kernel calls, so the host test builds it alone.
 */

#ifndef DASHIO_DISPLAY_MSG_H
#define DASHIO_DISPLAY_MSG_H

#include <stddef.h>
#include <dashio_controls.h>

/*
 * Most fields after a message's control type. A message with more has the rest in its last field,
 * not split at its tabs.
 */
#define DASHIO_DISPLAY_MAX_FIELDS 16

/*
 * A message from the device, e.g. "\tdev1\tDIAL\tTEMP\t21.5\n": device_id "dev1", type
 * DASHIO_CONTROL_DIAL (type_name "DIAL"), fields "TEMP" and "21.5". For most controls, field 0 is
 * the control ID. The strings are in the buffer given to dashio_display_decode().
 */
struct dashio_display_msg {
	const char *device_id;
	const char *type_name;
	dashio_controls_t type; // DASHIO_CONTROL_INVALID for a type the receive parser doesn't know
	const char *fields[DASHIO_DISPLAY_MAX_FIELDS];
	size_t num_fields;
};

typedef void (*dashio_display_msg_fn)(const struct dashio_display_msg *msg, void *ctx);

/*
 * Decode buf, which holds one or more whole messages, calling fn for each. A PKG message is
 * unpacked: fn is called for each message in it, with the PKG's device ID. buf is changed: the
 * strings are split and unescaped in place, and buf[len] must have room for a terminating NUL. A
 * bad message is skipped.
 *
 * Returns the number of messages fn was called for.
 */
int dashio_display_decode(char *buf, size_t len, dashio_display_msg_fn fn, void *ctx);

#endif /* DASHIO_DISPLAY_MSG_H */
