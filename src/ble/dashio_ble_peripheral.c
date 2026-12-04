/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The BLE connection: a peripheral with the Dash service, one characteristic that phones write
 * messages to and get notifications from. Up to CONFIG_DASHIO_BLE_MAX_CLIENTS phones at once,
 * each with its own parser (and security session). One thread sends the outbound messages.
 */

#include <dashio_ble_peripheral.h>
#include <zephyr/bluetooth/hci_vs.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/zbus/zbus.h>
#include <dashio_rx_msg_parser.h>
#include <dashio_internals.h>
#include <dashio_led.h>
#ifdef CONFIG_DASHIO_BLE_SECURITY
#include <dashio_ble_security.h>
#endif

LOG_MODULE_REGISTER(ble_peripheral, CONFIG_DASHIO_BLE_LOG_LEVEL);

#define NO_HANDLE               UINT16_MAX
#define ATT_HEADER_LEN          3 // A notification carries the MTU less this
#define BLE_SEND_TRIES          5 // While the stack's buffers are full
#define NOTIFY_TIMEOUT          K_SECONDS(5)
#define BLE_DEVICE_NAME_MAX_LEN 248 // BLE spec maximum

struct ble_client {
	struct bt_conn *conn; // NULL: a free slot
	uint16_t handle;
	uint8_t send_errors;        // Notifications in a row that timed out
	struct k_sem notify_sem;    // Taken from a notification until the stack has sent it
	dashio_rx_message_t parser; // Messages from this client
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
	struct dash_sec_session sec; // Its security session, reset on connect and disconnect
#endif
};

static struct ble_client ble_clients[CONFIG_DASHIO_BLE_MAX_CLIENTS];

static struct bt_gatt_exchange_params exchange_params;
static struct k_work adv_work;
static bool ble_enabled = true;     // dashio_ble_enable()
static bool restart_adv_on_recycle; // A phone disconnected: advertise once its slot is free
static int8_t adv_power;            // dBm, for the vendor TX power command
static int8_t conn_power;
static char adv_name[BLE_DEVICE_NAME_MAX_LEN]; // DEVICE_NAME_PREFIX and the device type

K_THREAD_STACK_DEFINE(ble_task_stack_area, CONFIG_DASHIO_BLE_STACK_SIZE);
static struct k_thread ble_task_thread_data;

static const struct bt_le_adv_param *adv_param = BT_LE_ADV_PARAM(
	BT_LE_ADV_OPT_CONN, BT_GAP_ADV_FAST_INT_MIN_2, BT_GAP_ADV_FAST_INT_MAX_2, NULL);

static const struct bt_data sd[] = {// Scan response: the Dash service
				    BT_DATA_BYTES(BT_DATA_UUID128_ALL, BT_DASH_SERVICE_UUID_VAL)};

DASHIO_TX_QUEUE_DEFINE(ble_tx_queue, DASHIO_BLE_PERIPHERAL_BIT);

static void ble_app_event(enum dashio_app_event event, uint16_t handle)
{
	dashio_connection_t conn;

	dashio_conn_ble_peripheral_init(&conn, handle);
	dashio_app_event(event, &conn, 0);
}

/* Set the radio's TX power for advertising or a connection (a vendor command; not every
 * controller has it)
 */
static void set_tx_power(uint8_t handle_type, uint16_t handle, int8_t level)
{
	struct net_buf *buf = bt_hci_cmd_alloc(K_FOREVER);
	struct net_buf *rsp = NULL;

	if (!buf) {
		LOG_ERR("Unable to allocate command buffer");
		return;
	}
	struct bt_hci_cp_vs_write_tx_power_level *cp = net_buf_add(buf, sizeof(*cp));

	cp->handle = sys_cpu_to_le16(handle);
	cp->handle_type = handle_type;
	cp->tx_power_level = level;

	int err = bt_hci_cmd_send_sync(BT_HCI_OP_VS_WRITE_TX_POWER_LEVEL, buf, &rsp);

	if (err) {
		LOG_ERR("Set BLE Tx power err: %d", err);
		return;
	}
	LOG_DBG("BLE Tx Power: %d db",
		((struct bt_hci_rp_vs_write_tx_power_level *)rsp->data)->selected_tx_power);
	net_buf_unref(rsp);
}

