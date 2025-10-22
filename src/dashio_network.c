/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <dashio_network.h>
#include <dashio.h>
#include <string.h>
#include <dashio_internals.h>

LOG_MODULE_REGISTER(dashio_network, CONFIG_DASHIO_NETWORK_LOG_LEVEL);

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
#include <dashio_mqtt_conn.h>
#endif

static dashio_net_event_cb_t net_event_callback = NULL;

#define DASH_NET_MASK (NET_EVENT_IPV4_DHCP_BOUND | NET_EVENT_IPV4_ADDR_ADD)

#define DASH_WIFI_EVENT_MASK (NET_EVENT_WIFI_CONNECT_RESULT | NET_EVENT_WIFI_DISCONNECT_RESULT)

extern dashio_device_t dashio_device;

dashio_rx_msg_t network_msg;

static void send_net_event(dashio_event_type net_event)
{
	dashio_conn_all_init(&network_msg.dashio_from_connection);
	send_event(&network_msg, dashio_device.device_id_hash, DASHIO_EVENT_NET, net_event);
}

static void send_wifi_event(dashio_event_type net_event)
{
	dashio_conn_all_init(&network_msg.dashio_from_connection);
	send_event(&network_msg, dashio_device.device_id_hash, DASHIO_EVENT_WIFI, net_event);
}

static void net_event_handler(uint64_t mgmt_event, struct net_if *iface, void *info, size_t len,
			      void *user_data)
{
	ARG_UNUSED(info);
	ARG_UNUSED(len);
	ARG_UNUSED(user_data);

	LOG_DBG("DASHIO NET HANDLER CALLED");
	LOG_DBG("Event: 0x%016llx", mgmt_event);

	switch (mgmt_event) {
	case NET_EVENT_IPV4_ADDR_ADD:
		LOG_DBG("IPv4 address added");
		send_net_event(DASHIO_NET_EVT_IPV4_ADDR_ADD);
		break;
	case NET_EVENT_IPV4_DHCP_BOUND:
		LOG_DBG("DHCP bound");
		if (!net_if_is_up(iface)) {
			LOG_DBG("Interface not up, bringing it up now");
			net_if_up(iface);
		} else {
			LOG_DBG("Interface is already up");
		}
		send_net_event(DASHIO_NET_EVT_IPV4_DHCP_BOUND);
		break;
	default:
		LOG_DBG("Unknown event: 0x%016llx", mgmt_event);
		break;
	}
}

static void dash_wifi_event_handler(uint64_t mgmt_event, struct net_if *iface, void *info,
				    size_t len, void *user_data)
{
	ARG_UNUSED(iface);
	ARG_UNUSED(info);
	ARG_UNUSED(len);
	ARG_UNUSED(user_data);
	LOG_DBG("DASHIO WIFI EVENT HANDLER");
	LOG_DBG("Event: 0x%016llx", mgmt_event);

	switch (mgmt_event) {
	case NET_EVENT_WIFI_CONNECT_RESULT:
		LOG_DBG("Wi-Fi connect result");
		send_wifi_event(DASHIO_WIFI_EVT_CONNECTED);
		break;
	case NET_EVENT_WIFI_DISCONNECT_RESULT:
		LOG_DBG("Wi-Fi disconnect result");
		send_wifi_event(DASHIO_WIFI_EVT_DISCONNECTED);
		break;
	default:
		LOG_DBG("Unknown Wi-Fi event: 0x%016llx", mgmt_event);
		break;
	}
}

NET_MGMT_REGISTER_EVENT_HANDLER(ipv4_event_handler, DASH_NET_MASK, net_event_handler, NULL);
NET_MGMT_REGISTER_EVENT_HANDLER(wifi_handler, DASH_WIFI_EVENT_MASK, dash_wifi_event_handler, NULL);

// Set the callback pointer
int dashio_net_init(dashio_net_event_cb_t callback)
{
	LOG_DBG("=== DASHIO NET INIT (setting callback) ===");
	net_event_callback = callback;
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
		LOG_ERR("No network interface available");
		return -ENODEV;
	}

	// Check if interface is up, if not try to bring it up
	if (!net_if_is_up(iface)) {
		LOG_DBG("Interface is down, bringing it up...");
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

	LOG_DBG("Attempting WiFi connection to SSID: %s", ssid);
	int ret = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &params, sizeof(params));
	LOG_DBG("WiFi connect returned: %d", ret);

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
