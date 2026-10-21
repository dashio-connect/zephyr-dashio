/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <dashio_connection_manager.h>
#include "dashio_layout.h" // Generated from the application's config_N.c64 layouts
#include <dashio_rx_msg_parser.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/clock.h>
#include <zephyr/sys/util.h> // For __builtin_popcount, ARRAY_SIZE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef CONFIG_DASHIO_BLE_SECURITY_S2
#include <dashio_ble_keys.h>
#endif
#include <dashio.h>
#include <dashio_data.h>

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
#include <dashio_ota_flash_manager.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_BLE)
#include <dashio_ble_peripheral.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_NETWORKING)
#include <dashio_network.h>
#if IS_ENABLED(CONFIG_DASHIO_TCP)
#include <dashio_tcp_conn.h>
#endif
#endif
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
#include <dashio_mqtt_conn.h> // The Dash server connection, over WiFi or LTE

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
static char dash_username[64];
static char dash_password[64];
#endif

static bool mqtt_is_initialized = false;
static void start_mqtt(void);
#endif

LOG_MODULE_REGISTER(dashio_connection_manager, CONFIG_DASHIO_LOG_LEVEL);

K_THREAD_STACK_DEFINE(dcm_stack_area, CONFIG_DASHIO_DCM_STACK_SIZE);

/*
 * A received message waiting for the DCM thread, with its own copies of the strings it points to,
 * so the transport's parser can take the next message at once.
 */
struct dcm_msg {
	dashio_rx_msg_t msg;
	char strings[CONFIG_DASHIO_RX_STRINGS_SIZE];
};

DASHIO_MEM_SLAB_DEFINE_STATIC(dcm_msg_slab, sizeof(struct dcm_msg), DCM_RX_QUEUE_SIZE, 4);

// Queue of received messages for the DCM thread, as many as the slab holds
K_MSGQ_DEFINE(dcm_rx_queue, sizeof(struct dcm_msg *), DCM_RX_QUEUE_SIZE, 4);

static k_tid_t dcm_tid = 0;
struct k_thread dcm_thread_data;

static msg_handler_entry_t handler_table[DASHIO_MAX_TOTAL_MSG_HANDLERS];
static uint16_t handler_count = 0;
static dashio_handler_t default_handler; // dashio_register_default_handler()

void dashio_register_default_handler(dashio_handler_t handler)
{
	default_handler = handler;
}

dashio_device_t dashio_device;

int dashio_register_handler(dashio_controls_t control_type, const char *control_id,
			    dashio_handler_t handler)
{
	uint64_t id_hash = fnv1a_hash(control_id, strlen(control_id));
	uint64_t key = make_combined_key(control_type, id_hash);

	// Find insertion position to keep array sorted
	int insert_pos = 0;
	while (insert_pos < handler_count && handler_table[insert_pos].combined_key < key) {
		insert_pos++;
	}

	// Registering a control again replaces its handler
	if (insert_pos < handler_count && handler_table[insert_pos].combined_key == key) {
		handler_table[insert_pos].handler = handler;
		return 0;
	}

	if (handler_count >= DASHIO_MAX_TOTAL_MSG_HANDLERS) {
		return -ENOMEM;
	}

	// Shift elements to the right to make space
	for (int i = handler_count; i > insert_pos; i--) {
		handler_table[i] = handler_table[i - 1];
	}

	// Insert the new handler
	handler_table[insert_pos] = (msg_handler_entry_t){.combined_key = key, .handler = handler};

	handler_count++;
	return 0;
}

static int handler_key_cmp(const void *key, const void *entry)
{
	uint64_t a = *(const uint64_t *)key;
	uint64_t b = ((const msg_handler_entry_t *)entry)->combined_key;

	return (a > b) - (a < b);
}

static dashio_handler_t find_msg_handler(dashio_controls_t control_type, uint64_t control_id_hash)
{
	uint64_t key = make_combined_key(control_type, control_id_hash);
	const msg_handler_entry_t *entry = bsearch(&key, handler_table, handler_count,
						   sizeof(handler_table[0]), handler_key_cmp);

	return (entry != NULL) ? entry->handler : NULL;
}

