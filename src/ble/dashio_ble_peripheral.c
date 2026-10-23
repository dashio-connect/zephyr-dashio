/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <dashio_ble_peripheral.h>
#include <zephyr/zbus/zbus.h>
#include <dashio_rx_msg_parser.h>
#include <stdio.h>
#include <dashio_internals.h>
#include <dashio_led.h>
#ifdef CONFIG_DASHIO_BLE_SECURITY
#include <dashio_ble_security.h>
#endif

LOG_MODULE_REGISTER(ble_peripheral, CONFIG_DASHIO_BLE_LOG_LEVEL);

struct ble_client_holder {
	struct bt_conn *conn;
	uint16_t connection_handle;
	uint8_t send_error_ctr;
	struct k_sem notify_sem;
	atomic_t notify_pending;
	dashio_rx_message_t parser; // Messages from this client
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
	struct dash_sec_session sec; // Its security session, reset on connect and disconnect
#endif
};

uint8_t max_ble_clients = 1;

static struct bt_gatt_exchange_params exchange_params;
static struct ble_client_holder ble_clients[CONFIG_DASHIO_BLE_MAX_CLIENTS];

static struct k_work adv_work;
static bool ble_enabled = true; // dashio_ble_enable()

uint8_t per_request_disconnect_retry_ctr = 0;

bool per_disconnect_req_starrt_adv = false;

uint8_t adv_power = 0;
uint8_t conn_power = 0;

static k_tid_t ble_task_tid = 0;

K_THREAD_STACK_DEFINE(ble_task_stack_area, CONFIG_DASHIO_BLE_STACK_SIZE);
struct k_thread ble_task_thread_data;

static const struct bt_le_adv_param *adv_param = BT_LE_ADV_PARAM(
	BT_LE_ADV_OPT_CONN, BT_GAP_ADV_FAST_INT_MIN_2, BT_GAP_ADV_FAST_INT_MAX_2, NULL);

#define BLE_DEVICE_NAME_MAX_LEN 248 // BLE spec maximum
static char adv_id[BLE_DEVICE_NAME_MAX_LEN];

static const struct bt_data sd[] = { // Secondary advertising data
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, BT_DASH_SERVICE_UUID_VAL)};

DASHIO_TX_QUEUE_DEFINE(ble_tx_queue, DASHIO_BLE_PERIPHERAL_BIT);

void ble_thread_function(void *p1, void *p2, void *p3);
static void mtu_exchange_func(struct bt_conn *conn, uint8_t err,
			      struct bt_gatt_exchange_params *params);
static void on_connected(struct bt_conn *conn, uint8_t err);
struct ble_client_holder *get_connection(uint16_t conn_handle);

static void ble_app_event(enum dashio_app_event event, uint16_t handle)
{
	dashio_connection_t conn;

	dashio_conn_ble_peripheral_init(&conn, handle);
	dashio_app_event(event, &conn, 0);
}

static void notify_complete_cb(struct bt_conn *conn, void *user_data)
{
	ARG_UNUSED(conn);
	struct ble_client_holder *client = (struct ble_client_holder *)user_data;

	if (!client) {
		return;
	}
	atomic_set(&client->notify_pending, 0);
	k_sem_give(&client->notify_sem);
}

void initialise_client_holders()
{
	for (int i = 0; i < max_ble_clients; i++) {
		ble_clients[i].conn = NULL;
		ble_clients[i].connection_handle = 65535;
		k_sem_init(&ble_clients[i].notify_sem, 1, 1);
		atomic_set(&ble_clients[i].notify_pending, 0);
		ble_clients[i].send_error_ctr = 0;
		dashio_rx_message_init(&ble_clients[i].parser);
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
		dash_sec_reset(&ble_clients[i].sec);
#endif
	}
}

struct ble_client_holder *get_connection(uint16_t conn_handle)
{
	for (int i = 0; i < max_ble_clients; i++) {
		if (ble_clients[i].connection_handle == conn_handle) {
			return &ble_clients[i];
		}
	}
	return NULL;
}

uint8_t get_num_connections()
{
	uint8_t num_connections = 0;
	struct bt_conn_info info;
	for (int i = 0; i < max_ble_clients; i++) {
		if (ble_clients[i].conn &&
		    (!bt_conn_get_info(ble_clients[i].conn, &info)) &&
		    (info.state == BT_CONN_STATE_CONNECTED)) {
			num_connections++;
		}
	}
	return num_connections;
}

