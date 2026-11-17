/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The Dash server, over WiFi (MQTT) or LTE: which of the two is enabled, starting them, the login
 * the Dash app sets, what the device sends each time it connects (ONLINE, WHO, STE, CLK), and
 * whether a Dash app is watching. Run on the DCM's work queue, through its message and event handlers.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/clock.h>

#include <dashio.h>
#include <dashio_internals.h>
#include "dashio_layout.h"
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
#include <dashio_mqtt_conn.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
#include <dashio_lte_conn.h>
#endif

LOG_MODULE_REGISTER(dashio_server, CONFIG_DASHIO_LOG_LEVEL);

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
static char dash_username[64];
static char dash_password[64];
#endif

/*
 * The Dash server's transports, WiFi MQTT and LTE. Only one is enabled at a time: both would log
 * in with the same device ID, and the broker would drop one session and publish its will.
 * Flight mode suspends whichever is enabled.
 */
static K_MUTEX_DEFINE(transport_lock);
static bool mqtt_enabled = IS_ENABLED(CONFIG_DASHIO_MQTT) &&
			   !IS_ENABLED(CONFIG_DASHIO_DASH_SERVER_DEFAULT_LTE);
static bool lte_enabled = IS_ENABLED(CONFIG_DASHIO_LTE) &&
			  !IS_ENABLED(CONFIG_DASHIO_DASH_SERVER_DEFAULT_WIFI);
static bool suspended;

