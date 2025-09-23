// dashio_network.c
#include "dashio_network.h"
#include <string.h>

#ifdef CONFIG_DNS_SD
#include <zephyr/net/dns_sd.h>
#include <zephyr/net/hostname.h>
#endif

// Add these static variables
#ifdef CONFIG_DNS_SD
static bool mdns_initialized = false;
static char mdns_hostname[64];
static uint16_t dashio_tcp_port = 5650; // Default DashIO port
static char dashio_instance_name[64] = "DashIO"; // Default instance name
static uint32_t service_id = 0; // Store the registered service ID
DNS_SD_REGISTER_TCP_SERVICE(dashio_service, CONFIG_NET_HOSTNAME, "_DashIO", "local",
                           DNS_SD_EMPTY_TXT, &dashio_tcp_port);
#endif

static dashio_net_event_cb_t net_event_callback = NULL;
static struct net_mgmt_event_callback mgmt_cb;

static void mdns_delayed_init_handler(struct k_work *work);

static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb,
                                   uint64_t mgmt_event, struct net_if *iface)
{
    switch (mgmt_event) {
#ifdef CONFIG_DASHIO_WIFI
        case NET_EVENT_WIFI_CONNECT_RESULT:
            printk("WiFi: Connection result received\n");
#ifdef CONFIG_DNS_SD
            if (!mdns_initialized) {
                printk("Scheduling mDNS initialization after WiFi connect\n");
                // Use a delayed work to start mDNS after DHCP has time to complete
                static struct k_work_delayable mdns_delayed_work;
                k_work_init_delayable(&mdns_delayed_work, mdns_delayed_init_handler);
                k_work_schedule(&mdns_delayed_work, K_SECONDS(5)); // 5 second delay
            }
#endif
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
#ifdef CONFIG_DNS_SD
            if (!mdns_initialized) {
                printk("DHCP bound - initializing mDNS\n");
                dashio_mdns_init(mdns_hostname);
                k_sleep(K_SECONDS(1));
                dashio_mdns_add_dashio_service(dashio_instance_name, dashio_tcp_port);
            }
#endif
            break;
        case NET_EVENT_IPV4_DHCP_BOUND:
                printk("IPv4: DHCP bound - IP address assigned\n");
#ifdef CONFIG_MDNS_RESPONDER
            if (!mdns_initialized) {
                // Initialize with stored hostname
                dashio_mdns_init(mdns_hostname);

                // Wait a moment for network to stabilize
                k_sleep(K_SECONDS(2));

                // Add DashIO service using stored values
                dashio_mdns_add_dashio_service(dashio_instance_name, dashio_tcp_port);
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

#ifdef CONFIG_DNS_SD
int dashio_mdns_init(const char *hostname)
{
    if (mdns_initialized) {
        return 0;
    }

    if (!hostname) {
        snprintf(mdns_hostname, sizeof(mdns_hostname), "dashio-device");
    } else {
        snprintf(mdns_hostname, sizeof(mdns_hostname), "%s", hostname);
    }

    printk("Initializing mDNS...\n");

    // Check if network interface is ready
    struct net_if *iface = net_if_get_default();
    if (!iface || !net_if_is_up(iface)) {
        printk("Network interface not ready, mDNS init deferred\n");
        // Don't fail, just defer initialization
        return 0;
    }

    // Set the network hostname - this enables mDNS responses for hostname.local
    int ret = net_hostname_set(mdns_hostname, strlen(mdns_hostname));
    if (ret < 0) {
        printk("Failed to set hostname: %d\n", ret);
        // Don't return error, continue without hostname setting
    } else {
        printk("mDNS hostname set to: [%s]\n", mdns_hostname);
    }

    mdns_initialized = true;
    printk("mDNS responder initialized successfully\n");

    return 0;
}

int dashio_mdns_advertise_service(const char *service_name, const char *service_type,
                                  uint16_t port, const char *txt_records[], int txt_count)
{
    if (!mdns_initialized) {
        printk("mDNS not initialized\n");
        return -EINVAL;
    }

    if (!service_name || !service_type) {
        return -EINVAL;
    }

    printk("Adding mDNS service: %s.%s on port %d\n", service_name, service_type, port);

    // Create DNS-SD record for the service
    static struct dns_sd_rec service_record;

    // Set up the service record
    service_record.instance = service_name;
    service_record.service = "_DashIO";  // Service type without ._tcp
    service_record.proto = "_tcp";       // Protocol
    service_record.domain = "local";     // Domain
    service_record.port = port;
    service_record.text = NULL;          // TXT records (for now, set to NULL)
    service_record.text_size = 0;

    // Register the service
    int ret = dns_sd_register_service(&service_record, DNS_SD_EMPTY_TXT, 1, &service_id);
    if (ret < 0) {
        printk("Failed to register DNS-SD service: %d\n", ret);
        return ret;
    }

    printk("mDNS service registered successfully with ID: %d\n", service_id);
    return 0;
}

int dashio_mdns_add_dashio_service(const char *instance_name, uint16_t tcp_port)
{
    if (!mdns_initialized) {
        printk("mDNS not initialized\n");
        return -EINVAL;
    }

    if (!instance_name) {
        instance_name = mdns_hostname; // Use hostname as default instance name
    }

    printk("Adding DashIO service: %s on port %d\n", instance_name, tcp_port);

    // Create DNS-SD record for DashIO service
    static struct dns_sd_rec dashio_service;

    dashio_service.instance = instance_name;
    dashio_service.service = "_DashIO";
    dashio_service.proto = "_tcp";
    dashio_service.domain = "local";
    dashio_service.port = tcp_port;
    dashio_service.text = NULL;
    dashio_service.text_size = 0;

    // Register the DashIO service
    int ret = dns_sd_register_service(&dashio_service, DNS_SD_EMPTY_TXT, 1, &service_id);
    if (ret < 0) {
        printk("Failed to register DashIO service: %d\n", ret);
        return ret;
    }

    printk("DashIO mDNS service registered successfully\n");
    return 0;
}

int dashio_mdns_stop_service(void)
{
    if (!mdns_initialized || service_id == 0) {
        return 0;
    }

    printk("Unregistering mDNS service\n");

    // Unregister the service
    int ret = dns_sd_unregister_service(service_id);
    if (ret < 0) {
        printk("Failed to unregister service: %d\n", ret);
    }

    service_id = 0;
    return ret;
}

// Configuration functions
void dashio_mdns_set_port(uint16_t port)
{
    dashio_tcp_port = port;
    printk("DashIO TCP port set to: %d\n", port);
}

void dashio_mdns_set_instance_name(const char *instance_name)
{
    if (instance_name) {
        snprintf(dashio_instance_name, sizeof(dashio_instance_name), "%s", instance_name);
        printk("DashIO instance name set to: [%s]\n", dashio_instance_name);
    }
}

void dashio_mdns_set_hostname(const char *hostname)
{
    if (hostname) {
        snprintf(mdns_hostname, sizeof(mdns_hostname), "%s", hostname);
        printk("mDNS hostname set to: [%s]\n", mdns_hostname);
    } else {
        snprintf(mdns_hostname, sizeof(mdns_hostname), "dashio-device");
    }
}
static void mdns_delayed_init_handler(struct k_work *work)
{
    if (!mdns_initialized) {
        printk("Delayed mDNS initialization starting...\n");

        // Check if we have an IP address
        struct net_if *iface = net_if_get_default();
        if (iface && net_if_is_up(iface)) {
            printk("Network interface is up, mDNS service should be active\n");
        }

        // Update the service port to the configured value
        dashio_service_port = dashio_tcp_port;

        // Set hostname if possible
        if (strlen(mdns_hostname) > 0) {
            int ret = net_hostname_set(mdns_hostname, strlen(mdns_hostname));
            if (ret < 0) {
                printk("Failed to set hostname: %d (continuing anyway)\n", ret);
            } else {
                printk("Hostname set to: %s\n", mdns_hostname);
            }
        }

        printk("DashIO mDNS service active on port %d\n", dashio_service_port);
        mdns_initialized = true;
    }
}
#endif /* CONFIG_MDNS_RESPONDER */
