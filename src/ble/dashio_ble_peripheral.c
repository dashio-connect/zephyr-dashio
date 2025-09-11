#include <dashio_ble_peripheral.h>
#include <zephyr/zbus/zbus.h>
#include <dashio_rx_msg_parser.h>
#include <stdio.h>
#include <zephyr/logging/log.h>
#include <dashio_internals.h>

//LOG_MODULE_REGISTER(blePeripheral, CONFIG_DASHIO_LOG_LEVEL);

uint8_t max_ble_clients = 1;

//Clean BLE usage example for Zephyr:
// Global or task-local parser
static dashio_rx_message_t ble_parser;

static struct bt_gatt_exchange_params exchange_params;
static struct bt_conn *bond_conn = NULL;
struct ble_client_holder *ble_clients = NULL;

static struct k_work adv_work;

uint8_t per_request_disconnect_retry_ctr = 0;

bool per_disconnect_req_starrt_adv = false;

uint8_t adv_power = 0;
uint8_t conn_power = 0;

static k_tid_t ble_task_tid = 0;

K_THREAD_STACK_DEFINE(ble_task_stack_area, BLE_MANAGER_STACK_SIZE);
struct k_thread ble_task_thread_data;

static const struct bt_le_adv_param *adv_param = BT_LE_ADV_PARAM(BT_LE_ADV_OPT_CONN, BT_GAP_ADV_FAST_INT_MIN_2, BT_GAP_ADV_FAST_INT_MAX_2, NULL);


#define BLE_DEVICE_NAME_MAX_LEN 248  // BLE spec maximum
static char adv_id[BLE_DEVICE_NAME_MAX_LEN];

static const struct bt_data sd[] = { // Secondary advertising data
    BT_DATA_BYTES(BT_DATA_UUID128_ALL, BT_DASH_SERVICE_UUID_VAL)
};

ZBUS_SUBSCRIBER_DEFINE(ble_outbound_sub, 4);

void ble_thread_function(void *p1, void *p2, void *p3);
static void mtu_exchange_func(struct bt_conn *conn, uint8_t err, struct bt_gatt_exchange_params *params);
static void on_connected(struct bt_conn *conn, uint8_t err);
struct ble_client_holder *get_connection(uint16_t conn_handle);


// return number of messages processed
int ble_rx_msg(uint16_t handle, uint16_t ble_message_len, const char* ble_message) {
    int err;
    const char *remaining = ble_message;
    size_t remaining_len = ble_message_len;
    int messages_processed = 0;

    // Set connection info
    err = dashio_conn_ble_peripheral_init(&ble_parser.dashio_connection, handle);

    while (remaining_len > 0) {
        // Process fragment, get pointer to remaining data
        const char *next = dashio_message_append_fragment(&ble_parser, remaining, remaining_len);

        if (ble_parser.error_state != 0) {
            // Error occurred
            printk("Error processing fragment: %d", ble_parser.error_state);
            return -ble_parser.error_state;
        }

        if (next != NULL) {
            // Message completed
            messages_processed++;

            // Get the completed message structure
            const dashio_rx_msg_t* completed_msg = dashio_get_completed_rx_msg(&ble_parser);

            if (completed_msg && completed_msg->control_type != DASHIO_CONTROL_INVALID) {
                // Send the structured message to DCM
                printk("Received type: %d\n", completed_msg->control_type);
                err = send_rx_msg_to_dcm(completed_msg);
                if (err) {
                    printk("Failed to send message to DCM: %d\n", err);
                }
            }

            // Calculate how many bytes were consumed
            size_t consumed = next - remaining;

            // Reset for next message
            dashio_rx_message_reset(&ble_parser);
            dashio_conn_ble_peripheral_init(&ble_parser.dashio_connection, handle);

            // Continue with remaining fragment
            remaining = next;
            remaining_len -= consumed;
        } else {
            // Fragment completely processed, but message incomplete
            // Wait for more data
            break;
        }
    }

    return messages_processed;
}

void ble_task_cleanup(void) {
    dashio_rx_message_free(&ble_parser);
}

