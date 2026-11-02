/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <dashio_network.h>
#include <dashio.h>
#include <string.h>
#include <dashio_internals.h>
#include <zephyr/net/conn_mgr_monitor.h>

LOG_MODULE_REGISTER(dashio_network, CONFIG_DASHIO_NETWORK_LOG_LEVEL);

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
#endif

/* Zephyr's connection manager reports when any interface has, or loses, a usable IP connection */
#define DASH_L4_EVENT_MASK (NET_EVENT_L4_CONNECTED | NET_EVENT_L4_DISCONNECTED)

static bool net_up;

bool dashio_net_is_up(void)
{
	return net_up;
}

static void l4_event_handler(struct net_mgmt_event_callback *cb, uint64_t mgmt_event,
			     struct net_if *iface)
{
	ARG_UNUSED(cb);
	ARG_UNUSED(iface);

	/* Only changes: asking the connection manager for its state at startup repeats one */
	if (mgmt_event == NET_EVENT_L4_CONNECTED && !net_up) {
		LOG_INF("Network connected");
		net_up = true;
		dashio_app_event(DASHIO_APP_EVT_NETWORK_UP, NULL, 0);
	} else if (mgmt_event == NET_EVENT_L4_DISCONNECTED && net_up) {
		LOG_INF("Network disconnected");
		net_up = false;
		dashio_app_event(DASHIO_APP_EVT_NETWORK_DOWN, NULL, 0);
	}
}

static struct net_mgmt_event_callback l4_callback;

#ifdef CONFIG_DASHIO_WIFI
/*
 * WiFi reconnects with the stored credentials when it drops or fails to connect, backing off: to
 * 5 min, or after a wrong password to an hour, as only new credentials (which start it again) or
 * the access point's password changing back can fix it. Still retried: a 4-way handshake that
 * times out on lost frames is also reported as a wrong password.
 */
#define WIFI_RETRY_MIN_S            5
#define WIFI_RETRY_MAX_S            300
#define WIFI_RETRY_WRONG_PASSWORD_S 3600
#define DASH_WIFI_EVENT_MASK (NET_EVENT_WIFI_CONNECT_RESULT | NET_EVENT_WIFI_DISCONNECT_RESULT)

static struct net_mgmt_event_callback wifi_callback;
static void wifi_retry(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(wifi_retry_work, wifi_retry);
static uint32_t wifi_retry_s = WIFI_RETRY_MIN_S;
static bool wifi_connecting; // Our own disconnect before connecting isn't a dropped connection
static bool wifi_enabled = true; // dashio_wifi_enable()

static void wifi_schedule_retry(bool wrong_password)
{
	uint32_t max_s = wrong_password ? WIFI_RETRY_WRONG_PASSWORD_S : WIFI_RETRY_MAX_S;

	if (!wifi_enabled) {
		return;
	}
	wifi_retry_s = MIN(wifi_retry_s, max_s);
	LOG_INF("WiFi retry in %u s", wifi_retry_s);
	/* On the DCM's queue: reading the stored login (PSA secure storage decrypts it) overflowed
	 * the system work queue's 1 KB stack, into main's
	 */
	k_work_reschedule_for_queue(&dashio_dcm_work_q, &wifi_retry_work, K_SECONDS(wifi_retry_s));
	wifi_retry_s = MIN(wifi_retry_s * 2, max_s);
}

static void wifi_event_handler(struct net_mgmt_event_callback *cb, uint64_t mgmt_event,
			       struct net_if *iface)
{
	const struct wifi_status *status = (const struct wifi_status *)cb->info;
	int result = (status != NULL && cb->info_length >= sizeof(*status)) ? status->status : 0;

	ARG_UNUSED(iface);
	if (mgmt_event == NET_EVENT_WIFI_CONNECT_RESULT) {
		wifi_connecting = false;
		if (result == 0) {
			LOG_INF("WiFi connected");
			wifi_retry_s = WIFI_RETRY_MIN_S;
		} else {
			LOG_WRN("WiFi connection failed: %d", result);
			dashio_app_event(DASHIO_APP_EVT_WIFI_CONNECT_FAILED, NULL, result);
			wifi_schedule_retry(result == WIFI_STATUS_CONN_WRONG_PASSWORD);
		}
	} else if (mgmt_event == NET_EVENT_WIFI_DISCONNECT_RESULT && !wifi_connecting) {
		LOG_WRN("WiFi disconnected: %d", result);
		wifi_schedule_retry(false);
	}
}

int dashio_wifi_set_enabled(bool enable)
{
	struct net_if *iface = net_if_get_default();

	if (enable && wifi_enabled) {
		return 0; // Already on: don't restart a connection
	}
	wifi_enabled = enable;
	if (enable) {
		wifi_retry_s = WIFI_RETRY_MIN_S;
		return dashio_wifi_start();
	}
	k_work_cancel_delayable(&wifi_retry_work);
	if (iface == NULL) {
		return -ENODEV;
	}
	return net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);
}

