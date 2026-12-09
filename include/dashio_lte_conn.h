/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_LTE_CONN_H
#define DASHIO_LTE_CONN_H

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/sys/util.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The Dash server through an LTE modem (DASHIO_LTE_CONN). dashio_server.c drives it, as it does
 * WiFi MQTT (dashio_mqtt_conn.h): only one of the two is enabled at a time.
 */

/* Find the modem and start its driver; the modem powers up if LTE is enabled */
bool lte_conn_init(const char *username, const char *password);

/* Turn LTE on or off: off says OFFLINE, disconnects and powers the modem down, or (EG800G, with
 * an off time) leaves it asleep in PSM */
int dashio_lte_set_enabled(bool enable);

/* Power the modem down, from PSM too (flight mode): no power save */
void dashio_lte_power_down(void);

/* The longest LTE stays off between connections, for power save: dashio_lte_set_off_time() */
int dashio_lte_set_psm_off_time(uint32_t max_off_s);

/* End a hold after a permanent reject, and start the modem now if LTE is on */
int dashio_lte_retry(void);

/* Use a new Dash login: the modem restarts with it */
int dashio_lte_set_login(const char *username, const char *password);

bool dashio_lte_is_connected(void);

/* End the MQTT session and open it again: a new certificate is used */
void dashio_lte_reopen(void);

#if IS_ENABLED(CONFIG_DASHIO_CERT)
/* Connected, and logged in with the device's certificate (not the password) */
bool dashio_lte_cert_login(void);

/* Clear the password the modem holds, once the certificate login has worked */
void dashio_lte_forget_password(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_LTE_CONN_H */
