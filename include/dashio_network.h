
#ifdef CONFIG_DASHIO_NETWORKING

#ifndef DASHIO_NETWORK_H
#define DASHIO_NETWORK_H

#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>

#ifdef CONFIG_DASHIO_WIFI
#include <zephyr/net/wifi_mgmt.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef CONFIG_DASHIO_NETWORKING

typedef enum {
    DASHIO_NET_CONNECTED,
    DASHIO_NET_DISCONNECTED,
    DASHIO_NET_ERROR
} dashio_net_event_t;

typedef void (*dashio_net_event_cb_t)(dashio_net_event_t event);

static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb,
                                   uint64_t mgmt_event, struct net_if *iface);

int dashio_net_init(dashio_net_event_cb_t callback);

#ifdef CONFIG_DASHIO_WIFI
int dashio_wifi_connect(const char *ssid, const char *psk);
#endif /* CONFIG_DASHIO_WIFI */

#ifdef CONFIG_DASHIO_ETHERNET
int dashio_ethernet_init(void);
#endif /* CONFIG_DASHIO_ETHERNET */

#ifdef CONFIG_MDNS_RESPONDER
// Initialize mDNS responder with hostname
int dashio_mdns_init(const char *hostname);

// Add DashIO service (simplified)
int dashio_mdns_add_dashio_service(const char *instance_name, uint16_t tcp_port);

// Generic service advertisement
int dashio_mdns_advertise_service(const char *service_name, const char *service_type,
                                  uint16_t port, const char *txt_records[], int txt_count);

// Configuration functions (call before connecting to WiFi)
void dashio_mdns_set_port(uint16_t port);
void dashio_mdns_set_instance_name(const char *instance_name);
void dashio_mdns_set_hostname(const char *hostname);

// Stop mDNS service
int dashio_mdns_stop_service(void);
#endif

#endif /* CONFIG_DASHIO_NETWORKING */

#ifdef __cplusplus
}
#endif

#endif // DASHIO_NETWORK_H

#endif // CONFIG_DASHIO_NETWORKING