static bool client_connected(const struct ble_client *client)
{
	struct bt_conn_info info;

	return client->conn != NULL && bt_conn_get_info(client->conn, &info) == 0 &&
	       info.state == BT_CONN_STATE_CONNECTED;
}

static struct ble_client *client_by_conn(const struct bt_conn *conn)
{
	for (size_t i = 0; i < ARRAY_SIZE(ble_clients); i++) {
		if (ble_clients[i].conn == conn) {
			return &ble_clients[i];
		}
	}
	return NULL;
}

/* Whether a message with this meta goes to this client */
static bool client_is_target(const struct ble_client *client, const struct dashio_tx_meta *meta)
{
	return client->conn != NULL &&
	       (meta->to.connection == DASHIO_ALL_CONN ||
		meta->to.connection_id.ble_connection_handle == client->handle);
}

uint8_t get_num_connections(void)
{
	uint8_t count = 0;

	for (size_t i = 0; i < ARRAY_SIZE(ble_clients); i++) {
		count += client_connected(&ble_clients[i]) ? 1 : 0;
	}
	return count;
}

/* Take a slot for a connection (its own if it has one); false if they're all in use */
static bool client_add(uint16_t handle, struct bt_conn *conn)
{
	struct ble_client *client = NULL;

	for (size_t i = 0; i < ARRAY_SIZE(ble_clients); i++) {
		if (ble_clients[i].conn != NULL && ble_clients[i].handle == handle) {
			client = &ble_clients[i];
			if (client->conn == conn) {
				return true; // Already in
			}
			break; // Handle reused by a new connection
		}
	}
	for (size_t i = 0; client == NULL && i < ARRAY_SIZE(ble_clients); i++) {
		if (!client_connected(&ble_clients[i])) {
			client = &ble_clients[i];
		}
	}
	if (client == NULL) {
		return false;
	}
	client->conn = conn;
	client->handle = handle;
	dashio_rx_message_reset(&client->parser);
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
	dash_sec_reset(&client->sec); // New connection, new session
#endif
	return true;
}

static void client_remove(struct bt_conn *conn)
{
	struct ble_client *client = client_by_conn(conn);

	if (client == NULL) {
		return;
	}
	LOG_DBG("BLE %u disconnected", client->handle);
	/* The stack no longer gives the handle of a disconnected connection */
	ble_app_event(DASHIO_APP_EVT_BLE_DISCONNECTED, client->handle);
	client->conn = NULL;
	client->handle = NO_HANDLE;
	client->send_errors = 0;
	dashio_rx_message_free(&client->parser);
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
	dash_sec_reset(&client->sec);
#endif
	restart_adv_on_recycle = true;
}

/* A phone wrote to the characteristic: the bytes go to its parser */
static ssize_t write_data(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			  uint16_t len, uint16_t offset, uint8_t flags)
{
	ARG_UNUSED(attr);
	ARG_UNUSED(offset);
	ARG_UNUSED(flags);

	struct ble_client *client = client_by_conn(conn);

	if (client == NULL) {
		return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
	}
	dashio_led_traffic(DASHIO_LED_BLE);
	dashio_conn_ble_peripheral_init(&client->parser.dashio_connection, client->handle);
	(void)dashio_rx_feed(&client->parser, buf, len);
	return len;
}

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

#define DASH_CHAR_ATTR (&dashio_svc.attrs[2]) // The characteristic's value

static void adv_start_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	if (!ble_enabled) {
		return;
	}
	const struct bt_data ad[] = {
		BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
		BT_DATA(BT_DATA_NAME_COMPLETE, adv_name, strlen(adv_name))};
	int err = bt_le_adv_start(adv_param, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));

	if (err == -EALREADY) {
		return; // Still advertising
	}
	if (err) {
		LOG_ERR("Advertising failed to start (err %d)", err);
		return;
	}
	LOG_DBG("Advertising started, Request power: %d db", adv_power);
	set_tx_power(BT_HCI_VS_LL_HANDLE_TYPE_ADV, 0, adv_power);
}

