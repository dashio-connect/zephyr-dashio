// dashio_network.c
#include <dashio_network.h>
#include <dashio.h>
#include <string.h>
#include <dashio_internals.h>

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
    #include <dashio_mqtt_conn.h>
#endif

static dashio_net_event_cb_t net_event_callback = NULL;

#define DASH_NET_MASK \
    (NET_EVENT_IPV4_DHCP_BOUND | NET_EVENT_IPV4_ADDR_ADD )

#define DASH_WIFI_EVENT_MASK \
(NET_EVENT_WIFI_CONNECT_RESULT | NET_EVENT_WIFI_DISCONNECT_RESULT)

extern dashio_device_t dashio_device;

static char dash_username[32];
static char dash_password[32];

dashio_rx_msg_t network_msg;

static void send_net_event(dashio_event_type net_event) {
    dashio_conn_all_init(&network_msg.dashio_from_connection);
    send_event(&network_msg, dashio_device.device_id_hash, DASHIO_EVENT_NET, net_event);
}

static void send_wifi_event(dashio_event_type net_event) {
    dashio_conn_all_init(&network_msg.dashio_from_connection);
    send_event(&network_msg, dashio_device.device_id_hash, DASHIO_EVENT_WIFI, net_event);
}

static void net_event_handler(uint64_t mgmt_event, struct net_if *iface, void *info, size_t len, void *user_data) {
    printk("DASHIO NET HANDLER CALLED\n");
    printk("Event: 0x%016llx\n", mgmt_event);

    switch (mgmt_event) {
        case NET_EVENT_IPV4_ADDR_ADD:
            printk("IPv4 address added\n");
            send_net_event(DASHIO_NET_EVT_IPV4_ADDR_ADD);
            break;
        case NET_EVENT_IPV4_DHCP_BOUND:
            printk("DHCP bound\n");
            struct net_if *iface = net_if_get_default();
            if (!net_if_is_up(iface)) {
                printk("Interface not up, bringing it up now\n");
                net_if_up(iface);
            } else {
                printk("Interface is already up\n");
            }
            send_net_event(DASHIO_NET_EVT_IPV4_DHCP_BOUND);
            break;
        default:
            printk("Unknown event: 0x%016llx\n", mgmt_event);
            break;
    }
}

static void dash_wifi_event_handler(uint64_t mgmt_event, struct net_if *iface, void *info, size_t len, void *user_data)
{
    printk("DASHIO WIFI EVENT HANDLER\n");
    printk("Event: 0x%016llx\n", mgmt_event);

    switch (mgmt_event) {
        case NET_EVENT_WIFI_CONNECT_RESULT:
            printk("Wi-Fi connect result\n");
            send_wifi_event(DASHIO_WIFI_EVT_CONNECTED);
            break;
        case NET_EVENT_WIFI_DISCONNECT_RESULT:
            printk("Wi-Fi disconnect result\n");
            send_wifi_event(DASHIO_WIFI_EVT_DISCONNECTED);
            break;
        default:
            printk("Unknown Wi-Fi event: 0x%016llx\n", mgmt_event);
            break;
    }
}

NET_MGMT_REGISTER_EVENT_HANDLER(ipv4_event_handler, DASH_NET_MASK, net_event_handler, NULL);
NET_MGMT_REGISTER_EVENT_HANDLER(wifi_handler, DASH_WIFI_EVENT_MASK, dash_wifi_event_handler, NULL);

// Set the callback pointer
int dashio_net_init(dashio_net_event_cb_t callback)
{
    printk("=== DASHIO NET INIT (setting callback) ===\n");
    net_event_callback = callback;
    network_msg.device_id_hash = dashio_device.device_id_hash;
#ifdef CONFIG_DASHIO_ETHERNET
    dashio_ethernet_init();
#endif

    return 0;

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