int ble_tx_msg(uint16_t handle, const char *ble_message, uint16_t ble_message_len)
{
    struct ble_client_holder *connectionHolder = get_connection(handle);
    if (connectionHolder == NULL || connectionHolder->conn == NULL) {
        return -ENOTCONN;
    }

    struct ble_message* msg = ble_message_alloc(handle, ble_message_len, ble_message);
    if (!msg) {
        return -ENOMEM;
    }

        /* Send failed - cleanup */
    k_free(msg);
    return -ECANCELED;
}

/* Callback function for notification completion */
static void notify_complete_cb(struct bt_conn *conn, void *user_data) {
    ARG_UNUSED(conn);
    struct ble_client_holder *client = (struct ble_client_holder *)user_data;
    if (client) {
        atomic_set(&client->notify_pending, 0);
        k_sem_give(&client->notify_sem);
    }
}

void initialise_client_holders() {
    if (ble_clients == NULL) {
        ble_clients = (struct ble_client_holder*)malloc(max_ble_clients * sizeof(struct ble_client_holder));
    }

    if (ble_clients != NULL) {
        for (int i = 0; i < max_ble_clients; i++) {
            ble_clients[i].conn = NULL;
            ble_clients[i].connection_handle = 65535;
            k_sem_init(&ble_clients[i].notify_sem, 1, 1);
            atomic_set(&ble_clients[i].notify_pending, 0);
            ble_clients[i].send_error_ctr = 0;
        }
    }
}

struct ble_client_holder *get_connection(uint16_t conn_handle) {
    if (ble_clients != NULL) {
        for (int i = 0; i < max_ble_clients; i++) {
            if (ble_clients[i].connection_handle == conn_handle) {
                return &ble_clients[i];
            }
        }
    }
    return NULL;
}

uint8_t get_num_connections() {
    uint8_t num_connections = 0;
    struct bt_conn_info info;
    if (ble_clients != NULL) {
        for (int i = 0; i < max_ble_clients; i++) {
            if (ble_clients[i].conn && (!bt_conn_get_info(ble_clients[i].conn, &info)) && (info.state == BT_CONN_STATE_CONNECTED)) {
                num_connections++;
            }
        }
    }
    return num_connections;
}

bool has_connection(void){
    struct bt_conn_info info;
    if (ble_clients != NULL) {
        for (int i = 0; i < max_ble_clients; i++) {
            if (ble_clients[i].conn && (!bt_conn_get_info(ble_clients[i].conn, &info)) && (info.state == BT_CONN_STATE_CONNECTED)){
                return true;
            }
        }
    }
    return false;
}

bool per_is_bond_conn(struct bt_conn *conn) {
    if ((bond_conn) && (conn)) {
        const bt_addr_le_t *addr = bt_conn_get_dst(conn);
        const bt_addr_le_t *bond_addr = bt_conn_get_dst(bond_conn);
        return (bt_addr_le_cmp(addr, bond_addr) == 0);
    } else {
        return false;
    }
}

bool setConnectionActive(uint16_t conn_handle, struct bt_conn *conn) {
    bool success = false;
    struct bt_conn_info info;
    if (ble_clients != NULL) {
        for (int i = 0; i < max_ble_clients; i++) { // Just in case it already exists
            if (ble_clients[i].connection_handle == conn_handle) {
                ble_clients[i].conn = conn;
                success = true;
                break;
            }
        }

        if (!success) { // Find an inactive conn holder and use it
            for (int i = 0; i < max_ble_clients; i++) {
                if (!ble_clients[i].conn || ((!bt_conn_get_info(ble_clients[i].conn, &info)) && (info.state != BT_CONN_STATE_CONNECTED))){
                    ble_clients[i].conn = conn;
                    ble_clients[i].connection_handle = conn_handle;
                    success = true;
                    break;
                }
            }
        }
    }
    return success;
}