/* Tell the transports whether to run. Call with transport_lock held. */
static void apply_transports(void)
{
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	static bool mqtt_on = true; // The transports start out wanted
	bool mqtt_want = mqtt_enabled && !suspended;

	if (mqtt_want != mqtt_on) {
		mqtt_on = mqtt_want;
		(void)dashio_mqtt_set_enabled(mqtt_want);
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	static bool lte_on = true;
	bool lte_want = lte_enabled && !suspended;

	if (lte_want != lte_on) {
		lte_on = lte_want;
		(void)dashio_lte_set_enabled(lte_want);
	}
#endif
}

static bool transport_connected(dashio_connection_type transport)
{
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	if (transport == DASHIO_MQTT_CONN) {
		return dashio_mqtt_is_connected();
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	if (transport == DASHIO_LTE_CONN) {
		return dashio_lte_is_connected();
	}
#endif
	return false;
}

/*
 * The other transport must be off and disconnected: turned off, it takes a few seconds to say
 * OFFLINE and disconnect, and a login meanwhile would end its session and publish its will.
 */
int dashio_server_enable(dashio_connection_type transport, bool enable)
{
	bool *mine;
	bool other;
	dashio_connection_type other_transport;

	if (transport == DASHIO_MQTT_CONN && IS_ENABLED(CONFIG_DASHIO_MQTT)) {
		mine = &mqtt_enabled;
		other = lte_enabled;
		other_transport = DASHIO_LTE_CONN;
	} else if (transport == DASHIO_LTE_CONN && IS_ENABLED(CONFIG_DASHIO_LTE)) {
		mine = &lte_enabled;
		other = mqtt_enabled;
		other_transport = DASHIO_MQTT_CONN;
	} else {
		return -ENOTSUP;
	}
	k_mutex_lock(&transport_lock, K_FOREVER);
	if (enable && (other || transport_connected(other_transport))) {
		k_mutex_unlock(&transport_lock);
		return -EBUSY;
	}
	*mine = enable;
	apply_transports();
	k_mutex_unlock(&transport_lock);
	return 0;
}

void dashio_server_suspend(bool suspend)
{
	k_mutex_lock(&transport_lock, K_FOREVER);
	suspended = suspend;
	apply_transports();
	k_mutex_unlock(&transport_lock);
}

dashio_connection_type dashio_server_transport(void)
{
	return lte_enabled ? DASHIO_LTE_CONN : DASHIO_MQTT_CONN;
}

bool dashio_server_connected(void)
{
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	if (dashio_mqtt_is_connected()) {
		return true;
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	if (dashio_lte_is_connected()) {
		return true;
	}
#endif
	return false;
}

/* The login: the one the app has set, or else the built-in one. False if there's none. */
static bool load_login(const char **username, const char **password)
{
	*username = CONFIG_DASHIO_DASH_USERNAME;
	*password = CONFIG_DASHIO_DASH_PASSWORD;
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
	if (dashio_load_dash_credentials(dash_username, sizeof(dash_username), dash_password,
					 sizeof(dash_password)) == 0) {
		*username = dash_username;
		*password = dash_password;
	}
#endif
	if ((*username)[0] == '\0') {
		LOG_WRN("No Dash server login: not connecting to the server");
		return false;
	}
	return true;
}

int dashio_server_username(char *out, size_t size)
{
	const char *username;
	const char *password;

	if (!load_login(&username, &password)) {
		return -ENOENT;
	}
	if (strlen(username) >= size) {
		return -ENOMEM;
	}
	strcpy(out, username);
	return 0;
}

#if IS_ENABLED(CONFIG_DASHIO_LTE)
static bool lte_is_initialized;

/* Start LTE, at startup: the modem powers up if LTE is enabled */
static void lte_start(const char *username, const char *password)
{
	if (!lte_is_initialized) {
		lte_is_initialized = lte_conn_init(username, password);
	}
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
static bool mqtt_is_initialized;

/* Start WiFi MQTT, when the network first comes up: it connects if MQTT is enabled */
static void mqtt_start(const char *username, const char *password)
{
	if (!mqtt_is_initialized) {
		mqtt_is_initialized = mqtt_conn_init(username, password);
		if (!mqtt_is_initialized) {
			LOG_ERR("MQTT not started");
		}
	}
}
#endif

void dashio_server_start(void)
{
	const char *username;
	const char *password;

	k_mutex_lock(&transport_lock, K_FOREVER);
	apply_transports(); // Before starting, so a disabled transport doesn't connect at all
	k_mutex_unlock(&transport_lock);
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	if (load_login(&username, &password)) {
		lte_start(username, password);
	}
#else
	ARG_UNUSED(username);
	ARG_UNUSED(password);
#endif
}

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
/* The app set a new login: connect with it */
static void dash_login_set(void)
{
	const char *username;
	const char *password;

	if (!load_login(&username, &password)) {
		return;
	}
	/* A transport not yet started starts with it */
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	if (mqtt_is_initialized) {
		(void)dashio_mqtt_set_login(username, password);
	} else if (dashio_network_up()) {
		mqtt_start(username, password);
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	if (lte_is_initialized) {
		(void)dashio_lte_set_login(username, password);
	} else {
		lte_start(username, password);
	}
#endif
}
#endif

/* The controls whose history the Dash server keeps, announced with STE each time MQTT connects */
struct server_store {
	dashio_controls_t type;
	char control_id[DASHIO_MAX_CONTROL_ID_LEN + 1];
};

static struct server_store server_stores[CONFIG_DASHIO_SERVER_STORE_COUNT];
static size_t server_store_count;
static K_MUTEX_DEFINE(server_store_lock);

static const char *stored_type_str(dashio_controls_t type)
{
	switch (type) {
	case DASHIO_CONTROL_TIME_GRAPH:
		return "TGRPH";
	case DASHIO_CONTROL_LOG:
		return "LOG";
	case DASHIO_CONTROL_MAP:
		return "MAP";
	default:
		return NULL;
	}
}

static void send_ste(const struct server_store *store)
{
	char message[DASHIO_MAX_DEVICE_ID_LEN + DASHIO_MAX_CONTROL_ID_LEN + 16];

	if (make_ste_msg(stored_type_str(store->type), store->control_id, message,
			 sizeof(message)) > 0) {
		(void)dashio_send_announce(message);
	}
}

int dashio_storage_enable(dashio_controls_t control_type, const char *control_id)
{
	struct server_store store = {.type = control_type};

	if (stored_type_str(control_type) == NULL || control_id == NULL ||
	    strlen(control_id) > DASHIO_MAX_CONTROL_ID_LEN) {
		return -EINVAL;
	}
	strcpy(store.control_id, control_id);
	k_mutex_lock(&server_store_lock, K_FOREVER);
	for (size_t i = 0; i < server_store_count; i++) {
		if (server_stores[i].type == control_type &&
		    strcmp(server_stores[i].control_id, control_id) == 0) {
			k_mutex_unlock(&server_store_lock);
			return 0;
		}
	}
	if (server_store_count == ARRAY_SIZE(server_stores)) {
		k_mutex_unlock(&server_store_lock);
		LOG_ERR("No room for %s: CONFIG_DASHIO_SERVER_STORE_COUNT", control_id);
		return -ENOMEM;
	}
	server_stores[server_store_count++] = store;
	k_mutex_unlock(&server_store_lock);
	if (dashio_server_connected()) {
		send_ste(&store);
	}
	return 0;
}

static void send_server_stores(void)
{
	k_mutex_lock(&server_store_lock, K_FOREVER);
	for (size_t i = 0; i < server_store_count; i++) {
		send_ste(&server_stores[i]);
	}
	k_mutex_unlock(&server_store_lock);
}

/* Ask the Dash server for the time: its CLK reply sets the clock (dashio_clock.c) */
static void request_clock(void)
{
	char message[DASHIO_MAX_DEVICE_ID_LEN + 8];

	if (make_clk_request_msg(message, sizeof(message)) > 0) {
		(void)dashio_send_announce(message);
	}
}

#if CONFIG_DASHIO_MQTT_APP_TIMEOUT > 0
/*
 * Whether a Dash app is watching through the Dash server: the app sends CONNECT about once a
 * minute while it's open. Until one does, broadcast control updates aren't sent to the server
 * (see tx_address()).
 */
static atomic_t server_app_active;

static void server_app_set_active(bool active)
{
	if (atomic_set(&server_app_active, active) == active) {
		return;
	}
	LOG_INF("Dash app %s through the Dash server", active ? "active" : "inactive");

	dashio_connection_t conn;

	dashio_conn_dash_server_init(&conn, DASHIO_MQTT_MSG_NONE);
	dashio_app_event(active ? DASHIO_APP_EVT_SERVER_APP_ACTIVE
				: DASHIO_APP_EVT_SERVER_APP_INACTIVE,
			 &conn, 0);
}

static void server_app_timeout(struct k_work *work)
{
	ARG_UNUSED(work);
	server_app_set_active(false);
}

static K_WORK_DELAYABLE_DEFINE(server_app_timeout_work, server_app_timeout);

/* A CONNECT or WHO from the Dash server: an app is watching */
static enum dashio_msg_result server_app_seen(dashio_rx_msg_t *msg)
{
	if (dashio_conn_is_dash_server(&msg->dashio_from_connection)) {
		dashio_work_reschedule(&server_app_timeout_work,
					    K_SECONDS(CONFIG_DASHIO_MQTT_APP_TIMEOUT));
		server_app_set_active(true);
	}
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(server_who, DASHIO_CONTROL_WHO, server_app_seen);
DASHIO_MSG_HANDLER_DEFINE(server_connect, DASHIO_CONTROL_CONNECT, server_app_seen);

/* Disconnected from the server: no app is watching until the next CONNECT */
static void server_app_reset(void)
{
	(void)k_work_cancel_delayable(&server_app_timeout_work);
	server_app_set_active(false);
}

bool dashio_server_app_active(void)
{
	return atomic_get(&server_app_active);
}
#else
static void server_app_reset(void)
{
}

bool dashio_server_app_active(void)
{
	return dashio_server_connected();
}
#endif

#if DASHIO_LAYOUT_SAF
/*
 * Store and forward: the Dash server answers the device's WHO with the Dash app's held commands
 * followed by "\t<device_id>\tSAF\tEND", in one publish. They're handled in order on the DCM queue,
 * so at END every held command has been to the application's handlers. DASHIO_APP_EVT_SAF_ENDED
 * follows each connection to the server: on END, or when none comes in time or the connection
 * drops first. A device that only connects now and then waits for it before disconnecting.
 */
static dashio_connection_t saf_conn;

static void saf_ended(int err)
{
	LOG_INF("Store and forward ended: %d", err);
	dashio_app_event(DASHIO_APP_EVT_SAF_ENDED, &saf_conn, err);
}

static void saf_timeout(struct k_work *work)
{
	ARG_UNUSED(work);
	LOG_WRN("No SAF END from the Dash server");
	saf_ended(-ETIMEDOUT);
}
static K_WORK_DELAYABLE_DEFINE(saf_timeout_work, saf_timeout);

static void saf_wait(const dashio_connection_t *conn)
{
	saf_conn = *conn;
	dashio_work_reschedule(&saf_timeout_work, K_SECONDS(CONFIG_DASHIO_SAF_END_TIMEOUT));
}

/* Ends the wait with err, if it's still waiting */
static void saf_stop(int err)
{
	if (k_work_delayable_is_pending(&saf_timeout_work)) {
		(void)k_work_cancel_delayable(&saf_timeout_work);
		saf_ended(err);
	}
}

static enum dashio_msg_result saf_msg(dashio_rx_msg_t *msg)
{
	if (dashio_conn_is_dash_server(&msg->dashio_from_connection) && msg->control_id != NULL &&
	    strcmp(msg->control_id, "END") == 0) {
		saf_stop(0);
	}
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(server_saf, DASHIO_CONTROL_STORE_AND_FORWARD, saf_msg);
#else
static void saf_wait(const dashio_connection_t *conn)
{
	ARG_UNUSED(conn);
}

static void saf_stop(int err)
{
	ARG_UNUSED(err);
}
#endif

static void server_event(const struct dashio_app_event_msg *evt)
{
	switch (evt->event) {
	case DASHIO_APP_EVT_MQTT_CONNECTED:
	case DASHIO_APP_EVT_LTE_CONNECTED: {
		dashio_connection_t conn = evt->conn;

		dashio_send_mqtt_on_connect_message(&conn);
		saf_wait(&conn); // The held commands follow WHO
		send_server_stores(); // STE for the controls the server keeps
		request_clock();
	} break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
	case DASHIO_APP_EVT_LTE_DISCONNECTED:
		server_app_reset(); // The transport reconnects by itself
		saf_stop(-ENOTCONN);
		break;
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	case DASHIO_APP_EVT_NETWORK_UP: {
		const char *username;
		const char *password;

		if (load_login(&username, &password)) {
			mqtt_start(username, password);
		}
		dashio_mqtt_network(true);
	} break;
	case DASHIO_APP_EVT_NETWORK_DOWN:
		dashio_mqtt_network(false);
		break;
#endif
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
	case DASHIO_APP_EVT_DASH_LOGIN_SET:
		dash_login_set();
		break;
#endif
	default:
		break;
	}
}
/* First, so ONLINE and WHO go before the other modules' messages on connecting */
DASHIO_EVENT_HANDLER_DEFINE(server, 0, server_event);
