/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The device's own screen (CONFIG_DASHIO_DISPLAY): a connection like BLE or serial, that shows
 * the layout. It talks to the rest of the library only in DashIO messages.
 */

#ifndef DASHIO_DISPLAY_CONN_H
#define DASHIO_DISPLAY_CONN_H

#include <stdbool.h>
#include <stddef.h>
#include <dashio_internals.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Start the screen's connection: called from dashio_init(), after the device ID is known */
bool dashio_display_conn_init(void);

/*
 * Send the library a message from the screen, as the Dash app would: body is the message without
 * the device ID and newline, e.g. "STATUS" or "BTTN\tHEATER". It's taken as received on the
 * screen's connection, so the application's handlers run as they do for the app.
 */
int dashio_display_send(const char *body);

/* The screen's connection, to address a message to it alone */
const dashio_connection_t *dashio_display_conn(void);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_DISPLAY_CONN_H */
