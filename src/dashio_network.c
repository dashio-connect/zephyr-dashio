// dashio_network.c
#include "dashio_network.h"
#include <string.h>

#ifdef CONFIG_MDNS_RESPONDER
#include <zephyr/net/dns_resolve.h>
#include <zephyr/net/mdns_responder.h>
#endif

// Add these static variables
#ifdef CONFIG_MDNS_RESPONDER
static bool mdns_initialized = false;
static char mdns_hostname[64];
static uint16_t dashio_tcp_port = 5650; // Default DashIO port
#endif


static dashio_net_event_cb_t net_event_callback = NULL;
static struct net_mgmt_event_callback mgmt_cb;

int dashio_mdns_advertise_service(const char *service_name, const char *service_type,
                                  uint16_t port, const char *txt_records[], int txt_count);

static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb,
                                   uint64_t mgmt_event, struct net_if *iface)
{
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
        case NET_EVENT_IPV4_DHCP_BOUND:
            printk("IPv4: DHCP bound - IP address assigned\n");
#ifdef CONFIG_MDNS_RESPONDER
            if (!mdns_initialized) {
                // Initialize with default hostname
                dashio_mdns_init("dashio-device");

                // Wait a moment for network to stabilize
                k_sleep(K_SECONDS(2));

                // Advertise DashIO service on port 5650 (or your preferred port)
                const char *txt_records[] = {
                    "version=1.0",
                    "device=esp32s3",
                    "protocol=dashio"
                };
                dashio_mdns_advertise_service(mdns_hostname, dashio_tcp_port, txt_records, ARRAY_SIZE(txt_records));
            }
#endif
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

#ifdef CONFIG_MDNS_RESPONDER
int dashio_mdns_init(const char *hostname) {
    if (mdns_initialized) {
        return 0;
    }

    if (!hostname) {
        snprintf(mdns_hostname, sizeof(mdns_hostname), "dashio-device");
    } else {
        snprintf(mdns_hostname, sizeof(mdns_hostname), "%s", hostname);
    }

    printk("Initializing mDNS...\n");

    // Initialize mDNS responder (equivalent to mdns_init())
    int ret = mdns_responder_init();
    if (ret < 0) {
        printk("Failed to initialize mDNS responder: %d\n", ret);
        return ret;
    }

    // Set mDNS hostname (equivalent to mdns_hostname_set())
    ret = mdns_responder_set_hostname(mdns_hostname);
    if (ret < 0) {
        printk("Failed to set mDNS hostname: %d\n", ret);
        return ret;
    }
    printk("mDNS hostname set to: [%s]\n", mdns_hostname);

    // Set default mDNS instance name (equivalent to mdns_instance_name_set())
    // Note: Zephyr handles this differently, the instance name is typically the same as hostname

    mdns_initialized = true;
    printk("mDNS responder initialized successfully\n");

    return 0;
}

int dashio_mdns_advertise_service(const char *service_name, uint16_t port, const char *txt_records[], int txt_count) {
    if (!mdns_initialized) {
        printk("mDNS not initialized\n");
        return -EINVAL;
    }

    if (!service_name || !service_type) {
        return -EINVAL;
    }

    printk("Adding mDNS service: %s on port %d\n", service_name, port);

    int ret = mdns_responder_add_service(service_name, "_DashIO", "_tcp", port, txt_records, txt_count);
    if (ret < 0) {
        printk("Failed to add mDNS service: %d\n", ret);
        return ret;
    }

    printk("mDNS service added successfully\n");
    return 0;
}

int dashio_mdns_stop_service(void) {
    if (!mdns_initialized) {
        return 0;
    }

    printk("Stopping mDNS service\n");

    // Note: Zephyr doesn't have a direct way to remove specific services
    // You might need to restart the mDNS responder
    mdns_initialized = false;

    return 0;
}

#endif /* CONFIG_MDNS_RESPONDER */
