/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The DashIO connection manager (DCM): starts the library, and handles each received message and
 * the library's reactions to events, one at a time, on its own work queue. The library's modules
 * define what they handle (DASHIO_MSG_HANDLER_DEFINE, DASHIO_EVENT_HANDLER_DEFINE), and the
 * application its controls' handlers (DASHIO_HANDLER_DEFINE).
 */

#include <dashio_connection_manager.h>
#include "dashio_layout.h" // Generated from the application's config_N.c64 layouts
#include <dashio_rx_msg_parser.h>
#include <dashio_version.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/iterable_sections.h>
#include <zephyr/sys/util.h>
#include <stdio.h>
#include <string.h>
#include <dashio.h>

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
#include <dashio_ota_flash_manager.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_BLE)
#include <dashio_ble_peripheral.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_SERIAL)
#include <dashio_serial_conn.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_DISPLAY)
#include <dashio_display_conn.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_NETWORKING)
#include <dashio_network.h>
#if IS_ENABLED(CONFIG_DASHIO_TCP)
#include <dashio_tcp_conn.h>
#endif
#endif
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
#include <dashio_mqtt_conn.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
#include <dashio_lte_conn.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_CERT)
#include <dashio_cert.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
#include <dashio_installation.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_NFC)
#include <dashio_nfc.h>
#endif

LOG_MODULE_REGISTER(dashio_connection_manager, CONFIG_DASHIO_LOG_LEVEL);

dashio_device_t dashio_device;

/* The DCM's work queue, started before main() so it never misses a message or event */
K_THREAD_STACK_DEFINE(dcm_stack_area, CONFIG_DASHIO_DCM_STACK_SIZE);
struct k_work_q dashio_dcm_work_q;

static int dcm_start(void)
{
	const struct k_work_queue_config config = {.name = "DashIO Connection Manager"};

	k_work_queue_start(&dashio_dcm_work_q, dcm_stack_area, K_THREAD_STACK_SIZEOF(dcm_stack_area),
			   DCM_PRIORITY, &config);
	return 0;
}
SYS_INIT(dcm_start, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

/*
 * A received message waiting for the DCM, with its own copies of the strings it points to, so the
 * transport's parser can take the next message at once. The messages (in PSRAM where there is
 * some) are queued by pointer, and one work item takes them in turn. Each is cleared before it's
 * freed, as its strings may be secret (WIFI's and DASHIO's passwords, BUS ADMIT's join password).
 */
struct dcm_msg {
	dashio_rx_msg_t msg;
	char strings[CONFIG_DASHIO_RX_STRINGS_SIZE];
};

DASHIO_MEM_SLAB_DEFINE_STATIC(dcm_msg_slab, sizeof(struct dcm_msg), DCM_RX_QUEUE_SIZE, 4);
K_MSGQ_DEFINE(dcm_rx_queue, sizeof(struct dcm_msg *), DCM_RX_QUEUE_SIZE, 4);

static void dcm_rx_work_handler(struct k_work *work)
{
	struct dcm_msg *dcm_msg;

	ARG_UNUSED(work);
	while (k_msgq_get(&dcm_rx_queue, &dcm_msg, K_NO_WAIT) == 0) {
		dashio_dcm_process(&dcm_msg->msg, false);
		dashio_rx_msg_release(&dcm_msg->msg);
		memset(dcm_msg, 0, sizeof(*dcm_msg));
		k_mem_slab_free(&dcm_msg_slab, dcm_msg);
	}
}

static K_WORK_DEFINE(dcm_rx_work, dcm_rx_work_handler);

int send_rx_msg_to_dcm(const dashio_rx_msg_t *dashio_message)
{
	struct dcm_msg *dcm_msg;

	if (k_mem_slab_alloc(&dcm_msg_slab, (void **)&dcm_msg, K_NO_WAIT) != 0) {
		return -ENOMEM; // DCM_RX_QUEUE_SIZE messages already waiting
	}
	int err = dashio_rx_msg_copy(dashio_message, &dcm_msg->msg, dcm_msg->strings,
				     sizeof(dcm_msg->strings));

	if (err == 0) {
		err = k_msgq_put(&dcm_rx_queue, &dcm_msg, K_NO_WAIT); // Never full: one per slab block
	}
	if (err != 0) {
		memset(dcm_msg, 0, sizeof(*dcm_msg));
		k_mem_slab_free(&dcm_msg_slab, dcm_msg);
		return err;
	}
	(void)dashio_work_submit(&dcm_rx_work);
	return 0;
}

/*
 * Events on dashio_app_event_chan, for the library's event handlers. A listener runs in the
 * publisher's thread, so it only queues the event for the DCM.
 */
K_MSGQ_DEFINE(dcm_event_queue, sizeof(struct dashio_app_event_msg), DCM_EVENT_QUEUE_SIZE, 8);

static void dcm_event_work_handler(struct k_work *work)
{
	struct dashio_app_event_msg evt;

	ARG_UNUSED(work);
	while (k_msgq_get(&dcm_event_queue, &evt, K_NO_WAIT) == 0) {
		STRUCT_SECTION_FOREACH(dashio_event_handler, h) {
			h->handle(&evt);
		}
	}
}

static K_WORK_DEFINE(dcm_event_work, dcm_event_work_handler);

static void dcm_event_listener(const struct zbus_channel *chan)
{
	if (k_msgq_put(&dcm_event_queue, zbus_chan_const_msg(chan), K_NO_WAIT) != 0) {
		LOG_ERR("DCM event queue full: event %d dropped",
			((const struct dashio_app_event_msg *)zbus_chan_const_msg(chan))->event);
		return;
	}
	(void)dashio_work_submit(&dcm_event_work);
}

ZBUS_LISTENER_DEFINE(dashio_dcm_listener, dcm_event_listener);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, dashio_dcm_listener, 0);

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

	/* +3 dBm, the nRF5340's most (-40, -20, -16, -12, -8, -4, 0, +3; default 0) */
	ble_set_peripheral_power(3, 3);

	ble_client_begin(dashio_device.device_type);

	LOG_INF("Bluetooth LE enabled");
}
#endif