int send_rx_msg_to_dcm(const dashio_rx_msg_t *dashio_message)
{
	struct dcm_msg *dcm_msg;

	if (k_mem_slab_alloc(&dcm_msg_slab, (void **)&dcm_msg, K_NO_WAIT) != 0) {
		return -ENOMEM; // DCM_RX_QUEUE_SIZE messages already waiting
	}
	int err = dashio_rx_msg_copy(dashio_message, &dcm_msg->msg, dcm_msg->strings,
				     sizeof(dcm_msg->strings));

	if (err == 0) {
		err = k_msgq_put(&dcm_rx_queue, &dcm_msg, K_MSEC(500));
	}
	if (err != 0) {
		k_mem_slab_free(&dcm_msg_slab, dcm_msg);
	}
	return err;
}

// Function to receive messages from the queue
static int receive_rx_msg_from_dcm(dashio_rx_msg_t **msg, k_timeout_t timeout)
{
	struct dcm_msg *dcm_msg;
	int ret = k_msgq_get(&dcm_rx_queue, &dcm_msg, timeout);

	if (ret == 0) {
		*msg = &dcm_msg->msg;
	}
	return ret;
}

#if IS_ENABLED(CONFIG_DASHIO_BLE)
static void bt_ready(int err)
{
	if (err) {
		LOG_ERR("Bluetooth init failed: %d", err);
		return;
	}

	LOG_DBG("Loading BT settings...");

	int ret = settings_load_subtree("bt");
	if (ret) {
		LOG_ERR("Bluetooth settings failed (err %d)", ret);
	}

	uint8_t ble_power = 3; // nRF5430 power -40, -20, -16, -12, -8, -4, 0, +3 dBm (default is 0)
	ble_set_peripheral_power(ble_power, ble_power);

	ble_client_begin(dashio_device.device_type);

	LOG_INF("Bluetooth LE enabled");
}
#endif

/**
 * @brief Creates a formatted string with DashIO column layout revisions
 *
 * The layouts' cfgRev values (from the config_N.c64 files), comma separated, with an empty field
 * for a missing layout before the last one:
 * - All defined: 'c1,c2,c3'
 * - Only c1: 'c1'
 * - c1 and c2: 'c1,c2'
 * - c1 and c3: 'c1,,c3'
 *
 * @param buffer Pointer to the output buffer
 * @param buffer_size Size of the output buffer
 * @return Length of the formatted string, or -1 on error
 */
int dashio_format_layout_revisions(char *buffer, size_t buffer_size)
{
	/* Each layout's cfgRev, from the config_N.c64 files (dashio_layout.h); -1 for no layout */
	static const int revisions[] = {
#ifdef DASHIO_LAYOUT_COLUMN_1_REVISION
		DASHIO_LAYOUT_COLUMN_1_REVISION,
#else
		-1,
#endif
#ifdef DASHIO_LAYOUT_COLUMN_2_REVISION
		DASHIO_LAYOUT_COLUMN_2_REVISION,
#else
		-1,
#endif
#ifdef DASHIO_LAYOUT_COLUMN_3_REVISION
		DASHIO_LAYOUT_COLUMN_3_REVISION,
#else
		-1,
#endif
	};
	size_t last = 0; // Number of fields up to the last layout
	int len = 0;

	if (buffer == NULL || buffer_size == 0) {
		return -1;
	}
	buffer[0] = '\0';
	for (size_t i = 0; i < ARRAY_SIZE(revisions); i++) {
		if (revisions[i] >= 0) {
			last = i + 1;
		}
	}
	for (size_t i = 0; i < last; i++) {
		int added = (revisions[i] >= 0)
				    ? snprintf(buffer + len, buffer_size - len, "%s%d", i ? "," : "",
					       revisions[i])
				    : snprintf(buffer + len, buffer_size - len, "%s", i ? "," : "");

		if (added < 0 || (size_t)added >= buffer_size - len) {
			return -1;
		}
		len += added;
	}
	return len;
}