bool has_connection(void)
{
	struct bt_conn_info info;
	for (int i = 0; i < max_ble_clients; i++) {
		if (ble_clients[i].conn &&
		    (!bt_conn_get_info(ble_clients[i].conn, &info)) &&
		    (info.state == BT_CONN_STATE_CONNECTED)) {
			return true;
		}
	}
	return false;
}

bool setConnectionActive(uint16_t conn_handle, struct bt_conn *conn)
{
	bool success = false;
	struct bt_conn_info info;
	for (int i = 0; i < max_ble_clients; i++) { // Just in case it already exists
		if (ble_clients[i].connection_handle == conn_handle) {
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
			if (ble_clients[i].conn != conn) {
				/* Handle reused by a new connection */
				dash_sec_reset(&ble_clients[i].sec);
			}
#endif
			ble_clients[i].conn = conn;
			success = true;
			break;
		}
	}

	if (!success) { // Find an inactive conn holder and use it
		for (int i = 0; i < max_ble_clients; i++) {
			if (!ble_clients[i].conn ||
			    ((!bt_conn_get_info(ble_clients[i].conn, &info)) &&
			     (info.state != BT_CONN_STATE_CONNECTED))) {
				ble_clients[i].conn = conn;
				ble_clients[i].connection_handle = conn_handle;
				dashio_rx_message_reset(&ble_clients[i].parser);
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
				dash_sec_reset(&ble_clients[i].sec); // New connection, new session
#endif
				success = true;
				break;
			}
		}
	}
	return success;
}

void set_ble_connection_inactive(struct bt_conn *conn)
{
	for (int i = 0; i < max_ble_clients; i++) {
		if (ble_clients[i].conn == conn) {
			LOG_DBG("BLE %u disconnected", ble_clients[i].connection_handle);
			/* The stack no longer gives the handle of a disconnected connection */
			ble_app_event(DASHIO_APP_EVT_BLE_DISCONNECTED,
				      ble_clients[i].connection_handle);
			ble_clients[i].conn = NULL;
			ble_clients[i].connection_handle = -1;
			ble_clients[i].send_error_ctr = 0;
			dashio_rx_message_free(&ble_clients[i].parser);
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
			dash_sec_reset(&ble_clients[i].sec);
#endif
			per_disconnect_req_starrt_adv = true;
			break;
		}
	}
}

static ssize_t write_data(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			  uint16_t len, uint16_t offset, uint8_t flags)
{
	ARG_UNUSED(attr);
	ARG_UNUSED(offset);
	ARG_UNUSED(flags);
	struct ble_client_holder *client = NULL;

	for (int i = 0; i < max_ble_clients; i++) {
		if (ble_clients[i].conn == conn) {
			client = &ble_clients[i];
			break;
		}
	}
	if (client == NULL) {
		return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
	}
	dashio_led_traffic(DASHIO_LED_BLE);
	dashio_conn_ble_peripheral_init(&client->parser.dashio_connection,
					client->connection_handle);
	(void)dashio_rx_feed(&client->parser, buf, len);
	return len;
}

static void adv_start_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	char name[DEVICE_NAME_PREFIX_LEN + strlen(adv_id) + 1];
	strcpy(name, DEVICE_NAME_PREFIX);
	strcpy(name + DEVICE_NAME_PREFIX_LEN, adv_id);

	const struct bt_data ad[] = {
		// Primary advertising data
		BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
		BT_DATA(BT_DATA_NAME_COMPLETE, name, strlen(name))};

	if (!ble_enabled) {
		return;
	}
	int err = bt_le_adv_start(adv_param, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
	if (err == -EALREADY) {
		return; // Still advertising
	} else if (err) {
		LOG_ERR("Advertising failed to start (err %d)", err);
	} else {
		LOG_DBG("Advertising started, Request power: %d db", adv_power);
		set_tx_power(BT_HCI_VS_LL_HANDLE_TYPE_ADV, 0, adv_power);
	}
}

static void adv_start(void)
{
	if (ble_enabled && get_num_connections() < max_ble_clients) {
		k_work_submit(&adv_work);
	}
}