void set_ble_connection_inactive(struct bt_conn *conn) {
    if (ble_clients != NULL) {
        for (int i = 0; i < max_ble_clients; i++) {
            if (ble_clients[i].conn == conn) {
                printk("BLE Conn Disconnected and inactive for handle: %d\n", ble_clients[i].connection_handle);
                ble_clients[i].conn = NULL;
                ble_clients[i].connection_handle = -1;
                ble_clients[i].send_error_ctr = 0;
                per_disconnect_req_starrt_adv = true;
                break;
            }
        }
    }
}

static ssize_t writeData(struct bt_conn *conn,
                          const struct bt_gatt_attr *attr,
                          const void *buf,
                          uint16_t len, uint16_t offset, uint8_t flags) {
    ARG_UNUSED(attr);
    ARG_UNUSED(offset);
    ARG_UNUSED(flags);

    uint16_t handle;
    int err = bt_hci_get_conn_handle(conn, &handle);
    if (err) {
         return 0;
    }
    err = ble_rx_msg(handle, len, buf);
    if (err){
        return 0;
    }
    return len;
}

static void adv_start_handler(struct k_work *work) {
    ARG_UNUSED(work);

    char name[DEVICE_NAME_PREFIX_LEN + strlen(adv_id)];
    strcpy(name, DEVICE_NAME_PREFIX);
    strcpy(name + DEVICE_NAME_PREFIX_LEN, adv_id);

    const struct bt_data ad[] = { // Primary advertising data
        BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
        BT_DATA(BT_DATA_NAME_COMPLETE, name, strlen(name))
    };

    int err = bt_le_adv_start(adv_param, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
    if (err) {
        printk("Advertising failed to start (err %d)\n", err);
    } else {
        printk("Advertising started, Request power: %d db\n", adv_power);
        set_tx_power(BT_HCI_VS_LL_HANDLE_TYPE_ADV, 0, adv_power);
    }
}

static void adv_start(void) {
    if (get_num_connections() < max_ble_clients) {
        k_work_submit(&adv_work);
    }
}

int ble_update_adv_data(const char *id) {
    strncpy(adv_id, id, sizeof(adv_id) - 1);
    adv_id[sizeof(adv_id) - 1] = '\0';

    char name[DEVICE_NAME_PREFIX_LEN + strlen(id)];
    strcpy(name, DEVICE_NAME_PREFIX);
    strcpy(name + DEVICE_NAME_PREFIX_LEN, id);

    struct bt_data ad[] = {
        BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
        BT_DATA(BT_DATA_NAME_COMPLETE, name, strlen(name)),
    };

    int err = bt_le_adv_update_data(ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
    if (err) {
        printk("Failed to update adv data (err %d)\n", err);
    } else {
        printk("Advertising data updated\n");
    }
    return err;
}

// -------------- CONNECTION STATUS ------------------
static void ccc_cfg_changed(const struct bt_gatt_attr *attr, uint16_t value) {
    ARG_UNUSED(attr);
    printk("CCC config changed, value %d\n", value);
}

BT_GATT_SERVICE_DEFINE(dashio_svc,
    BT_GATT_PRIMARY_SERVICE(BT_DASH_SERVICE_UUID),
    BT_GATT_CHARACTERISTIC(BT_DASH_CHAR_UUID, BT_GATT_CHRC_WRITE_WITHOUT_RESP | BT_GATT_CHRC_NOTIFY, BT_GATT_PERM_WRITE, NULL, writeData, NULL),
    BT_GATT_CCC(ccc_cfg_changed, BT_GATT_PERM_WRITE),
);

static bool update_mtu(struct bt_conn *conn) {
    exchange_params.func = mtu_exchange_func;

    int err = bt_gatt_exchange_mtu(conn, &exchange_params);
    if (err) {
        printk("bt_gatt_exchange_mtu failed (err %d\n)", err);
        return false;
    }
    return true;
}

static void update_data_length(struct bt_conn *conn) {
    printk("Requesting Data Length Update\n");
    int err;
    struct bt_conn_le_data_len_param new_data_len = {
        .tx_max_len = BT_GAP_DATA_LEN_MAX,
        .tx_max_time = BT_GAP_DATA_TIME_MAX,
    };
    err = bt_conn_le_data_len_update(conn, &new_data_len);
    if (err) {
        printk("data_len_update failed (err %d)\n", err);
    }
}

static void update_phy(struct bt_conn *conn) {
    int err;
    const struct bt_conn_le_phy_param preferred_phy = {
        .options = BT_CONN_LE_PHY_OPT_NONE,
        .pref_rx_phy = BT_GAP_LE_PHY_1M, // BT_GAP_LE_PHY_1M, BT_GAP_LE_PHY_2M, BT_GAP_LE_PHY_CODED for longer range
        .pref_tx_phy = BT_GAP_LE_PHY_1M,
    };
    err = bt_conn_le_phy_update(conn, &preferred_phy);
    if (err) {
        printk("bt_conn_le_phy_update() returned %d\n", err);
    }
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason) {
    struct bt_conn_info info;
    bt_conn_get_info(conn, &info);
    if (info.role == BT_CONN_ROLE_PERIPHERAL) {
        if (conn == bond_conn) {
            printk("<-<-<-<-<-<-< Bond Conn Disconnected, reason 0x%02x %s\n", reason, bt_hci_err_to_str(reason));
            iso_per_state = dash_iso_ready;
        } else {
            printk("->->->->->-> Peripheral Disconnected, reason 0x%02x %s\n", reason, bt_hci_err_to_str(reason));
            set_ble_connection_inactive(conn);
        }
        adv_start();
    }
}

static void on_recycled() {
    printk("BLE connection RECYCLED\n");
    if (per_disconnect_req_starrt_adv) {
        printk("BLE recycled start advertising\n");
        per_disconnect_req_starrt_adv = false;
        adv_start();
    }
}

static void on_security_changed(struct bt_conn *conn, bt_security_t level, enum bt_security_err err) {
    struct bt_conn_info info;
    bt_conn_get_info(conn, &info);
    if (info.role == BT_CONN_ROLE_PERIPHERAL) {
        char addr[BT_ADDR_LE_STR_LEN];
        bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));

        if (!err) {
            printk("Peripheral Security changed: %s level %u\n", addr, level);
            if (bond_conn){
                bt_conn_unref(bond_conn);
            }
            bond_conn = bt_conn_ref(conn);
        } else {
            printk("Peripheral Security failed: %s level %u err %d %s\n", addr, level, err, bt_security_err_to_str(err));
        }
    }
}

