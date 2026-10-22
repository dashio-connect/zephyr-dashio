/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The Dash server, over WiFi (MQTT) or LTE: starting the connection, the login the Dash app sets,
 * what the device sends each time it connects (STE, CLK), the clock, and whether a Dash app is
 * watching. Run on the DCM's work queue, through its message and event handlers.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/clock.h>

#include <dashio.h>
#include <dashio_internals.h>
#include <dashio_mqtt_conn.h>

LOG_MODULE_REGISTER(dashio_server, CONFIG_DASHIO_LOG_LEVEL);

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
static char dash_username[64];
static char dash_password[64];
#endif

static bool mqtt_is_initialized;

void dashio_server_start(void)
{
	const char *username = CONFIG_DASHIO_DASH_USERNAME;
	const char *password = CONFIG_DASHIO_DASH_PASSWORD;

	if (mqtt_is_initialized) {
		return;
	}
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
	/* Credentials the app has set, or else the built-in ones */
	if (dashio_load_dash_credentials(dash_username, sizeof(dash_username), dash_password,
					 sizeof(dash_password)) == 0) {
		username = dash_username;
		password = dash_password;
	}
#endif
	if (username[0] == '\0') {
		LOG_WRN("No Dash server login: MQTT not started");
		return;
	}
	if (mqtt_conn_init(username, password)) {
		mqtt_is_initialized = true;
	} else {
		LOG_ERR("MQTT not started");
	}
}

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
/* The app set a new login: connect with it */
static void dash_login_set(void)
{
	if (!mqtt_is_initialized) {
		dashio_server_start();
		return;
	}
	if (dashio_load_dash_credentials(dash_username, sizeof(dash_username), dash_password,
					 sizeof(dash_password)) == 0) {
		(void)dashio_mqtt_set_login(dash_username, dash_password);
	}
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
	if (dashio_mqtt_is_connected()) {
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

#if !IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER) // It asks for the time itself, and sets it
/* Ask the Dash server for the time: it replies with CLK */
static void request_clock(void)
{
	char message[DASHIO_MAX_DEVICE_ID_LEN + 8];

	if (make_clk_request_msg(message, sizeof(message)) > 0) {
		(void)dashio_send_announce(message);
	}
}

static enum dashio_msg_result clock_msg(dashio_rx_msg_t *msg)
{
	time_t epoch = msg->control_data.dsm_request.from_time;
	struct timespec now = {.tv_sec = epoch};

	if (epoch < DASHIO_VALID_TIME || sys_clock_settime(SYS_CLOCK_REALTIME, &now) != 0) {
		LOG_WRN("Time from the Dash server not set: %lld", (long long)epoch);
		return DASHIO_MSG_DONE;
	}
	dashio_app_event(DASHIO_APP_EVT_CLOCK_SET, NULL, epoch);
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(server_clock, DASHIO_CONTROL_CLOCK, clock_msg);
#endif

#if CONFIG_DASHIO_MQTT_APP_TIMEOUT > 0
/*
 * Whether a Dash app is watching over MQTT: the app sends CONNECT about once a minute while it's
 * open. Until one does, broadcast control updates aren't published to MQTT (see tx_address()).
 */
static atomic_t mqtt_app_active;

static void mqtt_app_set_active(bool active)
{
	if (atomic_set(&mqtt_app_active, active) == active) {
		return;
	}
	LOG_INF("Dash app %s over MQTT", active ? "active" : "inactive");
	dashio_app_event(active ? DASHIO_APP_EVT_MQTT_APP_ACTIVE : DASHIO_APP_EVT_MQTT_APP_INACTIVE,
			 NULL, 0);
}

static void mqtt_app_timeout(struct k_work *work)
{
	ARG_UNUSED(work);
	mqtt_app_set_active(false);
}

static K_WORK_DELAYABLE_DEFINE(mqtt_app_timeout_work, mqtt_app_timeout);

/* A CONNECT or WHO: over MQTT, an app is watching */
static enum dashio_msg_result mqtt_app_seen(dashio_rx_msg_t *msg)
{
	if (msg->dashio_from_connection.connection == DASHIO_MQTT_CONN) {
		k_work_reschedule_for_queue(&dashio_dcm_work_q, &mqtt_app_timeout_work,
					    K_SECONDS(CONFIG_DASHIO_MQTT_APP_TIMEOUT));
		mqtt_app_set_active(true);
	}
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(server_who, DASHIO_CONTROL_WHO, mqtt_app_seen);
DASHIO_MSG_HANDLER_DEFINE(server_connect, DASHIO_CONTROL_CONNECT, mqtt_app_seen);

/* MQTT disconnected: no app is watching until the next CONNECT */
static void mqtt_app_reset(void)
{
	(void)k_work_cancel_delayable(&mqtt_app_timeout_work);
	mqtt_app_set_active(false);
}

bool dashio_mqtt_app_active(void)
{
	return atomic_get(&mqtt_app_active);
}
#else
static void mqtt_app_reset(void)
{
}

bool dashio_mqtt_app_active(void)
{
	return dashio_mqtt_is_connected();
}
#endif

static void server_event(const struct dashio_app_event_msg *evt)
{
	switch (evt->event) {
	case DASHIO_APP_EVT_MQTT_CONNECTED: {
#if !IS_ENABLED(CONFIG_DASHIO_LTE) // The LTE modem driver sends ONLINE and the WHO announce
		dashio_connection_t conn = evt->conn;

		dashio_send_mqtt_on_connect_message(&conn);
#endif
		send_server_stores(); // STE for the controls the server keeps
#if !IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
		request_clock();
#endif
	} break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
		mqtt_app_reset(); // The MQTT thread reconnects by itself
		break;
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	case DASHIO_APP_EVT_NETWORK_UP:
		dashio_server_start();
		dashio_mqtt_network(true);
		break;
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