int ble_update_adv_data(const char *id)
{
	snprintf(adv_id, sizeof(adv_id), "%s", id);
	char name[DEVICE_NAME_PREFIX_LEN + strlen(id) + 1];
	strcpy(name, DEVICE_NAME_PREFIX);
	strcpy(name + DEVICE_NAME_PREFIX_LEN, id);

	struct bt_data ad[] = {
		BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
		BT_DATA(BT_DATA_NAME_COMPLETE, name, strlen(name)),
	};

	int err = bt_le_adv_update_data(ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
	if (err) {
		LOG_ERR("Failed to update adv data (err %d)", err);
	}
	return err;
}

// -------------- CONNECTION STATUS ------------------
static void ccc_cfg_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	ARG_UNUSED(attr);
	LOG_DBG("CCC config changed, value %d", value);
}

BT_GATT_SERVICE_DEFINE(dashio_svc, BT_GATT_PRIMARY_SERVICE(BT_DASH_SERVICE_UUID),
		       BT_GATT_CHARACTERISTIC(BT_DASH_CHAR_UUID,
					      BT_GATT_CHRC_WRITE_WITHOUT_RESP | BT_GATT_CHRC_NOTIFY,
					      BT_GATT_PERM_WRITE, NULL, write_data, NULL),
		       BT_GATT_CCC(ccc_cfg_changed, BT_GATT_PERM_WRITE), );

static bool update_mtu(struct bt_conn *conn)
{
	exchange_params.func = mtu_exchange_func;

	int err = bt_gatt_exchange_mtu(conn, &exchange_params);
	if (err) {
		LOG_ERR("bt_gatt_exchange_mtu failed (err %d\n)", err);
		return false;
	}
	return true;
}

static void update_data_length(struct bt_conn *conn)
{
	LOG_DBG("Requesting Data Length Update");
	int err;
	struct bt_conn_le_data_len_param new_data_len = {
		.tx_max_len = BT_GAP_DATA_LEN_MAX,
		.tx_max_time = BT_GAP_DATA_TIME_MAX,
	};
	err = bt_conn_le_data_len_update(conn, &new_data_len);
	if (err) {
		LOG_ERR("data_len_update failed (err %d)", err);
	}
}

static void update_phy(struct bt_conn *conn)
{
	int err;
	const struct bt_conn_le_phy_param preferred_phy = {
		.options = BT_CONN_LE_PHY_OPT_NONE,
		.pref_rx_phy = BT_GAP_LE_PHY_1M, // BT_GAP_LE_PHY_1M, BT_GAP_LE_PHY_2M,
						 // BT_GAP_LE_PHY_CODED for longer range
		.pref_tx_phy = BT_GAP_LE_PHY_1M,
	};
	err = bt_conn_le_phy_update(conn, &preferred_phy);
	if (err) {
		LOG_ERR("bt_conn_le_phy_update() returned %d", err);
	}
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason)
{
	struct bt_conn_info info;
	bt_conn_get_info(conn, &info);
	if (info.role == BT_CONN_ROLE_PERIPHERAL) {
		LOG_DBG("->->->->->-> Peripheral Disconnected, reason 0x%02x %s", reason,
			bt_hci_err_to_str(reason));
		set_ble_connection_inactive(conn);
		dashio_led_disconnected(DASHIO_LED_BLE);
		adv_start();
	}
}

static void on_recycled()
{
	LOG_DBG("BLE connection RECYCLED");
	if (per_disconnect_req_starrt_adv) {
		LOG_DBG("BLE recycled start advertising");
		per_disconnect_req_starrt_adv = false;
		adv_start();
	}
}

void on_le_param_updated(struct bt_conn *conn, uint16_t interval, uint16_t latency,
			 uint16_t timeout)
{
	ARG_UNUSED(conn);
	int connection_interval = interval * 5 / 4;  // in ms
	uint16_t supervision_timeout = timeout * 10; // in ms
	LOG_DBG("Connection parameters updated: interval %d ms, latency %d intervals, timeout %d "
		"ms",
		connection_interval, latency, supervision_timeout);
}