void on_le_param_updated(struct bt_conn *conn, uint16_t interval, uint16_t latency, uint16_t timeout) {
    ARG_UNUSED(conn);
    int connection_interval = interval*5/4;    // in ms
    uint16_t supervision_timeout = timeout*10; // in ms
    printk("Connection parameters updated: interval %d ms, latency %d intervals, timeout %d ms\n", connection_interval, latency, supervision_timeout);
}

void on_le_phy_updated(struct bt_conn *conn, struct bt_conn_le_phy_info *param) {
    ARG_UNUSED(conn);
    if (param->tx_phy == BT_CONN_LE_TX_POWER_PHY_1M) {
        printk("PHY updated. New PHY: 1M\n");
    }
    else if (param->tx_phy == BT_CONN_LE_TX_POWER_PHY_2M) {
        printk("PHY updated. New PHY: 2M\n");
    }
    else if (param->tx_phy == BT_CONN_LE_TX_POWER_PHY_CODED_S8) {
        printk("PHY updated. New PHY: Long Range\n");
    }
}

void on_le_data_len_updated(struct bt_conn *conn, struct bt_conn_le_data_len_info *info) {
    ARG_UNUSED(conn);
    uint16_t tx_len     = info->tx_max_len;
    uint16_t tx_time    = info->tx_max_time;
    uint16_t rx_len     = info->rx_max_len;
    uint16_t rx_time    = info->rx_max_time;
    printk("Data length updated. Length: %d,%d bytes, time: %d,%d us\n", tx_len, rx_len, tx_time, rx_time);
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
    .connected            = on_connected,
    .disconnected         = on_disconnected,
    .recycled             = on_recycled,
    .le_param_updated     = on_le_param_updated,
    .le_phy_updated   	  = on_le_phy_updated,
    .le_data_len_updated  = on_le_data_len_updated,
    .security_changed     = on_security_changed,
};

