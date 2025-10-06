// dashio_network.c
#include "dashio_network.h"
#include <string.h>

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
    #include <dashio_mqtt_conn.h>
#endif

static dashio_net_event_cb_t net_event_callback = NULL;

#define DASH_NET_MASK \
    (NET_EVENT_IPV4_DHCP_BOUND | NET_EVENT_IPV4_ADDR_ADD )

#define DASH_WIFI_EVENT_MASK \
(NET_EVENT_WIFI_CONNECT_RESULT | NET_EVENT_WIFI_DISCONNECT_RESULT)

static bool mqtt_is_initialized = false;  // Add this global flag

static struct k_work mqtt_init_work;
extern dashio_device_t dashio_device;

static char dash_username[256];
static char dash_password[256];

static void mqtt_init_work_handler(struct k_work *work)
{
    printk("=== MQTT Init Work Handler Started ===\n");

    printk("Loading Dash credentials from PSA...\n");
    int err = dashio_load_dash_credentials(dash_username, 256, dash_password, 256);

    if (err) {
        printk("Failed to load dash credentials: %d\n", err);
        return;
    }

    // ADD THESE DEBUG PRINTS
    printk("Loaded credentials successfully\n");
    printk("Username address: %p\n", dash_username);
    printk("Password address: %p\n", dash_password);
    printk("Username: '%s' (len=%zu)\n", dash_username, strlen(dash_username));
    printk("Password: '%s' (len=%zu)\n", dash_password, strlen(dash_password));

    // Dump first few bytes in hex
    printk("Username hex: ");
    for (int i = 0; i < 16 && i < strlen(dash_username); i++) {
        printk("%02x ", (unsigned char)dash_username[i]);
    }
    printk("\n");

    printk("About to call mqtt_conn_init...\n");
    bool result = mqtt_conn_init(dash_username, dash_password);
    if (result) {
        mqtt_is_initialized = true;
    }
}

static void net_event_handler(uint64_t mgmt_event, struct net_if *iface,
                              void *info, size_t len, void *user_data)
{
    printk("!!! DASHIO HANDLER CALLED !!!\n");
    printk("Event: 0x%016llx\n", mgmt_event);

    switch (mgmt_event) {
        case NET_EVENT_IPV4_ADDR_ADD:
            printk("IPv4 address added\n");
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
            #if IS_ENABLED(CONFIG_DASHIO_MQTT)
                if (mqtt_is_initialized) {
                    printk("MQTT already connected, skipping initialization\n");
                    break;
                }
                if (mqtt_is_initialized) {
                    printk("MQTT already connected, skipping initialization\n");
                    break;
                }
                #if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
                    //k_work_submit(&mqtt_init_work);
                #else
                    int err = mqtt_conn_init(dashio_device.device_id, CONFIG_DASHIO_DASH_USERNAME, CONFIG_DASHIO_DASH_USERNAME);
                    if (err) {
                        printk("mqtt connect err: %d\n", err);
                    } else {
                        mqtt_is_initialized = true;
                    }
                #endif
            #endif
            break;
        case NET_EVENT_WIFI_CONNECT_RESULT:
            printk("Wi-Fi connect result\n");
            break;
        case NET_EVENT_WIFI_DISCONNECT_RESULT:
            printk("Wi-Fi disconnect result\n");
            break;
        default:
            printk("Unknown event: 0x%016llx\n", mgmt_event);
            break;
    }
}
static void dash_wifi_event_handler(uint64_t mgmt_event, struct net_if *iface,
                                    void *info, size_t len, void *user_data)
{
    printk(">>> WIFI EVENT <<<\n");
    printk("Event: 0x%016llx\n", mgmt_event);

    switch (mgmt_event) {
        case NET_EVENT_WIFI_CONNECT_RESULT:
            printk("Wi-Fi connect result\n");
            break;
        case NET_EVENT_WIFI_DISCONNECT_RESULT:
            printk("Wi-Fi disconnect result\n");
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

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
    k_work_init(&mqtt_init_work, mqtt_init_work_handler);
#endif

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

