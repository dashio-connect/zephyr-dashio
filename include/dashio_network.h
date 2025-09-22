#ifndef DASHIO_NETWORK_H
#define DASHIO_NETWORK_H

#ifdef CONFIG_DASHIO_NETWORKING

#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>

#ifdef CONFIG_DASHIO_WIFI
#include <zephyr/net/wifi_mgmt.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef CONFIG_DASHIO_NETWORKING

static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb,
                                  uint32_t mgmt_event, struct net_if *iface);

int dashio_net_init(dashio_net_event_cb_t callback);

#ifdef CONFIG_DASHIO_WIFI
int dashio_wifi_connect(const char *ssid, const char *psk);
#endif /* CONFIG_DASHIO_WIFI */

#ifdef CONFIG_DASHIO_ETHERNET
int dashio_ethernet_init(void);

#endif /* CONFIG_DASHIO_ETHERNET */

#endif /* CONFIG_DASHIO_NETWORKING */

#ifdef __cplusplus
}
#endif

#endif // CONFIG_DASHIO_NETWORKING
#endif // DASHIO_NETWORK_H