// -------------- SECURITY ------------------
static void count_bond_cb(const struct bt_bond_info *info, void *user_data) {
    ARG_UNUSED(info);
    int *count = user_data;
    (*count)++;
}

int bond_count() {
    int count = 0;
    bt_foreach_bond(BT_ID_DEFAULT, count_bond_cb, &count);
    return count;
}

static enum bt_security_err auth_pairing_accept(struct bt_conn *conn, const struct bt_conn_pairing_feat *const feat) {
    struct bt_conn_info info;
    bt_conn_get_info(conn, &info);
    if (info.role == BT_CONN_ROLE_CENTRAL) {
        printk("Central Pairing request received\n");
    } else {
        printk("Peripheral Pairing request received\n");
    }
    printk("I/O cap: %d, auth_req: %d\n", feat->io_capability, feat->auth_req); // capability should be 3 = BT_IO_NO_INPUT_OUTPUT

    if (bond_count() == 0) {
        return BT_SECURITY_ERR_SUCCESS; // Accept immediately
    } else {
        printk("Bonding not accepted - already bonded\n");
        return BT_SECURITY_ERR_UNSPECIFIED; // Already bonded
    }
}

static void auth_cancel(struct bt_conn *conn) {
    char addr[BT_ADDR_LE_STR_LEN];
    bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
    printk("Pairing cancelled by peer: %s\n", addr);

    // Optional: Clear any bond for this device since pairing was cancelled
    bt_unpair(BT_ID_DEFAULT, bt_conn_get_dst(conn));
}

static struct bt_conn_auth_cb conn_auth_cb = {
    .pairing_accept = auth_pairing_accept,
    .pairing_confirm = NULL,
    .cancel = auth_cancel,
    .passkey_display = NULL,
    .passkey_confirm = NULL,
    .oob_data_request = NULL
};

static void pairing_complete(struct bt_conn *conn, bool bonded) {
    char addr[BT_ADDR_LE_STR_LEN];

    bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
    printk("Pairing completed: %s, bonded: %d\n", addr, bonded);

    if (bonded) {
        printk("Device should be stored in bond database\n");
        // Force settings save
        settings_save();
    } else {
        printk("WARNING: Device paired but NOT bonded!\n");
    }
}

static void pairing_failed(struct bt_conn *conn, enum bt_security_err reason) {
    char addr[BT_ADDR_LE_STR_LEN];

    bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
    printk("Pairing failed conn: %s, reason %d %s\n", addr, reason, bt_security_err_to_str(reason));
}

static struct bt_conn_auth_info_cb conn_auth_info_cb = {
    .pairing_complete = pairing_complete,
    .pairing_failed = pairing_failed
};


int ble_send_message(uint16_t handle, const char *message, uint16_t ble_message_len){
    int err = ble_tx_msg(handle, message, ble_message_len);
    return err;
}


int ble_send_message_all(const char *message, uint16_t ble_message_len){
    int err = 0;
    for (int i = 0; i < max_ble_clients; i++) {
        err = ble_tx_msg(ble_clients[i].connection_handle, message, ble_message_len);
        if (err){
            printk("BLE message not queued to send: %d\n", err);
        }
    }
    return err;
}

