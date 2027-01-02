/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The Dash server, over WiFi (MQTT) or LTE: which of the two is enabled, starting them, the login
 * the Dash app sets, what the device sends each time it connects (ONLINE, WHO, STE, CLK), and
 * whether a Dash app is watching. Run on the DCM's work queue, through its message and event
 * handlers.
 */

#include <stdlib.h>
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
static bool mqtt_enabled =
	IS_ENABLED(CONFIG_DASHIO_MQTT) && !IS_ENABLED(CONFIG_DASHIO_DASH_SERVER_DEFAULT_LTE);
static bool lte_enabled =
	IS_ENABLED(CONFIG_DASHIO_LTE) && !IS_ENABLED(CONFIG_DASHIO_DASH_SERVER_DEFAULT_WIFI);
static bool suspended;

static bool *transport_enabled(dashio_connection_type transport)
{
	return (transport == DASHIO_LTE_CONN) ? &lte_enabled : &mqtt_enabled;
}

/* Turn a transport on or off when that's changed; *on is whether it was last told to run */
static void apply_transport(bool *on, bool want, int (*set_enabled)(bool enable))
{
	if (want != *on) {
		*on = want;
		(void)set_enabled(want);
	}
}

/* Tell the transports whether to run. Call with transport_lock held. */
static void apply_transports(void)
{
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	static bool mqtt_on = true; // The transports start out wanted

	apply_transport(&mqtt_on, mqtt_enabled && !suspended, dashio_mqtt_set_enabled);
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	static bool lte_on = true;

	apply_transport(&lte_on, lte_enabled && !suspended, dashio_lte_set_enabled);
#endif
}

void dashio_server_retry_now(void)
{
	k_mutex_lock(&transport_lock, K_FOREVER);
	bool lte = lte_enabled;
	bool mqtt = mqtt_enabled;

	k_mutex_unlock(&transport_lock);
	if (dashio_server_connected()) {
		return;
	}
	if (lte) {
		(void)dashio_lte_retry_now();
	} else if (mqtt) {
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
		dashio_mqtt_retry_now();
#endif
	}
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

#if IS_ENABLED(CONFIG_DASHIO_CONNECT_ON_ALARM)
/*
 * Alarms held until the Dash server is connected (CONFIG_DASHIO_CONNECT_ON_ALARM). They're sent on
 * the DCM's queue after ONLINE and WHO (server_event()), and an alarm brings the connection up:
 * the transport the app last enabled, turned on if both are off and off again once they're sent.
 */
struct held_alarm {
	char id[DASHIO_CONTROL_ID_LEN + 1];
	char header[CONFIG_DASHIO_ALARM_TEXT_LEN + 1];
	char body[CONFIG_DASHIO_ALARM_TEXT_LEN + 1];
};

K_MSGQ_DEFINE(held_alarms, sizeof(struct held_alarm), CONFIG_DASHIO_ALARM_QUEUE_LEN, 4);
static atomic_t alarm_ready; /* Connected, ONLINE and WHO sent */
static bool alarm_forced;    /* The library turned alarm_transport on, for alarms */
static dashio_connection_type alarm_transport =
	IS_ENABLED(CONFIG_DASHIO_DASH_SERVER_DEFAULT_LTE) || !IS_ENABLED(CONFIG_DASHIO_MQTT)
		? DASHIO_LTE_CONN
		: DASHIO_MQTT_CONN;

/* Call with transport_lock held */
static void alarm_transport_set_by_app(dashio_connection_type transport, bool enable)
{
	if (enable) {
		alarm_transport = transport;
	}
	alarm_forced = false; /* The app's choice from now on */
}

static void alarm_work_handler(struct k_work *work);
static K_WORK_DEFINE(alarm_work, alarm_work_handler);

static void alarms_kick(void)
{
	if (k_msgq_num_used_get(&held_alarms) > 0) {
		dashio_work_submit(&alarm_work);
	}
}

bool dashio_server_alarm_ready(void)
{
	return atomic_get(&alarm_ready) && dashio_server_connected();
}

int dashio_server_hold_alarm(const char *control_id, const char *header, const char *body)
{
	struct held_alarm alarm;

	snprintk(alarm.id, sizeof(alarm.id), "%s", control_id);
	int header_len = snprintk(alarm.header, sizeof(alarm.header), "%s", header);
	int body_len = snprintk(alarm.body, sizeof(alarm.body), "%s", body);

	if (header_len >= (int)sizeof(alarm.header) || body_len >= (int)sizeof(alarm.body)) {
		LOG_WRN("Alarm %s cut to CONFIG_DASHIO_ALARM_TEXT_LEN to hold it", control_id);
	}
	while (k_msgq_put(&held_alarms, &alarm, K_NO_WAIT) != 0) {
		struct held_alarm oldest;

		if (k_msgq_get(&held_alarms, &oldest, K_NO_WAIT) == 0) {
			LOG_WRN("Held alarm %s dropped: CONFIG_DASHIO_ALARM_QUEUE_LEN held",
				oldest.id);
		}
	}
	LOG_INF("Alarm %s held until the Dash server is connected", control_id);
	dashio_work_submit(&alarm_work);
	return 0;
}

/* On the DCM's queue, once ONLINE and WHO have gone */
static void send_held_alarms(void)
{
	struct held_alarm alarm;

	while (k_msgq_get(&held_alarms, &alarm, K_NO_WAIT) == 0) {
		int err = dashio_send_alarm_now(alarm.id, alarm.header, alarm.body);

		if (err != 0) {
			LOG_WRN("Held alarm %s not sent: %d", alarm.id, err);
		} else {
			LOG_INF("Held alarm %s sent", alarm.id);
		}
	}
	k_mutex_lock(&transport_lock, K_FOREVER);
	if (alarm_forced) {
		/* Stopping sends what's queued first, then OFFLINE */
		alarm_forced = false;
		*transport_enabled(alarm_transport) = false;
		apply_transports();
		LOG_INF("Alarms sent: the Dash server connection off again");
	}
	k_mutex_unlock(&transport_lock);
}

static void alarm_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	if (k_msgq_num_used_get(&held_alarms) == 0) {
		return;
	}
	if (atomic_get(&alarm_ready)) {
		send_held_alarms();
		return;
	}
	if (dashio_server_connected()) {
		return; /* ONLINE and WHO first: server_event() sends them */
	}
	k_mutex_lock(&transport_lock, K_FOREVER);
	if (suspended) {
		k_mutex_unlock(&transport_lock);
		LOG_INF("Alarms held until flight mode ends");
		return;
	}
	if (!mqtt_enabled && !lte_enabled) {
		alarm_forced = true;
		*transport_enabled(alarm_transport) = true;
		apply_transports();
		k_mutex_unlock(&transport_lock);
		LOG_INF("Connecting to the Dash server for an alarm");
		return;
	}
	k_mutex_unlock(&transport_lock);
	dashio_server_retry_now();
}