int dashio_layout_hash_id(const char *c64, char *buffer, size_t buffer_size)
{
	int len = snprintk(buffer, buffer_size, "#%016llx",
			   (unsigned long long)fnv1a_hash(c64, strlen(c64)));

	return (len > 0 && (size_t)len < buffer_size) ? len : -1;
}

/*
 * With CONFIG_DASHIO_LAYOUT_HASH, layouts for several column counts: for 1, 2 and 3 columns in
 * turn, the hash of the layout an app with that many gets (its own, else the nearest), comma
 * separated, e.g. "#<config_1>,#<config_1>,#<config_3>" with config_1.c64 and config_3.c64. The
 * app compares the entry for its column count with the layout it downloaded, and the Dash server,
 * which keeps the 1 column layout, the first (dash#54).
 */
static int layout_hash_list(char *buffer, size_t buffer_size)
{
	int len = 0;

	for (uint8_t columns = 1; columns <= 3; columns++) {
		const char *c64 = dashio_layout_c64(dashio_map_screen_number(columns));
		int added;

		if (c64 == NULL) {
			return -1;
		}
		if (columns > 1) {
			if ((size_t)len + 1 >= buffer_size) {
				return -1;
			}
			buffer[len++] = ',';
		}
		added = dashio_layout_hash_id(c64, buffer + len, buffer_size - len);
		if (added < 0) {
			return -1;
		}
		len += added;
	}
	return len;
}

/**
 * @brief Creates WHO's layout field
 *
 * With CONFIG_DASHIO_LAYOUT_HASH, "#" and the 64-bit FNV-1a of the layout as 16 hex digits: the
 * C64 exactly as the app downloads it. With layouts for several column counts, three of them, one
 * for each column count (layout_hash_list()). Without it, the layouts' cfgRev values (from the
 * config_N.c64 files), comma separated, with an empty field for a missing layout before the last
 * one:
 * - All defined: 'c1,c2,c3'
 * - Only c1: 'c1'
 * - c1 and c2: 'c1,c2'
 * - c1 and c3: 'c1,,c3'
 *
 * @param buffer Pointer to the output buffer
 * @param buffer_size Size of the output buffer
 * @return Length of the formatted string, or -1 on error
 */