/* Advertise while there's room for another phone */
static void adv_start(void)
{
	if (ble_enabled && get_num_connections() < ARRAY_SIZE(ble_clients)) {
		k_work_submit(&adv_work);
	}
}

/* The MTU is agreed: the connection takes a client slot, so its writes are read */
static void mtu_exchange_func(struct bt_conn *conn, uint8_t att_err,
			      struct bt_gatt_exchange_params *params)
{
	ARG_UNUSED(params);
	uint16_t handle;

	if (att_err) {
		LOG_DBG("MTU exchange failed");
		return;
	}
	LOG_DBG("MTU exchange successful. New MTU: %d bytes", bt_gatt_get_mtu(conn));
	if (bt_hci_get_conn_handle(conn, &handle) == 0 && !client_add(handle, conn)) {
		LOG_DBG("Peripheral No connections left %d", handle);
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}
}

/* Ask for the longest data length, and the 1M PHY (2M or Coded for speed or range) */
static void update_link(struct bt_conn *conn)
{
	const struct bt_conn_le_data_len_param data_len = {
		.tx_max_len = BT_GAP_DATA_LEN_MAX,
		.tx_max_time = BT_GAP_DATA_TIME_MAX,
	};
	const struct bt_conn_le_phy_param phy = {
		.options = BT_CONN_LE_PHY_OPT_NONE,
		.pref_rx_phy = BT_GAP_LE_PHY_1M,
		.pref_tx_phy = BT_GAP_LE_PHY_1M,
	};
	int err = bt_conn_le_data_len_update(conn, &data_len);

	if (err) {
		LOG_ERR("data_len_update failed (err %d)", err);
	}
	err = bt_conn_le_phy_update(conn, &phy);
	if (err) {
		LOG_ERR("bt_conn_le_phy_update() returned %d", err);
	}
}

static void on_connected(struct bt_conn *conn, uint8_t err)
{
	struct bt_conn_info info;
	uint16_t handle;

	if (bt_conn_get_info(conn, &info) || info.role != BT_CONN_ROLE_PERIPHERAL) {
		return;
	}
	if (err) {
		LOG_ERR("Connection failed, err 0x%02x %s", err, bt_hci_err_to_str(err));
		adv_start();
		return;
	}
	if (!ble_enabled) {
		/* Connected just as BLE was turned off */
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		return;
	}
	bt_hci_get_conn_handle(conn, &handle);
	dashio_led_connected(DASHIO_LED_BLE);
	ble_app_event(DASHIO_APP_EVT_BLE_CONNECTED, handle);
	LOG_DBG("Peripheral Connected, handle: %d, security level: %d", handle,
		bt_conn_get_security(conn));

	exchange_params.func = mtu_exchange_func;
	err = bt_gatt_exchange_mtu(conn, &exchange_params);
	if (err) {
		LOG_ERR("bt_gatt_exchange_mtu failed (err %d)", err);
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	} else {
		update_link(conn);
		LOG_DBG("Requesting connection power: %d db", conn_power);
		set_tx_power(BT_HCI_VS_LL_HANDLE_TYPE_CONN, handle, conn_power);
	}
	adv_start();
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason)
{
	struct bt_conn_info info;

	if (bt_conn_get_info(conn, &info) || info.role != BT_CONN_ROLE_PERIPHERAL) {
		return;
	}
	LOG_DBG("Peripheral Disconnected, reason 0x%02x %s", reason, bt_hci_err_to_str(reason));
	client_remove(conn);
	dashio_led_disconnected(DASHIO_LED_BLE);
	adv_start();
}

/* The disconnected connection's object is free: advertising can take it */
static void on_recycled(void)
{
	LOG_DBG("BLE connection RECYCLED");
	if (restart_adv_on_recycle) {
		restart_adv_on_recycle = false;
		adv_start();
	}
}