static void alarms_connected(bool connected)
{
	atomic_set(&alarm_ready, connected);
	if (connected) {
		send_held_alarms();
	} else {
		alarms_kick(); /* Held ones: reconnect now */
	}
}
#else
static void alarm_transport_set_by_app(dashio_connection_type transport, bool enable)
{
	ARG_UNUSED(transport);
	ARG_UNUSED(enable);
}

static void alarms_kick(void)
{
}

static void alarms_connected(bool connected)
{
	ARG_UNUSED(connected);
}
#endif

/*
 * The other transport must be off and disconnected: turned off, it takes a few seconds to say
 * OFFLINE and disconnect, and a login meanwhile would end its session and publish its will.
 */
int dashio_server_enable(dashio_connection_type transport, bool enable)
{
	if (!(transport == DASHIO_MQTT_CONN && IS_ENABLED(CONFIG_DASHIO_MQTT)) &&
	    !(transport == DASHIO_LTE_CONN && IS_ENABLED(CONFIG_DASHIO_LTE))) {
		return -ENOTSUP;
	}
	dashio_connection_type other =
		(transport == DASHIO_MQTT_CONN) ? DASHIO_LTE_CONN : DASHIO_MQTT_CONN;

	k_mutex_lock(&transport_lock, K_FOREVER);
	if (enable && (*transport_enabled(other) || transport_connected(other))) {
		k_mutex_unlock(&transport_lock);
		return -EBUSY;
	}
	*transport_enabled(transport) = enable;
	alarm_transport_set_by_app(transport, enable);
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
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	if (suspend) { /* Radios off: not asleep in PSM, which still wakes for the network */
		dashio_lte_power_down();
	}
#endif
	if (!suspend) {
		alarms_kick(); /* Alarms held through flight mode */
	}
}

dashio_connection_type dashio_server_transport(void)
{
	return lte_enabled ? DASHIO_LTE_CONN : DASHIO_MQTT_CONN;
}

bool dashio_server_connected(void)
{
	return transport_connected(DASHIO_MQTT_CONN) || transport_connected(DASHIO_LTE_CONN);
}

/* The login: the one the app has set, or else the built-in one. False if it has no username. */
static bool find_login(const char **username, const char **password)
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
	return (*username)[0] != '\0';
}