// init dashio and start all the connections and options.
bool dashio_init(const char *device_type, const char *device_name)
{
	bool ok = true;
	int err;

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
	dashio_ota_init();
	ota_check_and_confirm_boot();
#endif
	config_settings_init();
	err = get_hardware_device_id(dashio_device.device_id, DASHIO_MAX_DEVICE_ID_LEN);
	if (err) {
		LOG_ERR("Unable to get hardware device ID: %d", err);
		return false; // Every message carries it
	}

	snprintk(dashio_device.device_type, DASHIO_MAX_DEVICE_TYPE_LEN, "%s", device_type);

	if (dashio_format_layout_revisions(dashio_device.config_revision_str,
					   DASHIO_MAX_CFG_REV_LEN) <= 0) {
		snprintk(dashio_device.config_revision_str, DASHIO_MAX_CFG_REV_LEN, "%d", 0);
	}
	dashio_device.device_id_hash = fnv1a_hash(
		dashio_device.device_id, DASHIO_MAX_DEVICE_ID_LEN - 1); // Don't include the null

	/* The name the app has set, or else this one, saved for next time */
	if (dashio_load_device_name(dashio_device.device_name, DASHIO_MAX_DEVICE_NAME_LEN) <= 0) {
		snprintk(dashio_device.device_name, DASHIO_MAX_DEVICE_NAME_LEN, "%s", device_name);
		(void)dashio_save_device_name(device_name, strlen(device_name));
	}
	dashio_prov_load();
	dashio_button_init();

	dashio_message_system_init();
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
	if (!dashio_dsm_start()) {
		ok = false;
	}
#endif

#if IS_ENABLED(CONFIG_DASHIO_BLE)
	if (!ble_client_init(CONFIG_DASHIO_BLE_MAX_CLIENTS)) {
		LOG_ERR("BLE not started");
		ok = false;
	} else {
		err = bt_enable(&bt_ready);
		if (err) {
			LOG_ERR("Bluetooth enable failed: %d", err);
			ok = false;
		}
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_NETWORKING)
	err = dashio_net_init();
	if (err) {
		LOG_ERR("Dashio net init err: %d", err);
		ok = false;
	}
#ifdef CONFIG_DASHIO_WIFI
	(void)dashio_wifi_start(); // Retries by itself
#endif
#if IS_ENABLED(CONFIG_DASHIO_TCP)
	if (!tcp_conn_init()) {
		LOG_ERR("TCP failed to start");
		ok = false;
	}
#endif
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	start_mqtt(); // The modem connects by itself: there's no network to wait for
#endif
	dcm_tid = k_thread_create(&dcm_thread_data, dcm_stack_area,
				  K_THREAD_STACK_SIZEOF(dcm_stack_area), dcm_task_function, NULL,
				  NULL, NULL, DCM_PRIORITY, 0, K_NO_WAIT);
#if IS_ENABLED(CONFIG_THREAD_NAME)
	k_thread_name_set(dcm_tid, "DashIO Connection Manager");
#endif
	return ok;
}

#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
/* Connect to the Dash server, once the network is up */
static void start_mqtt(void)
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
#endif

