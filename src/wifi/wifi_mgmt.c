#include <zephyr/kernel.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(wifi_mnmt, LOG_LEVEL_DBG);

#define WIFI_SSID "YourNetworkName"
#define WIFI_PSK "YourPassword"

static struct net_mgmt_event_callback wifi_cb;
static struct net_mgmt_event_callback net_cb;

static void wifi_mgmt_event_handler(struct net_mgmt_event_callback *cb,
                                   uint32_t mgmt_event, struct net_if *iface)
{
    switch (mgmt_event) {
    case NET_EVENT_WIFI_CONNECT_RESULT:
        LOG_INF("Wi-Fi connected");
        break;
    case NET_EVENT_WIFI_DISCONNECT_RESULT:
        LOG_INF("Wi-Fi disconnected");
        break;
    default:
        break;
    }
}

static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb,
                                  uint32_t mgmt_event, struct net_if *iface)
{
    switch (mgmt_event) {
    case NET_EVENT_IPV4_ADDR_ADD:
        LOG_INF("IPv4 address added");
        break;
    case NET_EVENT_IPV4_DHCP_BOUND:
        LOG_INF("DHCP bound");
        break;
    default:
        break;
    }
}

static int wifi_connect(char *wifi_ssid, int wifi_ssid_len, char *wifi_psk, int wifi_psk_len)
{
    LOG_INF("Starting Wi-Fi example");

    /* Initialize network management callbacks */
    net_mgmt_init_event_callback(&wifi_cb, wifi_mgmt_event_handler,
                                NET_EVENT_WIFI_CONNECT_RESULT |
                                NET_EVENT_WIFI_DISCONNECT_RESULT);

    net_mgmt_init_event_callback(&net_cb, net_mgmt_event_handler,
                                NET_EVENT_IPV4_ADDR_ADD |
                                NET_EVENT_IPV4_DHCP_BOUND);

    net_mgmt_add_event_callback(&wifi_cb);
    net_mgmt_add_event_callback(&net_cb);

    /* Wait for network interface to be ready */
    k_sleep(K_SECONDS(2));

    struct net_if *iface = net_if_get_default();
    struct wifi_connect_req_params wifi_params = { 0 };

    wifi_params.ssid = wifi_ssid;
    wifi_params.ssid_length = wifi_ssid_len;
    wifi_params.psk = wifi_psk;
    wifi_params.psk_length = wifi_psk_len;
    wifi_params.channel = WIFI_CHANNEL_ANY;
    wifi_params.security = WIFI_SECURITY_TYPE_PSK;

    if (net_mgmt(NET_REQUEST_WIFI_CONNECT, iface,
                 &wifi_params, sizeof(wifi_params))) {
        LOG_ERR("Wi-Fi connection request failed");
        return -1;
    }
    return 0;
}