int ble_notify_message(uint16_t handle, const char *message, uint16_t len) {

    /* Wait for any previous notification to complete */
    struct ble_client_holder *bleClient = get_connection(handle);
    /* Check if we have a valid client connection */
    if (bleClient == NULL || bleClient->conn == NULL ) {
        return -EINVAL;
    }

    struct bt_conn_info info;
	int err = bt_conn_get_info(bleClient->conn, &info);
	if (!err) {
		if (info.state != BT_CONN_STATE_CONNECTED) {
            printk("BLE not connected\n");//???
            return -ENOTCONN; // Not connected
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
        printk("Too many dropped messages on this connection");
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
    struct bt_gatt_notify_params params = {
        .uuid = NULL,
        .attr = &dashio_svc.attrs[2],
        .data = message,
        .len = len,
        .func = notify_complete_cb,
        .user_data = bleClient
    };

    err = bt_gatt_notify_cb(bleClient->conn, &params);
    if (err) {
        atomic_set(&bleClient->notify_pending, 0);
        k_sem_give(&bleClient->notify_sem);
        return err;
    }

    bleClient->send_error_ctr = 0;
    return 0;
}

void ble_client_begin(const char *id) {
    strncpy(adv_id, id, sizeof(adv_id));
    adv_start();
}

void ble_set_peripheral_power(uint8_t _adv_power, uint8_t _conn_power) {
    adv_power = _adv_power;
    conn_power = _conn_power;
}

static void mtu_exchange_func(struct bt_conn *conn, uint8_t att_err, struct bt_gatt_exchange_params *params) {
    ARG_UNUSED(params);
    printk("MTU exchange %s\n", att_err == 0 ? "successful" : "failed");
    if (!att_err) {
        uint16_t payload_mtu = bt_gatt_get_mtu(conn);
        printk(". New MTU: %d bytes\n", payload_mtu);

        uint16_t handle;
        int err = bt_hci_get_conn_handle(conn, &handle);
        if (!err && !setConnectionActive(handle, conn)) {
            printk("Peripheral No connections left %d\n", handle);
            bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
        }
    }
}

static void on_connected(struct bt_conn *conn, uint8_t err) {
    struct bt_conn_info info;
    bt_conn_get_info(conn, &info);
    if (info.role == BT_CONN_ROLE_PERIPHERAL) {
        if (err) {
            printk("Connection failed, err 0x%02x %s\n", err, bt_hci_err_to_str(err));
        } else {
            uint16_t handle;
            bt_hci_get_conn_handle(conn, &handle);

            bt_security_t level = bt_conn_get_security(conn);
            printk("Peripheral Connected, handle: %d, security level: %d\n", handle, level);

            if (!update_mtu(conn)) {
                err = bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
            } else {
                //k_sleep(K_MSEC(200));  // Delay added to avoid link layer collisions.
                update_data_length(conn);
                //k_sleep(K_MSEC(200));  // Delay added to avoid link layer collisions.
                update_phy(conn);
                //k_sleep(K_MSEC(200));  // Delay added to avoid link layer collisions.
                printk("Requesting connection power: %d db\n", handle);
                set_tx_power(BT_HCI_VS_LL_HANDLE_TYPE_CONN, handle, conn_power);
                //adv_start();
            }
        }
        adv_start();
    }
}

bool ble_client_init(uint8_t max_num_clients, char *dash_type) {
    ARG_UNUSED(dash_type);
    max_ble_clients = max_num_clients;
    initialise_client_holders();

    k_work_init(&adv_work, adv_start_handler);

    int ret = dashio_rx_message_init(&ble_parser);
    if (ret < 0) {
        printk("Failed to initialize BLE parser: %d", ret);
        return false;
    }

    int err = bt_conn_auth_cb_register(&conn_auth_cb);
    if (err) {
        printk("Failed to register authorization callbacks: %d\n", err);
        return false;
    }

    err = bt_conn_auth_info_cb_register(&conn_auth_info_cb);
    if (err) {
        printk("Failed to register authorization info callbacks: %d\n", err);
        return false;
    }

    printk("Bluetooth Peripheral init successful\n");

    ble_task_tid = k_thread_create(
        &ble_task_thread_data,
        ble_task_stack_area,
        K_THREAD_STACK_SIZEOF(ble_task_stack_area),
        ble_thread_function,
        NULL,
        NULL,
        NULL,
        BLE_MANAGER_PRIORITY,
        0,
        K_NO_WAIT
    );

    return true;
}

int send_message_chunk(uint16_t handle, const char *chunk, uint16_t chunk_len) {
    // ... chunking logic ...
    int err;
    int retry_count = 0;
    const int max_retries = 5;
    do {
        err = ble_notify_message(handle, chunk, chunk_len);

        if (err == -EAGAIN) {
            retry_count++;
            if (retry_count < max_retries) {
                printk("BLE buffers full, retry %d/%d\n",
                        retry_count, max_retries);
                // Exponential backoff
                k_msleep(100 * retry_count);
            } else {
                printk("Failed to send chunk after %d retries\n", max_retries);
                return err;
            }
        } else if (err) {
            printk("Failed to send BLE, err: %d\n", err);
            return err;
        }
    } while (err == -EAGAIN && retry_count < max_retries);
    return 0;
}


int ble_send_chunky_message(uint16_t handle, const char* message, uint16_t message_length) {
    if (message == NULL || message_length == 0) {
        return -EINVAL;
    }

    struct ble_client_holder *connectionHolder = get_connection(handle);
    if (connectionHolder == NULL || connectionHolder->conn == NULL) {
        return -ENOTCONN;
    }

    uint16_t maxMessageLength = bt_gatt_get_mtu(connectionHolder->conn);
    if (maxMessageLength <= 3) {
        printk("MTU too small: %d", maxMessageLength);
        return -EINVAL;
    }

    maxMessageLength -= 3;
    int ret;
    if (message_length <= maxMessageLength) {
        // Single message
        ret =  send_message_chunk(handle, message, message_length);
        if (ret != 0) {
            printk("Failed to send BLE err: %d\n", ret);
            return ret;
        }
        //printk("--> BLE Sent Length: %d bytes\n", message_length);
        printk("--> BLE Sent: %s\n", message);
        return 0;
    } else {
        // Multiple chunks - send directly from original buffer
        int start = 0;
        int chunk_num = 0;

        while (start < message_length) {
            int chunk_size = (message_length - start > maxMessageLength) ?
                           maxMessageLength : (message_length - start);

            ret = send_message_chunk(handle, message + start, chunk_size);
            if (ret != 0) {
                printk("Failed to send BLE chunk num: %d, err: %d", chunk_num, ret);
                return ret;
            }

            start += chunk_size;
            chunk_num++;
        }
    }

    printk("--> BLE Sent Length: %d bytes\n", message_length);
    return 0;
}

/* BLE outbound message subscriber */
static void ble_outbound_subscriber(const struct zbus_channel *chan)
{
    dashio_tx_message_t *tx_msg;
    int ret;

    /* Get the message from the channel */
    ret = zbus_chan_read(chan, &tx_msg, K_MSEC(100));
    if (ret != 0) {
        printk("zbus read failed");
        return;
    }

    /* Check if this message is for BLE connections using target_mask */
    uint32_t ble_mask = DASHIO_BLE_PERIPHERAL_BIT | DASHIO_ALL_CONN_BIT;
    if (!(tx_msg->target_mask & ble_mask)) {
        printk("mask read failed");
        return; /* Not for BLE */
    }

    /* Get the BLE connection handle */
    uint16_t ble_handle = tx_msg->dashio_to_connection.connection_id.ble_connection_handle;

    /* Send the message via BLE (no locking needed for reading) */
    ret = ble_send_chunky_message(ble_handle, tx_msg->message, tx_msg->message_length);

    /* Signal completion for the appropriate connection type(s) */
    if (tx_msg->target_mask & DASHIO_BLE_PERIPHERAL_BIT) {
        dashio_send_complete(DASHIO_BLE_PERIPHERAL_CONN);
    }
}


/* BLE thread function - subscribes to ZBUS and processes outbound messages */
void ble_thread_function(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    int ret;
    const struct zbus_channel *chan;

    /* Enable the subscriber for the outbound channel */
    // ret = zbus_obs_set_enable(&ble_outbound_sub, true);
    // if (ret != 0) {
    //     printk("BLE: Failed to enable subscriber: %d\n", ret);
    //     return;
    // }

    /* Main loop - wait for outbound messages */
    while (1) {
        /* Wait for outbound messages from connection manager */
        ret = zbus_sub_wait(&ble_outbound_sub, &chan, K_FOREVER);
        if (ret == 0) {
            printk("ZBUS ble_outbound_sub rx\n");
            ble_outbound_subscriber(chan);
        }
    }
}
