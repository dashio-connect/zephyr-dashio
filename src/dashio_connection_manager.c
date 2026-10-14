/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <dashio_connection_manager.h>
#include <dashio_rx_msg_parser.h>
#include <zephyr/kernel.h>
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
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
#include <dashio_mqtt_conn.h>

static char dash_username[32];
static char dash_password[32];

static bool mqtt_is_initialized = false;
#endif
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

K_MEM_SLAB_DEFINE_STATIC(dcm_msg_slab, sizeof(struct dcm_msg), DCM_RX_QUEUE_SIZE, 4);

// Queue of received messages for the DCM thread, as many as the slab holds
K_MSGQ_DEFINE(dcm_rx_queue, sizeof(struct dcm_msg *), DCM_RX_QUEUE_SIZE, 4);

static k_tid_t dcm_tid = 0;
struct k_thread dcm_thread_data;

static msg_handler_entry_t handler_table[DASHIO_MAX_TOTAL_MSG_HANDLERS];
static uint16_t handler_count = 0;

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
 * This function creates a comma-separated string of the defined CONFIG values.
 * The format adapts based on which CONFIG values are defined:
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
	if (buffer == NULL || buffer_size == 0) {
		return -1;
	}

	// Clear the buffer
	memset(buffer, 0, buffer_size);

	// Check which configs are defined and determine the format
	bool c1_defined = false, c2_defined = false, c3_defined = false;

#ifdef CONFIG_DASHIO_CFG_COLUMN_1_LAYOUT_REVISION
	c1_defined = true;
#endif

#ifdef CONFIG_DASHIO_CFG_COLUMN_2_LAYOUT_REVISION
	c2_defined = true;
#endif

#ifdef CONFIG_DASHIO_CFG_COLUMN_3_LAYOUT_REVISION
	c3_defined = true;
#endif

	// If no configs are defined, return empty string
	if (!c1_defined && !c2_defined && !c3_defined) {
		return 0;
	}

	int len = 0;

	// Always start with c1 if it's defined (based on the examples provided)
	if (c1_defined) {
#ifdef CONFIG_DASHIO_CFG_COLUMN_1_LAYOUT_REVISION
		len = snprintf(buffer, buffer_size, "%d",
			       CONFIG_DASHIO_CFG_COLUMN_1_LAYOUT_REVISION);
#endif

		// Add c2 if defined, or empty field if c3 is defined
		if (c2_defined || c3_defined) {
			int remaining = buffer_size - len;
			int added;

			if (c2_defined) {
#ifdef CONFIG_DASHIO_CFG_COLUMN_2_LAYOUT_REVISION
				added = snprintf(buffer + len, remaining, ",%d",
						 CONFIG_DASHIO_CFG_COLUMN_2_LAYOUT_REVISION);
#endif
			} else {
				added = snprintf(buffer + len, remaining, ",");
			}

			if (added >= remaining) {
				return -1; // Buffer overflow
			}
			len += added;

			// Add c3 if defined
			if (c3_defined) {
				remaining = buffer_size - len;
#ifdef CONFIG_DASHIO_CFG_COLUMN_3_LAYOUT_REVISION
				added = snprintf(buffer + len, remaining, ",%d",
						 CONFIG_DASHIO_CFG_COLUMN_3_LAYOUT_REVISION);
#endif
				if (added >= remaining) {
					return -1; // Buffer overflow
				}
				len += added;
			}
		}
	}
	// Handle cases where c1 is not defined but others are
	else if (c2_defined || c3_defined) {
		// Start with empty field for c1
		len = snprintf(buffer, buffer_size, "");

		if (c2_defined || c3_defined) {
			int remaining = buffer_size - len;
			int added;

			if (c2_defined) {
#ifdef CONFIG_DASHIO_CFG_COLUMN_2_LAYOUT_REVISION
				added = snprintf(buffer + len, remaining, ",%d",
						 CONFIG_DASHIO_CFG_COLUMN_2_LAYOUT_REVISION);
#endif
			} else {
				added = snprintf(buffer + len, remaining, ",");
			}

			if (added >= remaining) {
				return -1; // Buffer overflow
			}
			len += added;

			if (c3_defined) {
				remaining = buffer_size - len;
#ifdef CONFIG_DASHIO_CFG_COLUMN_3_LAYOUT_REVISION
				added = snprintf(buffer + len, remaining, ",%d",
						 CONFIG_DASHIO_CFG_COLUMN_3_LAYOUT_REVISION);
#endif
				if (added >= remaining) {
					return -1; // Buffer overflow
				}
				len += added;
			}
		}
	}

	return len;
}