static void on_le_param_updated(struct bt_conn *conn, uint16_t interval, uint16_t latency,
				uint16_t timeout)
{
	ARG_UNUSED(conn);
	/* Units: interval 1.25 ms, timeout 10 ms */
	LOG_DBG("Connection parameters updated: interval %d ms, latency %d intervals, timeout %d "
		"ms",
		interval * 5 / 4, latency, timeout * 10);
}

static void on_le_phy_updated(struct bt_conn *conn, struct bt_conn_le_phy_info *param)
{
	ARG_UNUSED(conn);
	LOG_DBG("PHY updated. New PHY: %s", param->tx_phy == BT_GAP_LE_PHY_2M      ? "2M"
					    : param->tx_phy == BT_GAP_LE_PHY_CODED ? "Long Range"
										   : "1M");
}

static void on_le_data_len_updated(struct bt_conn *conn, struct bt_conn_le_data_len_info *info)
{
	ARG_UNUSED(conn);
	LOG_DBG("Data length updated. Length: %d,%d bytes, time: %d,%d us", info->tx_max_len,
		info->rx_max_len, info->tx_max_time, info->rx_max_time);
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
	.connected = on_connected,
	.disconnected = on_disconnected,
	.recycled = on_recycled,
	.le_param_updated = on_le_param_updated,
	.le_phy_updated = on_le_phy_updated,
	.le_data_len_updated = on_le_data_len_updated,
};

static void notify_complete_cb(struct bt_conn *conn, void *user_data)
{
	ARG_UNUSED(conn);
	struct ble_client *client = user_data;

	k_sem_give(&client->notify_sem);
}

/* One notification, once the one before it has gone */
static int ble_notify(struct ble_client *client, const char *data, uint16_t len)
{
	if (!client_connected(client)) {
		return -ENOTCONN;
	}
	if (!bt_gatt_is_subscribed(client->conn, DASH_CHAR_ATTR, BT_GATT_CCC_NOTIFY)) {
		return -EINVAL;
	}
	if (client->send_errors >= 6) { // 30 seconds
		LOG_ERR("Too many dropped messages on this connection");
	}
	if (k_sem_take(&client->notify_sem, NOTIFY_TIMEOUT) != 0) {
		client->send_errors++;
		k_sem_give(&client->notify_sem); // Don't wait on a lost callback for good
		return -ETIMEDOUT;
	}

	struct bt_gatt_notify_params params = {.attr = DASH_CHAR_ATTR,
					       .data = data,
					       .len = len,
					       .func = notify_complete_cb,
					       .user_data = client};
	int err = bt_gatt_notify_cb(client->conn, &params);

	if (err) {
		k_sem_give(&client->notify_sem);
		return err;
	}
	client->send_errors = 0;
	dashio_led_traffic(DASHIO_LED_BLE);
	return 0;
}

/* Send a message to one client, in notifications as long as its MTU allows */
static int ble_send_to(struct ble_client *client, const char *message, uint16_t length)
{
	uint16_t mtu = bt_gatt_get_mtu(client->conn);

	if (mtu <= ATT_HEADER_LEN) {
		LOG_ERR("MTU too small: %d", mtu);
		return -EINVAL;
	}
	uint16_t max_len = mtu - ATT_HEADER_LEN;

	for (uint16_t start = 0; start < length;) {
		uint16_t len = MIN(length - start, max_len);
		int err;

		for (int tries = 1; (err = ble_notify(client, &message[start], len)) == -EAGAIN &&
				    tries < BLE_SEND_TRIES;
		     tries++) {
			LOG_WRN("BLE buffers full, retry %d/%d", tries, BLE_SEND_TRIES - 1);
			k_msleep(100 * tries);
		}
		if (err) {
			LOG_ERR("Failed to send BLE at %u of %u bytes, err: %d", start, length,
				err);
			return err;
		}
		start += len;
	}
	LOG_DBG("--> BLE Sent Length: %d bytes", length);
	return 0;
}

/* Send a message, or several in one, to the connections meta says */
static void ble_send(const struct dashio_tx_meta *meta, const char *message, uint16_t length)
{
	for (size_t i = 0; i < ARRAY_SIZE(ble_clients); i++) {
		if (client_is_target(&ble_clients[i], meta)) {
			(void)ble_send_to(&ble_clients[i], message, length);
		}
	}
}