#if IS_ENABLED(CONFIG_DASHIO_APP_RESET) || IS_ENABLED(CONFIG_DASHIO_APP_FACTORY_RESET)
/* Acknowledge a reset, "\t<id>\tRST[\t<action>]\n", and give it time to go */
static void reply_reset(const dashio_connection_t *to, const char *action)
{
	char message[DASHIO_MAX_DEVICE_ID_LEN + 16];
	int len = snprintk(message, sizeof(message), "\t%s\tRST%s%s\n", dashio_device.device_id,
			   action ? "\t" : "", action ? action : "");

	if (len > 0 && (size_t)len < sizeof(message)) {
		(void)dashio_send_message(message, len, to);
	}
	k_msleep(500);
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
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
#else
int dashio_storage_enable(dashio_controls_t control_type, const char *control_id)
{
	ARG_UNUSED(control_type);
	ARG_UNUSED(control_id);
	return -ENOTSUP;
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER) && !IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
/* Ask the Dash server for the time: it replies with CLK, which set_clock() takes */
static void request_clock(void)
{
	char message[DASHIO_MAX_DEVICE_ID_LEN + 8];

	if (make_clk_request_msg(message, sizeof(message)) > 0) {
		(void)dashio_send_announce(message);
	}
}

static void set_clock(time_t epoch)
{
	struct timespec now = {.tv_sec = epoch};

	if (epoch < DASHIO_VALID_TIME || sys_clock_settime(SYS_CLOCK_REALTIME, &now) != 0) {
		LOG_WRN("Time from the Dash server not set: %lld", (long long)epoch);
		return;
	}
	dashio_app_event(DASHIO_APP_EVT_CLOCK_SET, NULL, epoch);
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER) && CONFIG_DASHIO_MQTT_APP_TIMEOUT > 0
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

/* A CONNECT or WHO came from a connection: over MQTT, an app is watching */
static void mqtt_app_seen(const dashio_connection_t *from)
{
	if (from->connection != DASHIO_MQTT_CONN) {
		return;
	}
	k_work_reschedule(&mqtt_app_timeout_work, K_SECONDS(CONFIG_DASHIO_MQTT_APP_TIMEOUT));
	mqtt_app_set_active(true);
}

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
static inline void mqtt_app_seen(const dashio_connection_t *from)
{
	ARG_UNUSED(from);
}

static inline void mqtt_app_reset(void)
{
}

bool dashio_mqtt_app_active(void)
{
	return dashio_connected(DASHIO_MQTT_CONN);
}
#endif

void process_dashio_message(dashio_rx_msg_t *rx_message)
{
	dashio_dcm_process(rx_message, false);
}

void dashio_dcm_process(dashio_rx_msg_t *rx_message, bool decrypted)
{
	LOG_DBG("DCM RX control type: %d from %d%s", rx_message->control_type,
		rx_message->dashio_from_connection.connection, decrypted ? ", decrypted" : "");
	if (rx_message->control_type == DASHIO_CONTROL_WHO) {
		mqtt_app_seen(&rx_message->dashio_from_connection);
		dashio_send_who(&rx_message->dashio_from_connection);
		return;
	}
	if (rx_message->device_id_hash != dashio_device.device_id_hash) {
		// Filter out messages not for this device.
		LOG_WRN("Wrong device_id: %llu", rx_message->device_id_hash);
		return;
	}
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
	if (rx_message->dashio_from_connection.connection == DASHIO_BLE_PERIPHERAL_CONN &&
	    dashio_ble_sec_handle(rx_message, decrypted)) {
		return;
	}
#endif
	switch (rx_message->control_type) {
	case DASHIO_CONTROL_SECURITY:
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY_S2)
		/* The Dash server echoes SEC KEY once it has stored the device's new BLE key */
		if (rx_message->dashio_from_connection.connection == DASHIO_MQTT_CONN &&
		    strcmp(rx_message->control_data.sec.kind, "KEY") == 0) {
			dash_sec_keys_on_server_key(rx_message->control_data.sec.value);
		}
#endif
		break;
	case DASHIO_CONTROL_ENCRYPTED:
		break; // Only over BLE, with CONFIG_DASHIO_BLE_SECURITY
	case DASHIO_CONTROL_CONNECT:
		LOG_DBG("Rx: CONNECT");
		mqtt_app_seen(&rx_message->dashio_from_connection);
		dashio_send_connect(&rx_message->dashio_from_connection);
		break;
	case DASHIO_CONTROL_CONFIG:
		LOG_DBG("Rx: CONFIG");
		dashio_send_config_du(&rx_message->dashio_from_connection, rx_message->control_data.cfg_request.req_id);
		break;
	case DASHIO_CONTROL_STATUS:
		LOG_DBG("Rx: STATUS");
		dashio_send_status(&rx_message->dashio_from_connection);
		break;
	case DASHIO_CONTROL_DATA:
		LOG_DBG("Rx: DATA");
		process_data_message(rx_message);
		break;
	case DASHIO_CONTROL_RESET:
		LOG_DBG("Rx: Reset Request");
#if IS_ENABLED(CONFIG_DASHIO_APP_RESET)
		reply_reset(&rx_message->dashio_from_connection, NULL);
		safe_reset();
#endif
		break;
	case DASHIO_CONTROL_FACTORY_RESET:
		LOG_DBG("Rx: FACTORY RESET");
#if IS_ENABLED(CONFIG_DASHIO_APP_FACTORY_RESET)
		reply_reset(&rx_message->dashio_from_connection, "FRST");
		(void)dashio_factory_reset();
#endif
		break;
	case DASHIO_CONTROL_DEVICE_NAME:
		LOG_DBG("Rx: NAME");
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_NAME)
		dashio_set_device_name(rx_message->control_data.text);
#endif
		break;
	case DASHIO_CONTROL_WIFI:
		LOG_DBG("Rx: WIFI");
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_WIFI)
		int err = dashio_set_wifi(&rx_message->dashio_from_connection,
					  rx_message->control_data.credentials.credential,
					  rx_message->control_data.credentials.password);
		if (!err) {
			(void)dashio_wifi_start(); // Connects with them, unless WiFi is turned off
		}