void on_le_phy_updated(struct bt_conn *conn, struct bt_conn_le_phy_info *param)
{
	ARG_UNUSED(conn);
	if (param->tx_phy == BT_CONN_LE_TX_POWER_PHY_1M) {
		LOG_DBG("PHY updated. New PHY: 1M");
	} else if (param->tx_phy == BT_CONN_LE_TX_POWER_PHY_2M) {
		LOG_DBG("PHY updated. New PHY: 2M");
	} else if (param->tx_phy == BT_CONN_LE_TX_POWER_PHY_CODED_S8) {
		LOG_DBG("PHY updated. New PHY: Long Range");
	}
}

void on_le_data_len_updated(struct bt_conn *conn, struct bt_conn_le_data_len_info *info)
{
	ARG_UNUSED(conn);
	uint16_t tx_len = info->tx_max_len;
	uint16_t tx_time = info->tx_max_time;
	uint16_t rx_len = info->rx_max_len;
	uint16_t rx_time = info->rx_max_time;
	LOG_DBG("Data length updated. Length: %d,%d bytes, time: %d,%d us", tx_len, rx_len, tx_time,
		rx_time);
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
	.connected = on_connected,
	.disconnected = on_disconnected,
	.recycled = on_recycled,
	.le_param_updated = on_le_param_updated,
	.le_phy_updated = on_le_phy_updated,
	.le_data_len_updated = on_le_data_len_updated,
};

// -------------- SECURITY ------------------
static void count_bond_cb(const struct bt_bond_info *info, void *user_data)
{
	ARG_UNUSED(info);
	int *count = user_data;
	(*count)++;
}

int bond_count()
{
	int count = 0;
	bt_foreach_bond(BT_ID_DEFAULT, count_bond_cb, &count);
	return count;
}

static void auth_cancel(struct bt_conn *conn)
{
	char addr[BT_ADDR_LE_STR_LEN];
	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_DBG("Pairing cancelled by peer: %s", addr);

	// Optional: Clear any bond for this device since pairing was cancelled
	bt_unpair(BT_ID_DEFAULT, bt_conn_get_dst(conn));
}

static struct bt_conn_auth_cb conn_auth_cb = {.pairing_confirm = NULL,
					      .cancel = auth_cancel,
					      .passkey_display = NULL,
					      .passkey_confirm = NULL,
					      .oob_data_request = NULL};

static void pairing_complete(struct bt_conn *conn, bool bonded)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_DBG("Pairing completed: %s, bonded: %d", addr, bonded);

	if (bonded) {
		LOG_DBG("Device should be stored in bond database");
		// Force settings save
		settings_save();
	} else {
		LOG_DBG("WARNING: Device paired but NOT bonded!");
	}
}

static void pairing_failed(struct bt_conn *conn, enum bt_security_err reason)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_ERR("Pairing failed conn: %s, reason %d %s", addr, reason,
		bt_security_err_to_str(reason));
}

static struct bt_conn_auth_info_cb conn_auth_info_cb = {.pairing_complete = pairing_complete,
							.pairing_failed = pairing_failed};

int ble_notify_message(uint16_t handle, const char *message, uint16_t len)
{

	/* Wait for any previous notification to complete */
	struct ble_client_holder *bleClient = get_connection(handle);
	/* Check if we have a valid client connection */
	if (bleClient == NULL || bleClient->conn == NULL) {
		return -EINVAL;
	}

	struct bt_conn_info info;
	int err = bt_conn_get_info(bleClient->conn, &info);
	if (!err) {
		if (info.state != BT_CONN_STATE_CONNECTED) {
			LOG_ERR("BLE not connected"); //???
			return -ENOTCONN;             // Not connected
		}
	}

	/* Check if client is subscribed to notifications */
	if (!bt_gatt_is_subscribed(bleClient->conn, &dashio_svc.attrs[2], BT_GATT_CCC_NOTIFY)) {
		return -EINVAL;
	}

	/* Validate message */
	if (message == NULL) {
		return -EINVAL;
	}

	if (len <= 0) {
		return -EINVAL;
	}

	if (bleClient->send_error_ctr >= 6) { // 30 seconds
		LOG_ERR("Too many dropped messages on this connection");
	}
	err = k_sem_take(&bleClient->notify_sem, K_MSEC(5000));
	if (err != 0) {
		bleClient->send_error_ctr++;
		k_sem_give(&bleClient->notify_sem); // Release semaphore on error
		return -ETIMEDOUT;
	}

	/* Set flag before sending notification */
	atomic_set(&bleClient->notify_pending, 1);

	/* Send notification with callback */
	struct bt_gatt_notify_params params = {.uuid = NULL,
					       .attr = &dashio_svc.attrs[2],
					       .data = message,
					       .len = len,
					       .func = notify_complete_cb,
					       .user_data = bleClient};

	err = bt_gatt_notify_cb(bleClient->conn, &params);
	if (err) {
		atomic_set(&bleClient->notify_pending, 0);
		k_sem_give(&bleClient->notify_sem);
		return err;
	}

	bleClient->send_error_ctr = 0;
	dashio_led_traffic(DASHIO_LED_BLE);
	return 0;
}

