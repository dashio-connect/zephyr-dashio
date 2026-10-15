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

int dashio_mqtt_subscribe_topic(const char *topic);

#ifdef __cplusplus
}
#endif

#endif // MQTT_CONN_H