#endif
		break;
	case DASHIO_CONTROL_DASHIO:
		LOG_DBG("Rx: DASHIO");
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
		if (dashio_set_dash_login(&rx_message->dashio_from_connection,
					  rx_message->control_data.credentials.credential,
					  rx_message->control_data.credentials.password) == 0) {
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
			/* Connect to the Dash server with the new login */
			if (mqtt_is_initialized) {
				(void)dashio_mqtt_set_login(
					rx_message->control_data.credentials.credential,
					rx_message->control_data.credentials.password);
			} else {
				start_mqtt();
			}
#endif
		}
#endif
		break;
	case DASHIO_EVENT_MQTT:
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
		LOG_DBG("DASHIO MQTT EVENT: %d", rx_message->control_data.dashio_event);
		switch (rx_message->control_data.dashio_event) {
		case DASHIO_MQTT_EVT_CONNECTED:
			dashio_app_event(DASHIO_APP_EVT_MQTT_CONNECTED, NULL, 0);
#if !IS_ENABLED(CONFIG_DASHIO_LTE) // The LTE modem driver sends ONLINE and the WHO announce
			LOG_DBG("Sending announce");
			dashio_send_mqtt_on_connect_message(&rx_message->dashio_from_connection);
#endif
			send_server_stores(); // STE for the controls the server keeps
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
			/* Asks for the time, then uploads what it stored */
			dashio_dsm_mqtt_connected();
#else
			request_clock();
#endif
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY_S2) && !IS_ENABLED(CONFIG_DASHIO_LTE)
			dash_sec_keys_on_mqtt_connected(); // Announce a new or unconfirmed BLE key (LTE: the driver)
#endif
			break;
		case DASHIO_MQTT_EVT_DISCONNECTED:
			/* The MQTT thread reconnects by itself */
			mqtt_app_reset();
			dashio_app_event(DASHIO_APP_EVT_MQTT_DISCONNECTED, NULL, 0);
			break;
		default:
			break;
		}
#endif
		break;
	case DASHIO_EVENT_BLE:
#if IS_ENABLED(CONFIG_DASHIO_BLE)
#endif
		break;
	case DASHIO_EVENT_NET:
#if IS_ENABLED(CONFIG_DASHIO_NETWORKING)
		LOG_DBG("DASHIO_EVENT_NET: %d", rx_message->control_data.dashio_event);
		switch (rx_message->control_data.dashio_event) {
		case DASHIO_NET_EVT_UP:
			dashio_app_event(DASHIO_APP_EVT_NETWORK_UP, NULL, 0);
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
			start_mqtt();
			dashio_mqtt_network(true);
#endif
			break;
		case DASHIO_NET_EVT_DOWN:
			dashio_app_event(DASHIO_APP_EVT_NETWORK_DOWN, NULL, 0);
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
			dashio_mqtt_network(false);
#endif
			break;
		default:
			break;
		}
#endif
		break;
	case DASHIO_EVENT_WIFI:
		break;
	case DASHIO_CONTROL_CLOCK:
		LOG_DBG("Rx: CLK");
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
		/* Sets the clock, then asks the Dash server which stored values it wants */
		dashio_dsm_set_time(rx_message->control_data.dsm_request.from_time);