int ble_set_enabled(bool enable)
{
	ble_enabled = enable;
	if (enable) {
		adv_start();
		return 0;
	}
	if (!bt_is_ready()) {
		return 0; // Before Bluetooth starts: it won't advertise
	}
	int err = bt_le_adv_stop();

	for (int i = 0; i < max_ble_clients; i++) {
		if (ble_clients[i].conn != NULL) {
			(void)bt_conn_disconnect(ble_clients[i].conn,
						 BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		}
	}
	return err;
}

bool ble_is_enabled(void)
{
	return ble_enabled;
}

void ble_client_begin(const char *id)
{
	snprintk(adv_id, sizeof(adv_id), "%s", id);
	adv_start();
}

void ble_set_peripheral_power(uint8_t _adv_power, uint8_t _conn_power)
{
	adv_power = _adv_power;
	conn_power = _conn_power;
}

static void mtu_exchange_func(struct bt_conn *conn, uint8_t att_err,
			      struct bt_gatt_exchange_params *params)
{
	ARG_UNUSED(params);
	LOG_DBG("MTU exchange %s", att_err == 0 ? "successful" : "failed");
	if (!att_err) {
		uint16_t payload_mtu = bt_gatt_get_mtu(conn);
		LOG_DBG(". New MTU: %d bytes", payload_mtu);

		uint16_t handle;
		int err = bt_hci_get_conn_handle(conn, &handle);
		if (!err && !setConnectionActive(handle, conn)) {
			LOG_DBG("Peripheral No connections left %d", handle);
			bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		}
	}
}

static void on_connected(struct bt_conn *conn, uint8_t err)
{
	struct bt_conn_info info;
	bt_conn_get_info(conn, &info);
	if (info.role == BT_CONN_ROLE_PERIPHERAL) {
		if (err) {
			LOG_ERR("Connection failed, err 0x%02x %s", err, bt_hci_err_to_str(err));
		} else {
			uint16_t handle;
			bt_hci_get_conn_handle(conn, &handle);

			if (!ble_enabled) {
				/* Connected just as BLE was turned off */
				bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
				return;
			}
			dashio_led_connected(DASHIO_LED_BLE);
			ble_app_event(DASHIO_APP_EVT_BLE_CONNECTED, handle);
			bt_security_t level = bt_conn_get_security(conn);
			LOG_DBG("Peripheral Connected, handle: %d, security level: %d", handle,
				level);

			if (!update_mtu(conn)) {
				err = bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
			} else {
				update_data_length(conn);
				update_phy(conn);
				LOG_DBG("Requesting connection power: %d db", handle);
				set_tx_power(BT_HCI_VS_LL_HANDLE_TYPE_CONN, handle, conn_power);
			}
		}
		adv_start();
	}
}

bool ble_client_init(uint8_t max_num_clients)
{

	max_ble_clients = MIN(max_num_clients, ARRAY_SIZE(ble_clients));
	initialise_client_holders();

	k_work_init(&adv_work, adv_start_handler);

	// int err = bt_conn_auth_cb_register(&conn_auth_cb);
	// if (err) {
	//     LOG_ERR("Failed to register authorization callbacks: %d", err);
	//     return false;
	// }

	// err = bt_conn_auth_info_cb_register(&conn_auth_info_cb);
	// if (err) {
	//     LOG_ERR("Failed to register authorization info callbacks: %d", err);
	//     return false;
	// }

	ble_task_tid =
		k_thread_create(&ble_task_thread_data, ble_task_stack_area,
				K_THREAD_STACK_SIZEOF(ble_task_stack_area), ble_thread_function,
				NULL, NULL, NULL, BLE_MANAGER_PRIORITY, 0, K_NO_WAIT);
#if IS_ENABLED(CONFIG_THREAD_NAME)
	k_thread_name_set(ble_task_tid, "DashIO BLE Conn");
#endif
	LOG_DBG("Bluetooth Peripheral init successful");
	return true;
}

int ble_send_message_chunk(uint16_t handle, const char *chunk, uint16_t chunk_len)
{
	// ... chunking logic ...
	int err;
	int retry_count = 0;
	const int max_retries = 5;
	do {
		err = ble_notify_message(handle, chunk, chunk_len);

		if (err == -EAGAIN) {
			retry_count++;
			if (retry_count < max_retries) {
				LOG_ERR("BLE buffers full, retry %d/%d", retry_count, max_retries);
				// Exponential backoff
				k_msleep(100 * retry_count);
			} else {
				LOG_ERR("Failed to send chunk after %d retries", max_retries);
				return err;
			}
		} else if (err) {
			LOG_ERR("Failed to send BLE, err: %d", err);
			return err;
		}
	} while (err == -EAGAIN && retry_count < max_retries);
	return 0;
}

int ble_send_chunky_message(uint16_t handle, const char *message, uint16_t message_length)
{
	if (message == NULL || message_length == 0) {
		return -EINVAL;
	}

	struct ble_client_holder *connectionHolder = get_connection(handle);
	if (connectionHolder == NULL || connectionHolder->conn == NULL) {
		return -ENOTCONN;
	}

	uint16_t maxMessageLength = bt_gatt_get_mtu(connectionHolder->conn);
	if (maxMessageLength <= 3) {
		LOG_ERR("MTU too small: %d", maxMessageLength);
		return -EINVAL;
	}

	maxMessageLength -= 3;
	int ret;
	if (message_length <= maxMessageLength) {
		// Single message
		ret = ble_send_message_chunk(handle, message, message_length);
		if (ret != 0) {
			LOG_ERR("Failed to send BLE err: %d", ret);
			return ret;
		}
		LOG_DBG("--> BLE Sent Length: %d bytes", message_length);
		// LOG_DBG("--> BLE Sent: %s", message);
		return 0;
	} else {
		// Multiple chunks - send directly from original buffer
		int start = 0;
		int chunk_num = 0;

		while (start < message_length) {
			int chunk_size = (message_length - start > maxMessageLength)
						 ? maxMessageLength
						 : (message_length - start);

			ret = ble_send_message_chunk(handle, message + start, chunk_size);
			if (ret != 0) {
				LOG_ERR("Failed to send BLE chunk num: %d, err: %d", chunk_num,
					ret);
				return ret;
			}

			start += chunk_size;
			chunk_num++;
		}
	}
	LOG_DBG("--> BLE Sent Length: %d bytes", message_length);
	return 0;
}

static void ble_send_to_all(const char *message, uint16_t message_length)
{
	struct bt_conn_info info;
	uint16_t ble_handle;
	for (int i = 0; i < max_ble_clients; i++) {
		if (ble_clients[i].conn &&
		    (!bt_conn_get_info(ble_clients[i].conn, &info)) &&
		    (info.state == BT_CONN_STATE_CONNECTED)) {
			int err = bt_hci_get_conn_handle(ble_clients[i].conn, &ble_handle);
			if (err) {
				continue;
			}
			ble_send_chunky_message(ble_handle, message, message_length);
		}
	}
}

/* Send an outbound message over BLE */
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
struct dash_sec_session *dashio_ble_session(uint16_t handle)
{
	struct ble_client_holder *client = get_connection(handle);

	return (client != NULL && client->conn != NULL) ? &client->sec : NULL;
}

#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES)
/* Send a private reply encrypted to each connection it's for, never in plain text */
static void ble_send_encrypted(const struct dashio_tx_meta *meta, const char *message,
			       uint16_t message_length)
{
	/* Base64 of DASH_SEC_MAX_PLAINTEXT_LEN, plus the header, counter and GCM tag */
	static char encrypted[DASH_SEC_MAX_PLAINTEXT_LEN * 4 / 3 + 128];

	for (int i = 0; i < max_ble_clients; i++) {
		struct ble_client_holder *client = &ble_clients[i];

		if (client->conn == NULL ||
		    (meta->to.connection != DASHIO_ALL_CONN &&
		     meta->to.connection_id.ble_connection_handle != client->connection_handle)) {
			continue;
		}
		int len = dash_sec_encrypt_message(&client->sec, message, message_length, encrypted,
						   sizeof(encrypted));
		if (len < 0) {
			/* -ENOTCONN: this connection hasn't done the handshake */
			if (len != -ENOTCONN) {
				LOG_WRN("BLE %u: encrypted reply not sent: %d",
					client->connection_handle, len);
			}
			continue;
		}
		ble_send_chunky_message(client->connection_handle, encrypted, len);
	}
}
#endif // CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES
#endif

/* Send a message, or several in one, to the connections meta says */
static void ble_send(const struct dashio_tx_meta *meta, const char *message, uint16_t length)
{
	if (meta->to.connection == DASHIO_ALL_CONN) {
		ble_send_to_all(message, length);
	} else {
		ble_send_chunky_message(meta->to.connection_id.ble_connection_handle, message,
					length);
	}
}

/* A private reply, encrypted for each connection, so not sent in a batch */
static bool ble_is_private(struct net_buf *buf)
{
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES)
	return dashio_ble_sec_is_private((const char *)buf->data, buf->len);
#else
	ARG_UNUSED(buf);
	return false;
#endif
}

