// dashio_network.c
#include "dashio_network.h"
#include <string.h>

#ifdef CONFIG_DASHIO_TCP
#include <zephyr/net/dns_sd.h>

#include <zephyr/net/mdns_responder.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>
//static const uint16_t dashio_port = sys_cpu_to_be16(5650);

// DNS_SD_REGISTER_TCP_SERVICE(dashio_service, CONFIG_NET_HOSTNAME,
//             "_dashio", "local", DNS_SD_EMPTY_TXT,
//             &dashio_port);
#endif

static dashio_net_event_cb_t net_event_callback = NULL;
static struct net_mgmt_event_callback mgmt_cb;


static bool service_registered = false;

static void register_dashio_service(void){
    int ret;

    if (service_registered) {
        return;
    }

    printk("Registering DashIO service...\n");

    ret = dns_sd_register_service(CONFIG_NET_HOSTNAME,
                                  "_dashio._tcp",
                                  "local",
                                  NULL,  // No TXT records
                                  5650);

    if (ret < 0) {
        printk("Failed to register mDNS service: %d\n", ret);
    } else {
        printk("DashIO mDNS service registered successfully\n");
        service_registered = true;
    }
}


static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb, uint64_t mgmt_event, struct net_if *iface) {
    printk("net mgmt event: %llu\n", mgmt_event);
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
            k_sleep(K_MSEC(1000));
            register_dashio_service();
            // Try to start mDNS when any IPv4 address is added
            break;
        case NET_EVENT_IPV4_DHCP_BOUND:
            printk("IPv4: DHCP bound - IP address assigned\n");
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
                                NET_EVENT_IPV4_DHCP_BOUND |
                                NET_EVENT_IPV4_DHCP_START |
                                NET_EVENT_IPV4_DHCP_STOP |
                                NET_EVENT_IPV4_ADDR_ADD |
                                NET_EVENT_IPV4_ADDR_DEL);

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
    params.timeout = 30000; // 30 second timeout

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