#elif IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
		set_clock(rx_message->control_data.dsm_request.from_time);
#endif
		break;
	case DASHIO_CONTROL_LOG:
	case DASHIO_CONTROL_TIME_GRAPH:
	case DASHIO_CONTROL_MAP:
		LOG_DBG("Rx: DSM Request");
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
		// TODO: dsm request
#endif
		break;
	case DASHIO_CONTROL_PROVISIONING:
		if (rx_message->control_data.prov.setting != NULL) {
			dashio_prov_handle(rx_message); // A setting: BBE, PLMN, APN, GNSS, FLMD
			break;
		}
		/* The app opened the provisioning menu: the settings' values first */
		dashio_prov_send_values(&rx_message->dashio_from_connection);
		__fallthrough;
	case DASHIO_CONTROL_MENU:
	case DASHIO_CONTROL_BUTTON_GROUP:
		LOG_DBG("Rx: MENU/BTGP/PROV");
		/* Tapping a Menu or ButtonGroup, or opening the provisioning menu (PROV), asks for
		 * the states of the controls in it */
		dashio_send_container_states(&rx_message->dashio_from_connection,
					     rx_message->control_type, rx_message->control_id_hash);
		__fallthrough; // Then to the application's handler, if it has one
	default: {
		dashio_state_set_by_app(rx_message->control_type, rx_message->control_id_hash);
		dashio_handler_t handler =
			find_msg_handler(rx_message->control_type, rx_message->control_id_hash);
		if (handler == NULL) {
			handler = default_handler;
		}
		if (handler != NULL) {
			handler(rx_message);
		}
	} break;
	}
}

// Function to free the message after processing
static void free_received_msg(dashio_rx_msg_t *msg)
{
	k_mem_slab_free(&dcm_msg_slab, CONTAINER_OF(msg, struct dcm_msg, msg));
}

void dcm_task_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	dashio_rx_msg_t *rx_message;

	while (1) {
		while (receive_rx_msg_from_dcm(&rx_message, K_FOREVER) == 0) {
			process_dashio_message(rx_message); /* Process the message */
			free_received_msg(rx_message);      /* Clean up */
		}
	}
	return;
}

int dashio_ble_enable(bool enable)
{
#if IS_ENABLED(CONFIG_DASHIO_BLE)
	return ble_set_enabled(enable);
#else
	ARG_UNUSED(enable);
	return -ENOTSUP;
#endif
}

int dashio_tcp_enable(bool enable)
{
#if IS_ENABLED(CONFIG_DASHIO_TCP)
	return tcp_set_enabled(enable);
#else
	ARG_UNUSED(enable);
	return -ENOTSUP;
#endif
}

int dashio_mqtt_enable(bool enable)
{
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
	return dashio_mqtt_set_enabled(enable);
#else
	ARG_UNUSED(enable);
	return -ENOTSUP;
#endif
}

int dashio_wifi_enable(bool enable)
{
#if IS_ENABLED(CONFIG_DASHIO_WIFI)
	return dashio_wifi_set_enabled(enable);
#else
	ARG_UNUSED(enable);
	return -ENOTSUP;
#endif
}

bool dashio_network_up(void)
{
#if IS_ENABLED(CONFIG_DASHIO_NETWORKING)
	return dashio_net_is_up();
#else
	return false;
#endif
}

#if !IS_ENABLED(CONFIG_DASHIO_LTE)
int dashio_gnss_last_fix(struct dashio_gnss_fix *fix)
{
	ARG_UNUSED(fix);
	return -ENOTSUP; // GNSS comes with the LTE modem
}
#endif

bool dashio_connected(dashio_connection_type type)
{
	switch (type) {
#if IS_ENABLED(CONFIG_DASHIO_BLE)
	case DASHIO_BLE_PERIPHERAL_CONN:
		return get_num_connections() > 0;
#endif
#if IS_ENABLED(CONFIG_DASHIO_TCP)
	case DASHIO_TCP_CONN:
		return tcp_num_clients() > 0;
#endif
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
	case DASHIO_MQTT_CONN:
		return dashio_mqtt_is_connected();
#endif
	default:
		return false;
	}
}