int dashio_layout_id(char *buffer, size_t buffer_size)
{
	if (IS_ENABLED(CONFIG_DASHIO_LAYOUT_HASH)) {
		const char *c64 = NULL;
		int layouts = 0;

		for (uint8_t column = 1; column <= 3; column++) {
			const char *layout = dashio_layout_c64(column);

			if (layout != NULL) {
				c64 = layout;
				layouts++;
			}
		}
		if (layouts == 1) {
			return dashio_layout_hash_id(c64, buffer, buffer_size);
		}
		if (layouts > 1) {
			return layout_hash_list(buffer, buffer_size);
		}
	}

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

/*
 * Firmware of another product keeps the old product's name, so forget it when the device type
 * changes. A device with no type stored (from a release before this) keeps its name.
 */
static void forget_other_products_name(void)
{
	char stored_type[DASHIO_MAX_DEVICE_TYPE_LEN];
	const char *type = dashio_device.device_type;

	if (dashio_load_device_type(stored_type, sizeof(stored_type)) > 0) {
		if (strcmp(stored_type, type) == 0) {
			return;
		}
		LOG_INF("Device type %s, was %s: the name is back to the default", type,
			stored_type);
		(void)dashio_delete_device_name();
	}
	(void)dashio_save_device_type(type, strlen(type));
}

/* Start the library and all its connections */
bool dashio_init(const char *device_type, const char *device_name)
{
	bool ok = true;
	int err;

	LOG_INF("zephyr-dashio " DASHIO_VERSION_STRING);

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
	dashio_ota_init();
#endif
	config_settings_init();
	err = get_hardware_device_id(dashio_device.device_id, DASHIO_MAX_DEVICE_ID_LEN);
	if (err) {
		LOG_ERR("Unable to get hardware device ID: %d", err);
		return false; // Every message carries it
	}

	snprintk(dashio_device.device_type, DASHIO_MAX_DEVICE_TYPE_LEN, "%s", device_type);

	if (dashio_layout_id(dashio_device.layout_id, DASHIO_MAX_LAYOUT_ID_LEN) <= 0) {
		snprintk(dashio_device.layout_id, DASHIO_MAX_LAYOUT_ID_LEN, "%d", 0);
	}
	LOG_INF("Layout ID %s", dashio_device.layout_id);
	dashio_device.device_id_hash = fnv1a_hash(
		dashio_device.device_id, DASHIO_MAX_DEVICE_ID_LEN - 1); // Don't include the null

	/* The default name, with "%s" replaced by the device ID */
	const char *id_at = strstr(device_name, "%s");

	if (id_at == NULL) {
		snprintk(dashio_device.default_name, DASHIO_MAX_DEVICE_NAME_LEN, "%s", device_name);
	} else {
		snprintk(dashio_device.default_name, DASHIO_MAX_DEVICE_NAME_LEN, "%.*s%s%s",
			 (int)(id_at - device_name), device_name, dashio_device.device_id, id_at + 2);
	}

	forget_other_products_name();

	/* The name the app has set, or else the default */
	if (dashio_load_device_name(dashio_device.device_name, DASHIO_MAX_DEVICE_NAME_LEN) <= 0) {
		strcpy(dashio_device.device_name, dashio_device.default_name);
	}
	dashio_prov_load();
#if IS_ENABLED(CONFIG_DASHIO_CERT)
	err = dashio_cert_init(dashio_device.device_id);
	if (err) {
		LOG_ERR("Certificates not started: %d", err);
		ok = false;
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
	dashio_installation_init();
#endif
#if IS_ENABLED(CONFIG_DASHIO_TASKS)
	dashio_tasks_init();
#endif
	dashio_button_init();
#if IS_ENABLED(CONFIG_DASHIO_NFC)
	if (dashio_nfc_init() != 0) {
		ok = false;
	}
#endif

	dashio_message_system_init();
	dashio_clock_init(); /* From the RTC, if the board has one */
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
	if (!dashio_dsm_start()) {
		ok = false;
	}
#endif

#if IS_ENABLED(CONFIG_DASHIO_BLE)
	if (!ble_client_init()) {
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
#if IS_ENABLED(CONFIG_DASHIO_SERIAL)
	if (!serial_conn_init()) {
		LOG_ERR("Serial not started");
		ok = false;
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_DISPLAY)
	if (!dashio_display_conn_init()) {
		LOG_ERR("Display not started");
		ok = false;
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_EXT_CONN)
	if (!dashio_ext_conn.init()) {
		LOG_ERR("%s not started", dashio_ext_conn.name);
		ok = false;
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
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
	dashio_server_start(); // LTE connects by itself; MQTT waits for the network
#endif
	return ok;
}

/* The device's own messages, which never reach the application's handlers */
static bool is_device_message(dashio_controls_t type)
{
	switch (type) {
	case DASHIO_CONTROL_WHO:
	case DASHIO_CONTROL_CONNECT:
	case DASHIO_CONTROL_STATUS:
	case DASHIO_CONTROL_CONFIG:
	case DASHIO_CONTROL_CONFIG64:
	case DASHIO_CONTROL_CLOCK:
	case DASHIO_CONTROL_DEVICE_NAME:
	case DASHIO_CONTROL_WIFI:
	case DASHIO_CONTROL_TCP:
	case DASHIO_CONTROL_DASHIO:
	case DASHIO_CONTROL_MQTT:
	case DASHIO_CONTROL_RESET:
	case DASHIO_CONTROL_FACTORY_RESET:
	case DASHIO_CONTROL_BLE:
	case DASHIO_CONTROL_DATA:
	case DASHIO_CONTROL_STORE_ENABLE:
	case DASHIO_CONTROL_STORE_AND_FORWARD:
	case DASHIO_CONTROL_COMMS_MODE:
	case DASHIO_CONTROL_SECURITY:
	case DASHIO_CONTROL_ENCRYPTED:
	case DASHIO_CONTROL_BUS:
	case DASHIO_CONTROL_TIMER:
	case DASHIO_CONTROL_LOG: // History requests: the Dash server keeps the history
	case DASHIO_CONTROL_TIME_GRAPH:
	case DASHIO_CONTROL_MAP:
		return true;
	default:
		return false;
	}
}

/* What another device may send: a control's command, as a task's send output makes */
static bool is_remote_command(dashio_controls_t type)
{
	switch (type) {
	case DASHIO_CONTROL_BUTTON:
	case DASHIO_CONTROL_SLIDER:
	case DASHIO_CONTROL_KNOB:
	case DASHIO_CONTROL_TEXT:
	case DASHIO_CONTROL_SELECTOR:
	case DASHIO_CONTROL_COLOR:
		return true;
	default:
		return false;
	}
}

/* The application's handler for a control: its own, else its type's, else the default one */
static dashio_handler_t find_app_handler(const dashio_rx_msg_t *msg)
{
	dashio_handler_t for_type = NULL;
	dashio_handler_t for_any = NULL;

	STRUCT_SECTION_FOREACH(dashio_handler, h) {
		if (h->control_type == DASHIO_CONTROL_INVALID) {
			for_any = for_any ? for_any : h->handler;
		} else if (h->control_type != msg->control_type) {
			continue;
		} else if (h->control_id == NULL) {
			for_type = for_type ? for_type : h->handler;
		} else if (msg->control_id != NULL && strcmp(h->control_id, msg->control_id) == 0) {
			return h->handler;
		}
	}
	return for_type ? for_type : for_any;
}

void dashio_dcm_process(dashio_rx_msg_t *rx_message, bool decrypted)
{
	LOG_DBG("DCM RX control type: %d from %d%s", rx_message->control_type,
		rx_message->dashio_from_connection.connection, decrypted ? ", decrypted" : "");
	if (rx_message->control_type != DASHIO_CONTROL_WHO) { // WHO asks for the device's ID
		if (rx_message->device_id_hash != dashio_device.device_id_hash) {
			LOG_WRN("Wrong device_id: %llu", rx_message->device_id_hash);
			return;
		}
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
		if (rx_message->dashio_from_connection.connection == DASHIO_BLE_PERIPHERAL_CONN &&
		    dashio_ble_sec_handle(rx_message, decrypted)) {
			return;
		}
#endif
	}
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
	if (dashio_conn_is_dash_server(&rx_message->dashio_from_connection)) {
		dashio_installation_server_heard(); // The prefix works: during a move, confirms it
	}
#endif

	if (rx_message->remote && !is_remote_command(rx_message->control_type)) {
		/* Another device commands controls only, never the device's settings */
		LOG_WRN("Control type %d from another device dropped", rx_message->control_type);
		return;
	}

	bool handled = false;
	bool to_app = false;

	STRUCT_SECTION_FOREACH(dashio_msg_handler, h) {
		if (h->control_type == rx_message->control_type) {
			handled = true;
			to_app |= (h->handle(rx_message) == DASHIO_MSG_TO_APP);
		}
	}
	if (handled ? !to_app : is_device_message(rx_message->control_type)) {
		return;
	}
	dashio_state_set_by_app(rx_message->control_type, rx_message->control_id_hash);

	dashio_handler_t handler = find_app_handler(rx_message);

	if (handler != NULL) {
		handler(rx_message);
	}
#if IS_ENABLED(CONFIG_DASHIO_TASKS)
	dashio_task_app_message(rx_message); /* After the firmware's handler, as the spec says */
#endif
}

/* The replies to the Dash app's requests for the device's details and state */
static enum dashio_msg_result who_msg(dashio_rx_msg_t *msg)
{
	dashio_send_who(&msg->dashio_from_connection);
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(who, DASHIO_CONTROL_WHO, who_msg);

static enum dashio_msg_result connect_msg(dashio_rx_msg_t *msg)
{
	dashio_send_connect(&msg->dashio_from_connection);
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(connect, DASHIO_CONTROL_CONNECT, connect_msg);

static enum dashio_msg_result config_msg(dashio_rx_msg_t *msg)
{
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
	/* The Dash server keeps a copy of a store and forward device's layout for the apps */
	if (dashio_conn_is_dash_server(&msg->dashio_from_connection) &&
	    strcmp(msg->control_data.cfg_request.req_id, DASHIO_SERVER_CFG_ID) == 0) {
		dashio_send_config_to_server(msg->control_data.cfg_request.screen_width);
		return DASHIO_MSG_DONE;
	}
#endif
	dashio_send_config_du(&msg->dashio_from_connection,
			      msg->control_data.cfg_request.req_id);
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(config, DASHIO_CONTROL_CONFIG, config_msg);

static enum dashio_msg_result status_msg(dashio_rx_msg_t *msg)
{
	dashio_send_status(&msg->dashio_from_connection);
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(status, DASHIO_CONTROL_STATUS, status_msg);

/* Tapping a Menu or ButtonGroup asks for the states of the controls in it */
static enum dashio_msg_result container_msg(dashio_rx_msg_t *msg)
{
	dashio_send_container_states(&msg->dashio_from_connection, msg->control_type,
				     msg->control_id_hash);
	return DASHIO_MSG_TO_APP;
}
DASHIO_MSG_HANDLER_DEFINE(menu, DASHIO_CONTROL_MENU, container_msg);
DASHIO_MSG_HANDLER_DEFINE(button_group, DASHIO_CONTROL_BUTTON_GROUP, container_msg);

#if !IS_ENABLED(CONFIG_DASHIO_DASH_SERVER) // Otherwise in dashio_server.c
int dashio_storage_enable(dashio_controls_t control_type, const char *control_id)
{
	ARG_UNUSED(control_type);
	ARG_UNUSED(control_id);
	return -ENOTSUP;
}

bool dashio_server_app_active(void)
{
	return false;
}

dashio_connection_type dashio_server_transport(void)
{
	return DASHIO_MQTT_CONN;
}
#endif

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

int dashio_serial_enable(bool enable)
{
#if IS_ENABLED(CONFIG_DASHIO_SERIAL)
	return serial_set_enabled(enable);
#else
	ARG_UNUSED(enable);
	return -ENOTSUP;
#endif
}

int dashio_mqtt_enable(bool enable)
{
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
	return dashio_server_enable(DASHIO_MQTT_CONN, enable);
#else
	ARG_UNUSED(enable);
	return -ENOTSUP;
#endif
}

int dashio_lte_enable(bool enable)
{
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
	return dashio_server_enable(DASHIO_LTE_CONN, enable);
#else
	ARG_UNUSED(enable);
	return -ENOTSUP;
#endif
}

int dashio_lte_set_off_time(uint32_t max_off_s)
{
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	return dashio_lte_set_psm_off_time(max_off_s);
#else
	ARG_UNUSED(max_off_s);
	return -ENOTSUP;
#endif
}

int dashio_lte_retry_now(void)
{
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	return dashio_lte_retry();
#else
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

bool dashio_wifi_configured(void)
{
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_WIFI)
	return dashio_wifi_credentials_stored();
#else
	return false;
#endif
}

int dashio_wifi_rssi(int *rssi_dbm)
{
#if IS_ENABLED(CONFIG_DASHIO_WIFI)
	return dashio_wifi_get_rssi(rssi_dbm);
#else
	ARG_UNUSED(rssi_dbm);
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

int dashio_gnss_fix_request(uint32_t timeout_s)
{
	ARG_UNUSED(timeout_s);
	return -ENOTSUP;
}
#endif

const char *dashio_device_id(void)
{
	return dashio_device.device_id;
}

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
#if IS_ENABLED(CONFIG_DASHIO_SERIAL)
	case DASHIO_SERIAL_CONN:
		return serial_is_enabled(); // A UART can't tell whether a host is there
#endif
#if IS_ENABLED(CONFIG_DASHIO_DISPLAY)
	case DASHIO_DISPLAY_CONN:
		return true;
#endif
#if IS_ENABLED(CONFIG_DASHIO_EXT_CONN)
	case DASHIO_EXT_CONN:
		return dashio_ext_conn.connected == NULL || dashio_ext_conn.connected();
#endif
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	case DASHIO_MQTT_CONN:
		return dashio_mqtt_is_connected();
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	case DASHIO_LTE_CONN:
		return dashio_lte_is_connected();
#endif
	default:
		return false;
	}
}