/*
 * Consecutive messages for the same connections are sent together, in as few notifications as
 * they fit: each waits a connection event for the one before. The Dash app takes the messages
 * from the stream at their newlines, wherever the notifications split them.
 */
static char DASHIO_PSRAM_BSS ble_batch[CONFIG_BT_L2CAP_TX_MTU - 3];

/* The most a notification can carry to every connection meta says; 0 if none is connected */
static uint16_t ble_batch_limit(const struct dashio_tx_meta *meta)
{
	uint16_t limit = 0;

	for (int i = 0; i < max_ble_clients; i++) {
		struct ble_client_holder *client = &ble_clients[i];

		if (client->conn == NULL ||
		    (meta->to.connection != DASHIO_ALL_CONN &&
		     meta->to.connection_id.ble_connection_handle != client->connection_handle)) {
			continue;
		}
		uint16_t mtu = bt_gatt_get_mtu(client->conn);

		if (mtu > 3) {
			limit = (limit == 0) ? mtu - 3 : MIN(limit, mtu - 3);
		}
	}
	return MIN(limit, sizeof(ble_batch));
}

static bool ble_same_target(const struct dashio_tx_meta *a, const struct dashio_tx_meta *b)
{
	if (a->to.connection == DASHIO_ALL_CONN || b->to.connection == DASHIO_ALL_CONN) {
		return a->to.connection == b->to.connection;
	}
	return a->to.connection_id.ble_connection_handle ==
	       b->to.connection_id.ble_connection_handle;
}

