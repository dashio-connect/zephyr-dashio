/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_SERIAL_CONN_H
#define DASHIO_SERIAL_CONN_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SERIAL_CONN_PRIORITY 5

/* Start the serial connection on the dashio-serial UART */
bool serial_conn_init(void);

/* dashio_serial_enable(): off drops what's received and what's sent */
int serial_set_enabled(bool enable);

bool serial_is_enabled(void);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_SERIAL_CONN_H */
