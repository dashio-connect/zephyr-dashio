/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MQTT_CONN_H
#define MQTT_CONN_H

#pragma once

#include <zephyr/sys/byteorder.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MQTT_CONN_PRIORITY 5

/* Configure the MQTT client and start its threads. It connects once the network is up. */
bool mqtt_conn_init(const char *username, const char *password);

/* Tell MQTT the network has come up or gone down */
void dashio_mqtt_network(bool up);

/* Turn MQTT on or off: off disconnects from the Dash server and stays off */
int dashio_mqtt_set_enabled(bool enable);

/* Use a new Dash login: disconnects, then reconnects with it */
int dashio_mqtt_set_login(const char *username, const char *password);

bool dashio_mqtt_is_connected(void);

/* Don't wait out the reconnect backoff: try now (an alarm is waiting) */
void dashio_mqtt_retry_now(void);

/* End the session and start another at once: a new certificate is used, even within an hour of a
 * refused one */
void dashio_mqtt_restart(void);

#if IS_ENABLED(CONFIG_DASHIO_CERT)
/* Connected, and logged in with the device's certificate (not the password) */
bool dashio_mqtt_cert_login(void);

/* Clear the password the client holds, once the certificate login has worked */
void dashio_mqtt_forget_password(void);
#endif

int dashio_mqtt_subscribe_topic(const char *topic);

#ifdef __cplusplus
}
#endif

#endif // MQTT_CONN_H