/* Send a message, with the messages queued after it for the same connections that fit with it */
static void ble_send_tx_buf(struct net_buf *buf)
{
	const struct dashio_tx_meta meta = *dashio_tx_meta(buf);
	uint16_t limit = ble_batch_limit(&meta);

	if (ble_is_private(buf)) {
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES)
		ble_send_encrypted(&meta, (const char *)buf->data, buf->len);
#endif
		net_buf_unref(buf);
		return;
	}
	if (buf->len > limit) {
		ble_send(&meta, (const char *)buf->data, buf->len); // Sent in chunks if it's long
		net_buf_unref(buf);
		return;
	}

	uint16_t length = 0;
	int count = 0;

	while (true) {
		memcpy(&ble_batch[length], buf->data, buf->len);
		length += buf->len;
		count++;
		net_buf_unref(buf);

		buf = dashio_tx_queue_peek(&ble_tx_queue);
		if (buf == NULL || ble_is_private(buf) || length + buf->len > limit ||
		    !ble_same_target(&meta, dashio_tx_meta(buf))) {
			break;
		}
		buf = dashio_tx_queue_get(&ble_tx_queue, K_NO_WAIT);
	}
	LOG_DBG("BLE batch: %d messages, %u bytes", count, length);
	ble_send(&meta, ble_batch, length);
}

/* BLE thread function - sends the outbound messages */
void ble_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	dashio_tx_queue_start(&ble_tx_queue);
	while (1) {
		struct net_buf *buf = dashio_tx_queue_get(&ble_tx_queue, K_FOREVER);

		if (buf != NULL) {
			ble_send_tx_buf(buf);
		}
	}
}