// init dashio and start all the connections and options.
bool dashio_init(const char *device_type, const char *device_name)
{
#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
	dashio_ota_init();
	ota_check_and_confirm_boot();
#endif
	config_settings_init();
	// Add this for debugging - clears all settings
	// settings_delete("dashio_cfg");
	int err = get_hardware_device_id(dashio_device.device_id, DASHIO_MAX_DEVICE_ID_LEN);
	if (err) {
		LOG_ERR("Unable to get hardware device ID");
		return err;
	}

	snprintk(dashio_device.device_type, DASHIO_MAX_DEVICE_TYPE_LEN, "%s", device_type);

	int ret = dashio_format_layout_revisions(dashio_device.config_revision_str,
						 DASHIO_MAX_CFG_REV_LEN);
	if (!ret) {
		snprintk(dashio_device.config_revision_str, DASHIO_MAX_CFG_REV_LEN, "%d", 0);
	}
	dashio_device.device_id_hash = fnv1a_hash(
		dashio_device.device_id, DASHIO_MAX_DEVICE_ID_LEN - 1); // Don't include the null

	ret = dashio_load_device_name(dashio_device.device_name, DASHIO_MAX_DEVICE_NAME_LEN);
	if (ret <= 0) {
		ret = dashio_save_device_name(device_name, strlen(device_name));
		if (!ret) {
			return ret;
		}
		snprintk(dashio_device.device_name, DASHIO_MAX_DEVICE_NAME_LEN, "%s", device_name);
	}

	dashio_message_system_init();
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
	dashio_dsm_start();
#endif

#if IS_ENABLED(CONFIG_DASHIO_BLE)
	if (!ble_client_init(CONFIG_DASHIO_BLE_MAX_CLIENTS)) {
		LOG_ERR("Error BLE not started");
	}

	err = bt_enable(&bt_ready);

	if (err) {
		LOG_ERR("Bluetooth enable failed (err %d)", err);
		return 0;
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_NETWORKING)
	err = dashio_net_init(NULL);
	if (err) {
		LOG_ERR("Dashio net init err: %d", err);
	}
#ifdef CONFIG_DASHIO_WIFI
	char ssid[256];
	char pwd_buff[256];
	err = dashio_load_wifi_credentials(ssid, 256, pwd_buff, 256);
	if (!err) {
		err = dashio_wifi_connect(ssid, pwd_buff);
		if (err) {
			LOG_ERR("wifi connect err: %d", err);
		}
	} else {
		LOG_ERR("wifi load creds err: %d", err);
	}

#endif
#if IS_ENABLED(CONFIG_DASHIO_TCP)
	bool res = tcp_conn_init();
	if (!res) {
		LOG_ERR("TCP failed to start");
	}
#endif
#endif
	dcm_tid = k_thread_create(&dcm_thread_data, dcm_stack_area,
				  K_THREAD_STACK_SIZEOF(dcm_stack_area), dcm_task_function, NULL,
				  NULL, NULL, DCM_PRIORITY, 0, K_NO_WAIT);
#if IS_ENABLED(CONFIG_THREAD_NAME)
	k_thread_name_set(dcm_tid, "DashIO Connection Manager");
#endif
	return true;
}

