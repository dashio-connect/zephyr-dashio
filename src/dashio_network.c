// dashio_network.c
#include "dashio_network.h"
#include <string.h>


static dashio_net_event_cb_t net_event_callback = NULL;
static struct net_mgmt_event_callback mgmt_cb;

#define DASH_NET_MASK \
    (NET_EVENT_IPV4_DHCP_BOUND | NET_EVENT_IPV4_ADDR_ADD | \
     NET_EVENT_WIFI_CONNECT_RESULT | NET_EVENT_WIFI_DISCONNECT_RESULT)

static void net_event_handler(uint32_t mgmt_event,
                              struct net_mgmt_event_callback *cb,
                              struct net_if *iface)
{
    printk("!!! DASHIO HANDLER CALLED !!!\n");
    printk("Event: 0x%08x\n", mgmt_event);

    switch (mgmt_event) {
        case NET_EVENT_IPV4_ADDR_ADD:
            printk("IPv4 address added\n");
            break;
        case NET_EVENT_IPV4_DHCP_BOUND:
            printk("DHCP bound\n");
            break;
        case NET_EVENT_WIFI_CONNECT_RESULT:
            printk("Wi-Fi connect result\n");
            break;
        case NET_EVENT_WIFI_DISCONNECT_RESULT:
            printk("Wi-Fi disconnect result\n");
            break;
        default:
            printk("Unknown event: 0x%08x\n", mgmt_event);
            break;
    }
}

NET_MGMT_REGISTER_EVENT_INFO_HANDLER(ipv4_event_handler, DASH_NET_MASK,
                                     net_event_handler);


// This runs before networking starts
//SYS_INIT(dashio_net_early_init, APPLICATION, 10);

// Your main init just sets the callback pointer
int dashio_net_init(dashio_net_event_cb_t callback)
{
    printk("=== DASHIO NET INIT (setting callback) ===\n");
    net_event_callback = callback;

#ifdef CONFIG_DASHIO_ETHERNET
    return dashio_ethernet_init();
#else
    return 0;
#endif
}

#ifdef CONFIG_DASHIO_WIFI
int dashio_wifi_connect(const char *ssid, const char *psk)
{
    if (!ssid || !psk) {
        return -EINVAL;
    }

    struct net_if *iface = net_if_get_default();
    if (!iface) {
        printk("No network interface available\n");
        return -ENODEV;
    }

    // Check if interface is up, if not try to bring it up
    if (!net_if_is_up(iface)) {
        printk("Interface is down, bringing it up...\n");
        net_if_up(iface);
    }

    // Disconnect any existing connection first
    net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);

    struct wifi_connect_req_params params = {0};
    params.ssid = (uint8_t *)ssid;
    params.ssid_length = strlen(ssid);
    params.psk = (uint8_t *)psk;
    params.psk_length = strlen(psk);
    params.channel = WIFI_CHANNEL_ANY;
    params.security = WIFI_SECURITY_TYPE_PSK;
    params.timeout = 5000; // 5 second timeout

    printk("Attempting WiFi connection to SSID: %s\n", ssid);
    int ret = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &params, sizeof(params));
    printk("WiFi connect returned: %d\n", ret);

    return ret;
}
#endif /* CONFIG_DASHIO_WIFI */

#ifdef CONFIG_DASHIO_ETHERNET
int dashio_ethernet_init(void)
{
    /* Ethernet initialization if needed */
    return 0;
}
#endif /* CONFIG_DASHIO_ETHERNET */