int dashio_wifi_start(void)
{
	static char ssid[33];     // 32 bytes at most in WiFi
	static char wifi_psk[65]; // 64 bytes at most in WPA2
	int err;

	if (!wifi_enabled) {
		return -ECANCELED;
	}
	err = dashio_load_wifi_credentials(ssid, sizeof(ssid), wifi_psk, sizeof(wifi_psk));
	if (err) {
		LOG_WRN("No WiFi credentials: %d", err);
		return err;
	}
	err = dashio_wifi_connect(ssid, wifi_psk);
	memset(wifi_psk, 0, sizeof(wifi_psk));
	if (err) {
		/* Refused before trying the network (e.g. a password under 8 characters): no result */
		LOG_WRN("WiFi connect request failed: %d", err);
		dashio_app_event(DASHIO_APP_EVT_WIFI_CONNECT_FAILED, NULL, err);
		wifi_schedule_retry(false);
	}
	return err;
}

static void wifi_retry(struct k_work *work)
{
	ARG_UNUSED(work);
	(void)dashio_wifi_start();
}

int dashio_wifi_get_rssi(int *rssi_dbm)
{
	struct net_if *iface = net_if_get_default();
	struct wifi_iface_status status = {0};

	if (iface == NULL) {
		return -ENODEV;
	}
	if (net_mgmt(NET_REQUEST_WIFI_IFACE_STATUS, iface, &status, sizeof(status))) {
		return -EIO;
	}
	if (status.state < WIFI_STATE_ASSOCIATED) {
		return -ENOTCONN;
	}
	*rssi_dbm = status.rssi;
	return 0;
}
#endif /* CONFIG_DASHIO_WIFI */

int dashio_net_init(void)
{
	net_mgmt_init_event_callback(&l4_callback, l4_event_handler, DASH_L4_EVENT_MASK);
	net_mgmt_add_event_callback(&l4_callback);
#ifdef CONFIG_DASHIO_WIFI
	net_mgmt_init_event_callback(&wifi_callback, wifi_event_handler, DASH_WIFI_EVENT_MASK);
	net_mgmt_add_event_callback(&wifi_callback);
#endif
	conn_mgr_mon_resend_status(); // In case the network came up before this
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
	wifi_connecting = true;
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
	if (ret) {
		wifi_connecting = false;
	}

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

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_WIFI)
/* The app set a new WiFi login: connect with it, unless WiFi is turned off */
static void wifi_login_event(const struct dashio_app_event_msg *evt)
{
	if (evt->event == DASHIO_APP_EVT_WIFI_LOGIN_SET) {
		/* A new login starts the backoff again, not after the old one's 5 min */
		k_work_cancel_delayable(&wifi_retry_work);
		wifi_retry_s = WIFI_RETRY_MIN_S;
		(void)dashio_wifi_start();
	}
}
DASHIO_EVENT_HANDLER_DEFINE(wifi_login, 5, wifi_login_event);
#endif