void process_dashio_message(dashio_rx_msg_t *rx_message)
{
	dashio_dcm_process(rx_message, false);
}

void dashio_dcm_process(dashio_rx_msg_t *rx_message, bool decrypted)
{
	LOG_DBG("DCM RX control type: %d from %d%s", rx_message->control_type,
		rx_message->dashio_from_connection.connection, decrypted ? ", decrypted" : "");
	if (rx_message->control_type == DASHIO_CONTROL_WHO) {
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
		safe_reset();
#endif
		break;
	case DASHIO_CONTROL_FACTORY_RESET:
		LOG_DBG("Rx: FACTORY RESET");
#if IS_ENABLED(CONFIG_DASHIO_APP_FACTORY_RESET)
		//TODO: Factory Reset device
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
			err = dashio_wifi_connect(rx_message->control_data.credentials.credential,
						  rx_message->control_data.credentials.password);
			if (err) {
				LOG_ERR("wifi connect err: %d", err);
			}
		}
#endif
		break;
	case DASHIO_CONTROL_DASHIO:
		LOG_DBG("Rx: DASHIO");
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
		dashio_set_dash_login(&rx_message->dashio_from_connection,
				      rx_message->control_data.credentials.credential,
				      rx_message->control_data.credentials.password);
#endif
		break;
	case DASHIO_EVENT_MQTT:
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
		LOG_DBG("DASHIO MQTT EVENT: %d", rx_message->control_data.dashio_event);
		switch (rx_message->control_data.dashio_event) {
		case DASHIO_MQTT_EVT_CONNECTED:
			LOG_DBG("Sending announce");
			dashio_send_mqtt_on_connect_message(&rx_message->dashio_from_connection);
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
			dashio_dsm_mqtt_connected();
#endif
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY_S2)
			dash_sec_keys_on_mqtt_connected(); // Announce a new or unconfirmed BLE key
#endif
			break;
		case DASHIO_MQTT_EVT_DISCONNECTED:
			dashio_mqtt_connect();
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
		case DASHIO_NET_EVT_IPV4_DHCP_BOUND:
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
			if (mqtt_is_initialized) {
				LOG_DBG("MQTT already connected, skipping initialization");
				break;
			}
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
			LOG_DBG("Loading Dash credentials from PSA...");
			int err =
				dashio_load_dash_credentials(dash_username, 32, dash_password, 32);
			if (err) {
				LOG_ERR("Failed to load dash credentials: %d", err);
				break;
			}
			bool result = mqtt_conn_init(dash_username, dash_password);
			if (result) {
				mqtt_is_initialized = true;
			}
#else
			err = mqtt_conn_init(dashio_device.device_id, CONFIG_DASHIO_DASH_USERNAME,
					     CONFIG_DASHIO_DASH_USERNAME);
			if (err) {
				LOG_ERR("mqtt connect err: %d", err);
			} else {
				mqtt_is_initialized = true;
			}
			break;
#endif
#endif
		case DASHIO_NET_EVT_IPV4_ADDR_ADD:
			break;

		default:
			break;
		}
#endif
		break;
	case DASHIO_EVENT_WIFI:
#if IS_ENABLED(CONFIG_DASHIO_WIFI)
#endif
		break;
	case DASHIO_CONTROL_CLOCK:
		LOG_DBG("Rx: CLK");
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
		dashio_dsm_set_time(rx_message->control_data.dsm_request.from_time);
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
	case DASHIO_CONTROL_MENU:
	case DASHIO_CONTROL_BUTTON_GROUP:
		LOG_DBG("Rx: MENU/BTGP");
		/* Tapping a Menu or ButtonGroup asks for the states of its controls */
		dashio_send_container_states(&rx_message->dashio_from_connection,
					     rx_message->control_type, rx_message->control_id_hash);
		__fallthrough; // Then to the application's handler, if it has one
	default: {
		dashio_handler_t handler =
			find_msg_handler(rx_message->control_type, rx_message->control_id_hash);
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
