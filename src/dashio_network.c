// dashio_network.c
#include "dashio_network.h"

#ifdef CONFIG_DASHIO_NETWORKING

#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>

#ifdef CONFIG_DASHIO_WIFI
#include <zephyr/net/wifi_mgmt.h>
#endif

static dashio_net_event_cb_t net_event_callback = NULL;
static struct net_mgmt_event_callback mgmt_cb;

static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb,
                                  uint32_t mgmt_event, struct net_if *iface)
{
    switch (mgmt_event) {
#ifdef CONFIG_DASHIO_WIFI
    case NET_EVENT_WIFI_CONNECT_RESULT:
        if (net_event_callback) {
            net_event_callback(DASHIO_NET_CONNECTED);
        }
        break;
    case NET_EVENT_WIFI_DISCONNECT_RESULT:
        if (net_event_callback) {
            net_event_callback(DASHIO_NET_DISCONNECTED);
        }
        break;
#endif
    case NET_EVENT_IPV4_DHCP_BOUND:
        if (net_event_callback) {
            net_event_callback(DASHIO_NET_CONNECTED);
        }
        break;
    default:
        break;
    }
}

int dashio_net_init(dashio_net_event_cb_t callback)
{
    net_event_callback = callback;

    net_mgmt_init_event_callback(&mgmt_cb, net_mgmt_event_handler,
#ifdef CONFIG_DASHIO_WIFI
                                NET_EVENT_WIFI_CONNECT_RESULT |
                                NET_EVENT_WIFI_DISCONNECT_RESULT |
#endif
                                NET_EVENT_IPV4_DHCP_BOUND);

    net_mgmt_add_event_callback(&mgmt_cb);

#ifdef CONFIG_DASHIO_ETHERNET
    return dashio_ethernet_init();
#else
    return 0;
#endif
}

#ifdef CONFIG_DASHIO_WIFI
int dashio_wifi_connect(const char *ssid, const char *psk)
{
    struct net_if *iface = net_if_get_default();
    struct wifi_connect_req_params params = {0};

    params.ssid = ssid;
    params.ssid_length = strlen(ssid);
    params.psk = psk;
    params.psk_length = strlen(psk);
    params.channel = WIFI_CHANNEL_ANY;
    params.security = WIFI_SECURITY_TYPE_PSK;

    return net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &params, sizeof(params));
}
#endif /* CONFIG_DASHIO_WIFI */

#ifdef CONFIG_DASHIO_ETHERNET
int dashio_ethernet_init(void)
{
    /* Ethernet initialization if needed */
    return 0;
}
#endif /* CONFIG_DASHIO_ETHERNET */

#endif /* CONFIG_DASHIO_NETWORKING */