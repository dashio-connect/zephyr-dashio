// dashio_network.c
#include "dashio_network.h"
#include <string.h>

#ifdef CONFIG_DNS_SD
#include <zephyr/net/dns_sd.h>
#include <zephyr/net/hostname.h>
static bool mdns_initialized = false;
static char mdns_hostname[64];
static uint16_t dashio_tcp_port = 5650; // Default DashIO port
static char dashio_instance_name[64] = "DashIO"; // Default instance name
static uint32_t service_id = 0; // Store the registered service ID


DNS_SD_REGISTER_SERVICE(zephyr, CONFIG_NET_HOSTNAME,
            "_DashIO", "_tcp", "local", DNS_SD_EMPTY_TXT,
            5650);
#endif

static dashio_net_event_cb_t net_event_callback = NULL;
static struct net_mgmt_event_callback mgmt_cb;

static void mdns_delayed_init_handler(struct k_work *work);

static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb,
                                   uint64_t mgmt_event, struct net_if *iface)
{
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

    // Wait longer for WiFi subsystem to be ready
    k_msleep(5000);

    struct net_if *iface = net_if_get_default();
    if (!iface) {
        printk("No network interface available\n");
        return -ENODEV;
    }

    // Check if interface is up, if not try to bring it up
    if (!net_if_is_up(iface)) {
        printk("Interface is down, bringing it up...\n");
        net_if_up(iface);
        k_msleep(2000);
    }

    // Disconnect any existing connection first
    net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);
    k_msleep(1000);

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

