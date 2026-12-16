/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* The network: up and down from Zephyr's connection manager, and the WiFi connection */

#ifndef DASHIO_NETWORK_H
#define DASHIO_NETWORK_H

#ifdef CONFIG_DASHIO_NETWORKING

#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>
#include <dashio_internals.h>
#ifdef CONFIG_DASHIO_WIFI
#include <zephyr/net/wifi_mgmt.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Follow the network (Zephyr's connection manager) and, with WiFi, its connection */
int dashio_net_init(void);

/* Whether an interface has an IP connection */
bool dashio_net_is_up(void);

#ifdef CONFIG_DASHIO_WIFI
/* Connect to WiFi with the stored credentials, retrying with backoff if it fails or drops. It
 * connects on the DCM's queue, so it can be called from any thread, whatever its stack. Starts
 * again from the shortest retry wait; -ECANCELED if WiFi is turned off. */
int dashio_wifi_start(void);

/* Turn WiFi on or off: off disconnects and stops reconnecting; on connects with the stored
 * credentials */
int dashio_wifi_set_enabled(bool enable);

int dashio_wifi_get_rssi(int *rssi_dbm);
#endif /* CONFIG_DASHIO_WIFI */

#ifdef __cplusplus
}
#endif

#endif /* CONFIG_DASHIO_NETWORKING */

#endif /* DASHIO_NETWORK_H */
