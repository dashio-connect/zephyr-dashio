// dashio_network.c
#include "dashio_network.h"
#include <string.h>


static dashio_net_event_cb_t net_event_callback = NULL;
static struct net_mgmt_event_callback mgmt_cb;


static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb, uint64_t mgmt_event, struct net_if *iface) {
    printk("=== NET MGMT EVENT RECEIVED ===\n");
    printk("Event: 0x%llx (decimal: %llu)\n", mgmt_event, mgmt_event);
    printk("Callback mask: 0x%llx\n", cb->event_mask);
    printk("Interface: %p\n", iface);

    switch (mgmt_event) {
#ifdef CONFIG_DASHIO_WIFI
        case NET_EVENT_WIFI_CONNECT_RESULT:
            printk("WiFi: Connection result received\n");
            if (net_event_callback) {
                net_event_callback(DASHIO_NET_CONNECTED);
            }
            break;
        case NET_EVENT_WIFI_DISCONNECT_RESULT:
            printk("WiFi: Disconnection result received\n");
            if (net_event_callback) {
                net_event_callback(DASHIO_NET_DISCONNECTED);
            }
            break;
#endif
        case NET_EVENT_IPV4_ADDR_ADD:
            printk("IPv4: Address added\n");
            if (net_event_callback) {
                net_event_callback(DASHIO_NET_CONNECTED);
            }
            break;
        case NET_EVENT_IPV4_DHCP_BOUND:
            printk("IPv4: DHCP bound\n");
            if (net_event_callback) {
                net_event_callback(DASHIO_NET_CONNECTED);
            }
            break;
        case NET_EVENT_IPV6_ADDR_ADD:
            printk("IPv6 address added\n");
            break;
        case NET_EVENT_IF_UP:
            printk("Interface up\n");
            break;
        case NET_EVENT_IF_DOWN:
            printk("Interface down\n");
            break;
        default:
            printk("Unknown event: 0x%llx\n", mgmt_event);
            break;
    }
}


// int dashio_net_init(dashio_net_event_cb_t callback)
// {
//     printk("=== DASHIO NET INIT START ===\n");

//     net_event_callback = callback;

//     // Register callback first
//     uint64_t event_mask =
// #ifdef CONFIG_DASHIO_WIFI
//         NET_EVENT_WIFI_CONNECT_RESULT |
//         NET_EVENT_WIFI_DISCONNECT_RESULT |
// #endif
//         NET_EVENT_IPV4_DHCP_BOUND |
//         NET_EVENT_IPV4_DHCP_START |
//         NET_EVENT_IPV4_ADDR_ADD |
//         NET_EVENT_IPV6_ADDR_ADD |
//         NET_EVENT_IF_UP |
//         NET_EVENT_IF_DOWN;

//     net_mgmt_init_event_callback(&mgmt_cb, net_mgmt_event_handler, event_mask);
//     net_mgmt_add_event_callback(&mgmt_cb);

//     printk("Callback registration returned\n");

//     // Check if we already have an IP address
//     struct net_if *iface = net_if_get_default();
//     if (iface) {
//         struct net_if_ipv4 *ipv4 = iface->config.ip.ipv4;
//         if (ipv4) {
//             for (int i = 0; i < NET_IF_MAX_IPV4_ADDR; i++) {
//                 if (ipv4->unicast[i].addr_state == NET_ADDR_PREFERRED) {
//                     char addr_str[NET_IPV4_ADDR_LEN];
//                     net_addr_ntop(AF_INET, &ipv4->unicast[i].address.in_addr,
//                                   addr_str, sizeof(addr_str));
//                     printk("Found existing IPv4 address: %s\n", addr_str);

//                     // Manually trigger our callback since we missed the event
//                     if (net_event_callback) {
//                         printk("Calling callback manually\n");
//                         net_event_callback(DASHIO_NET_CONNECTED);
//                     }
//                     break;
//                 }
//             }
//         }
//     }

// #ifdef CONFIG_DASHIO_ETHERNET
//     return dashio_ethernet_init();
// #else
//     return 0;
// #endif
// }


#include <zephyr/init.h>

// Early initialization to catch all network events
static int dashio_net_early_init(void)
{
    printk("=== DASHIO NET EARLY INIT ===\n");

    // Print the actual event values for debugging
    printk("NET_EVENT_IPV4_ADDR_ADD = 0x%x\n", NET_EVENT_IPV4_ADDR_ADD);
    printk("NET_EVENT_IPV4_DHCP_BOUND = 0x%x\n", NET_EVENT_IPV4_DHCP_BOUND);
    printk("NET_EVENT_IF_UP = 0x%x\n", NET_EVENT_IF_UP);
#ifdef CONFIG_DASHIO_WIFI
    printk("NET_EVENT_WIFI_CONNECT_RESULT = 0x%x\n", NET_EVENT_WIFI_CONNECT_RESULT);
#endif

    uint64_t event_mask =
#ifdef CONFIG_DASHIO_WIFI
        NET_EVENT_WIFI_CONNECT_RESULT |
        NET_EVENT_WIFI_DISCONNECT_RESULT |
#endif
        NET_EVENT_IPV4_DHCP_BOUND |
        NET_EVENT_IPV4_DHCP_START |
        NET_EVENT_IPV4_ADDR_ADD |
        NET_EVENT_IPV6_ADDR_ADD |
        NET_EVENT_IF_UP |
        NET_EVENT_IF_DOWN;

    printk("Registering with event mask: 0x%llx\n", event_mask);

    net_mgmt_init_event_callback(&mgmt_cb, net_mgmt_event_handler, event_mask);
    int ret = net_mgmt_add_event_callback(&mgmt_cb);
    printk("Early callback registration returned: %d\n", ret);

    return 0;
}

// This runs before networking starts
SYS_INIT(dashio_net_early_init, APPLICATION, 10);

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