#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
static struct ble_client *client_by_handle(uint16_t handle)
{
	for (size_t i = 0; i < ARRAY_SIZE(ble_clients); i++) {
		if (ble_clients[i].conn != NULL && ble_clients[i].handle == handle) {
			return &ble_clients[i];
		}
	}
	return NULL;
}

struct dash_sec_session *dashio_ble_session(uint16_t handle)
{
	struct ble_client *client = client_by_handle(handle);

	return client != NULL ? &client->sec : NULL;
}
#endif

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

#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES)
/* Send a private reply encrypted to each connection it's for, never in plain text */
static void ble_send_encrypted(const struct dashio_tx_meta *meta, const char *message,
			       uint16_t message_length)
{
	/* Base64 of DASH_SEC_MAX_PLAINTEXT_LEN, plus the header, counter and GCM tag */
	static char encrypted[DASH_SEC_MAX_PLAINTEXT_LEN * 4 / 3 + 128];

	for (size_t i = 0; i < ARRAY_SIZE(ble_clients); i++) {
		struct ble_client *client = &ble_clients[i];

		if (!client_is_target(client, meta)) {
			continue;
		}
		int len = dash_sec_encrypt_message(&client->sec, message, message_length, encrypted,
						   sizeof(encrypted));

		if (len >= 0) {
			(void)ble_send_to(client, encrypted, len);
		} else if (len != -ENOTCONN) { // -ENOTCONN: no handshake on this connection
			LOG_WRN("BLE %u: encrypted reply not sent: %d", client->handle, len);
		}
	}
}
#endif

/*
 * Consecutive messages for the same connections are sent together, in as few notifications as
 * they fit: each waits a connection event for the one before. The Dash app takes the messages
 * from the stream at their newlines, wherever the notifications split them.
 */
static char DASHIO_PSRAM_BSS ble_batch[CONFIG_BT_L2CAP_TX_MTU - ATT_HEADER_LEN];

/* The most a notification can carry to every connection meta says; 0 if none is connected */
static uint16_t ble_batch_limit(const struct dashio_tx_meta *meta)
{
	uint16_t limit = sizeof(ble_batch);
	bool any = false;

	for (size_t i = 0; i < ARRAY_SIZE(ble_clients); i++) {
		if (!client_is_target(&ble_clients[i], meta)) {
			continue;
		}
		uint16_t mtu = bt_gatt_get_mtu(ble_clients[i].conn);

		if (mtu > ATT_HEADER_LEN) {
			limit = MIN(limit, mtu - ATT_HEADER_LEN);
			any = true;
		}
	}
	return any ? limit : 0;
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

/* The BLE thread: sends the outbound messages */
static void ble_thread_function(void *p1, void *p2, void *p3)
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

	for (size_t i = 0; i < ARRAY_SIZE(ble_clients); i++) {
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
	snprintk(adv_name, sizeof(adv_name), DEVICE_NAME_PREFIX "%s", id);
	adv_start();
}

void ble_set_peripheral_power(int8_t adv_dbm, int8_t conn_dbm)
{
	adv_power = adv_dbm;
	conn_power = conn_dbm;
}

bool ble_client_init(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(ble_clients); i++) {
		ble_clients[i].handle = NO_HANDLE;
		k_sem_init(&ble_clients[i].notify_sem, 1, 1);
		dashio_rx_message_init(&ble_clients[i].parser);
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
		dash_sec_reset(&ble_clients[i].sec);
#endif
	}
	k_work_init(&adv_work, adv_start_handler);

	(void)k_thread_create(&ble_task_thread_data, ble_task_stack_area,
			      K_THREAD_STACK_SIZEOF(ble_task_stack_area), ble_thread_function, NULL,
			      NULL, NULL, BLE_MANAGER_PRIORITY, 0, K_NO_WAIT);
	(void)k_thread_name_set(&ble_task_thread_data, "DashIO BLE Conn");
	LOG_DBG("Bluetooth Peripheral init successful");
	return true;
}
