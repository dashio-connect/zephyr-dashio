/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifdef CONFIG_DASHIO_NETWORKING

#ifndef DASHIO_NETWORK_H
#define DASHIO_NETWORK_H

#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>
#include <dashio_internals.h>
#ifdef CONFIG_DASHIO_WIFI
#include <zephyr/net/wifi_mgmt.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef CONFIG_DASHIO_NETWORKING

/* Follow the network (Zephyr's connection manager) and, with WiFi, its connection */
int dashio_net_init(void);

/* Whether an interface has an IP connection */
bool dashio_net_is_up(void);

#ifdef CONFIG_DASHIO_WIFI
/* Connect to WiFi with the stored credentials, retrying with backoff if it fails or drops */
int dashio_wifi_start(void);

/* Connect to this WiFi network now */
int dashio_wifi_connect(const char *ssid, const char *psk);

/* Turn WiFi on or off: off disconnects and stops reconnecting; on connects with the stored
 * credentials */
int dashio_wifi_set_enabled(bool enable);
int dashio_wifi_get_rssi(int *rssi_dbm);
#endif /* CONFIG_DASHIO_WIFI */

#ifdef CONFIG_DASHIO_ETHERNET
int dashio_ethernet_init(void);
#endif /* CONFIG_DASHIO_ETHERNET */

#ifdef CONFIG_DASHIO_TCP
#endif /* CONFIG_DASHIO_TCP */

#endif /* CONFIG_DASHIO_NETWORKING */

#ifdef __cplusplus
}
#endif

#endif // DASHIO_NETWORK_H

#endif // CONFIG_DASHIO_NETWORKING