/* The login to connect with. False if there's none. */
static bool load_login(const char **username, const char **password)
{
	if (!find_login(username, password)) {
		LOG_WRN("No Dash server login: not connecting to the server");
		return false;
	}
	/* With CONFIG_DASHIO_CERT the certificate may do without, which each session checks */
	if (!IS_ENABLED(CONFIG_DASHIO_CERT) && (*password)[0] == '\0') {
		LOG_WRN(DASHIO_NO_PASSWORD_TEXT);
		return false;
	}
	return true;
}

int dashio_server_username(char *out, size_t size)
{
	const char *username;
	const char *password;

	if (!find_login(&username, &password)) {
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
	if (IS_ENABLED(CONFIG_DASHIO_SAF)) {
		/*
		 * With store and forward the device asks the server to hold the app's
		 * commands while the device is away, and to end them with SAF END. The bare form
		 * means on. The server remembers it, so the first connection's WHO comes before it
		 * takes effect. The Dash app's SaF switch, once used, overrides it.
		 */
		char message[DASHIO_MAX_DEVICE_ID_LEN + 16];

		if (make_ste_msg("SAF", NULL, message, sizeof(message)) > 0) {
			(void)dashio_send_announce(message);
		}
	}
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

/*
 * The layout for the Dash server, which keeps a copy for the Dash apps. It asks with CFG, ID DASH.
 * A layout that fits the connection's largest message goes whole on announce, as the CFG reply an
 * app gets. A longer one (an LTE modem's publish limit) goes in DATA CFG SVR_UPD chunks, each
 * answered with SVR_ACK, or SVR_NACK to send it again; a chunk is also sent again when no answer
 * comes, up to LAYOUT_RESENDS times, then the upload is given up. The server asks again at the
 * next WHO.
 */
#define LAYOUT_CHUNK_MAX    1000 /* Characters of C64 in a chunk, as DashIO's other gateways send */
#define LAYOUT_PLAIN_HEADER 64   /* Room for the fields around a whole layout */
#define LAYOUT_CHUNK_HEADER 192  /* Room for the fields and JSON around a chunk */
#define LAYOUT_ACK_TIMEOUT  K_SECONDS(4) /* An ACK over LTE took 2.2 s */
#define LAYOUT_RESENDS      3

static struct {
	dashio_connection_t conn;
	const char *c64;
	size_t len;
	size_t chunk_size;
	uint16_t chunk; /* From 1, the chunk waiting for its answer */
	uint16_t num_chunks;
	uint8_t resends;
	uint8_t column;
	bool active;
	char layout_id[DASHIO_LAYOUT_ID_LEN];
} layout_upload;

static void layout_upload_timeout(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(layout_upload_work, layout_upload_timeout);
static void layout_upload_ended(int err);

static void layout_send_chunk(void)
{
	size_t offset = (size_t)(layout_upload.chunk - 1) * layout_upload.chunk_size;
	size_t len = MIN(layout_upload.chunk_size, layout_upload.len - offset);
	const char *data = layout_upload.c64 + offset;
	uint64_t hash = fnv1a_hash(data, len);
	char json[96 + DASHIO_LAYOUT_ID_LEN]; /* The fields, the numbers and the hashes */

	snprintk(json, sizeof(json),
		 "{\"layoutID\":\"%s\",\"columnNo\":%u,\"chunkNum\":%u,\"numChunks\":%u,"
		 "\"hash\":\"%016llx\"}",
		 layout_upload.layout_id, layout_upload.column, layout_upload.chunk,
		 layout_upload.num_chunks, (unsigned long long)hash);
	int err = dashio_send_data_msg_n(&layout_upload.conn, "CFG", "SVR_UPD", json, data, len);

	if (err < 0) {
		LOG_WRN("Layout chunk %u not sent: %d", layout_upload.chunk, err);
	}
	/* Sent again if no answer comes, as when it wasn't sent */
	dashio_work_reschedule(&layout_upload_work, LAYOUT_ACK_TIMEOUT);
}

/* err: what to give up with, -ETIMEDOUT for no answer, -EIO for refusals */
static void layout_resend(int err)
{
	if (layout_upload.resends >= LAYOUT_RESENDS) {
		LOG_WRN("Layout chunk %u not taken by the Dash server", layout_upload.chunk);
		layout_upload_ended(err);
		return;
	}
	layout_upload.resends++;
	layout_send_chunk();
}

static void layout_upload_timeout(struct k_work *work)
{
	ARG_UNUSED(work);
	if (layout_upload.active) {
		layout_resend(-ETIMEDOUT);
	}
}

void dashio_server_layout_reply(bool ack, const char *json)
{
	const char *field = json != NULL ? strstr(json, "\"chunkNum\"") : NULL;
	const char *colon = field != NULL ? strchr(field, ':') : NULL;

	/* Only the answer for the chunk waiting: a late one for a chunk sent twice is old news */
	if (!layout_upload.active || colon == NULL ||
	    strtol(colon + 1, NULL, 10) != layout_upload.chunk) {
		return;
	}
	if (!ack) {
		layout_resend(-EIO);
	} else if (layout_upload.chunk >= layout_upload.num_chunks) {
		layout_upload_ended(0);
	} else {
		layout_upload.chunk++;
		layout_upload.resends = 0;
		layout_send_chunk();
	}
}

void dashio_send_config_to_server(uint8_t columns)
{
	uint8_t column = dashio_map_screen_number(columns ? columns : 1);
	const char *c64 = dashio_layout_c64(column);
	dashio_connection_t conn;

	if (c64 == NULL) {
		return; /* The server stores nothing */
	}
	dashio_conn_dash_server_init(&conn, DASHIO_MQTT_MSG_ANNOUNCE);
	size_t len = strlen(c64);
	size_t max = dashio_conn_max_message_len(&conn);

	if (max == 0 || len + LAYOUT_PLAIN_HEADER <= max) {
		(void)dashio_send_config_c64(&conn, DASHIO_SERVER_CFG_ID, c64);
		return;
	}
	if (max <= LAYOUT_CHUNK_HEADER) {
		LOG_WRN("The Dash server's connection is too small for the layout");
		return;
	}
	if (layout_upload.active) {
		(void)k_work_cancel_delayable(&layout_upload_work); /* Asked again: start again */
	}
	/* The uploaded layout's own hash: with several, WHO lists one for each column count */
	snprintk(layout_upload.layout_id, sizeof(layout_upload.layout_id), "#%016llx",
		 (unsigned long long)fnv1a_hash(c64, len));
	layout_upload.conn = conn;
	layout_upload.c64 = c64;
	layout_upload.len = len;
	layout_upload.column = column;
	layout_upload.chunk_size = MIN(LAYOUT_CHUNK_MAX, max - LAYOUT_CHUNK_HEADER);
	layout_upload.num_chunks = DIV_ROUND_UP(len, layout_upload.chunk_size);
	layout_upload.chunk = 1;
	layout_upload.resends = 0;
	layout_upload.active = true;
	LOG_INF("Layout to the Dash server in %u chunks", layout_upload.num_chunks);
	layout_send_chunk();
}

/* The connection dropped: the server asks again at the next WHO */
static void layout_upload_stop(void)
{
	if (layout_upload.active) {
		(void)k_work_cancel_delayable(&layout_upload_work);
		layout_upload_ended(-ENOTCONN);
	}
}

#if IS_ENABLED(CONFIG_DASHIO_SAF)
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

static bool saf_end_held; /* END came while the server's layout was uploading */

/* Ends the wait with err, if it's still waiting */
static void saf_stop(int err)
{
	if (k_work_delayable_is_pending(&saf_timeout_work)) {
		(void)k_work_cancel_delayable(&saf_timeout_work);
		/* The layout the server asked for (before END) goes first: a device that
		 * disconnects on SAF_ENDED would cut it off */
		if (err == 0 && layout_upload.active) {
			saf_end_held = true;
			return;
		}
		saf_ended(err);
	}
}

static void saf_layout_uploaded(void)
{
	if (saf_end_held) {
		saf_end_held = false;
		saf_ended(0);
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

static void saf_layout_uploaded(void)
{
}
#endif

static void layout_upload_ended(int err)
{
	layout_upload.active = false;
	if (err == 0) {
		LOG_INF("Layout sent to the Dash server");
	} else {
		LOG_WRN("Layout not sent to the Dash server: %d", err);
	}
	saf_layout_uploaded();
}

static void server_event(const struct dashio_app_event_msg *evt)
{
	switch (evt->event) {
	case DASHIO_APP_EVT_MQTT_CONNECTED:
	case DASHIO_APP_EVT_LTE_CONNECTED: {
		dashio_connection_t conn = evt->conn;

		dashio_send_mqtt_on_connect_message(&conn);
		saf_wait(&conn);      // The held commands follow WHO
		send_server_stores(); // STE for the controls the server keeps
		request_clock();
		alarms_connected(true); // After ONLINE and WHO
	} break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
	case DASHIO_APP_EVT_LTE_DISCONNECTED:
		server_app_reset(); // The transport reconnects by itself
		layout_upload_stop();
		saf_stop(-ENOTCONN);
		alarms_connected(false);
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
