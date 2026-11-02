/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_LTE_CONN_H
#define DASHIO_LTE_CONN_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The Dash server through an LTE modem (DASHIO_LTE_CONN). dashio_server.c drives it, as it does
 * WiFi MQTT (dashio_mqtt_conn.h): only one of the two is enabled at a time.
 */

/* Find the modem and start its driver; the modem powers up if LTE is enabled */
bool lte_conn_init(const char *username, const char *password);

/* Turn LTE on or off: off says OFFLINE, disconnects and powers the modem down */
int dashio_lte_set_enabled(bool enable);

/* End a hold after a permanent reject, and start the modem now if LTE is on */
int dashio_lte_retry(void);

/* Use a new Dash login: the modem restarts with it */
int dashio_lte_set_login(const char *username, const char *password);

bool dashio_lte_is_connected(void);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_LTE_CONN_H */
