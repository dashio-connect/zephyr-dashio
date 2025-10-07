#include <dashio_connection_manager.h>
#include <dashio_rx_msg_parser.h>
#include <zephyr/logging/log.h>
#include <zephyr/kernel.h>             // For k_malloc, k_free, k_strdup, etc.
#include <zephyr/sys/util.h>           // For __builtin_popcount, ARRAY_SIZE
#include <stdio.h>
#include <dashio.h>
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
        static bool mqtt_is_initialized = false;
    #endif
#endif



LOG_MODULE_REGISTER(dashio_connection_manager, CONFIG_DASHIO_LOG_LEVEL);

K_THREAD_STACK_DEFINE(dcm_stack_area, CONFIG_DASHIO_DCM_STACK_SIZE);

static dashio_rx_msg_t msg_pool[DCM_RX_QUEUE_SIZE];
static bool msg_pool_used[DCM_RX_QUEUE_SIZE] = {false};

// Mutex to protect the message pool allocation
K_MUTEX_DEFINE(msg_pool_mutex);

// Queue holds indices into the message pool, not the messages themselves
K_MSGQ_DEFINE(dcm_rx_queue, sizeof(int), DCM_RX_QUEUE_SIZE, 4);

static k_tid_t dcm_tid = 0;
struct k_thread dcm_thread_data;

static msg_handler_entry_t handler_table[DASHIO_MAX_TOTAL_MSG_HANDLERS];
static uint16_t handler_count = 0;

dashio_device_t dashio_device;

int dashio_register_handler(dashio_controls_t control_type, const char *control_id, dashio_handler_t handler) {
    if (handler_count >= DASHIO_MAX_TOTAL_MSG_HANDLERS) return -ENOMEM;

    uint64_t id_hash = fnv1a_hash(control_id, strlen(control_id));
    uint64_t key = make_combined_key(control_type, id_hash);

    // Find insertion position to keep array sorted
    int insert_pos = 0;
    while (insert_pos < handler_count && handler_table[insert_pos].combined_key < key) {
        insert_pos++;
    }

    // Shift elements to the right to make space
    for (int i = handler_count; i > insert_pos; i--) {
        handler_table[i] = handler_table[i - 1];
    }

    // Insert the new handler
    handler_table[insert_pos] = (msg_handler_entry_t){
        .combined_key = key,
        .handler = handler
    };

    handler_count++;
    return 0;
}

uint16_t find_msg_handler_id(dashio_controls_t control_type, uint64_t control_id_hash) {
    uint64_t key = make_combined_key(control_type, control_id_hash);
    uint16_t left = 0, right = handler_count - 1;

    while (left <= right) {
        uint16_t mid = left + (right - left) / 2;
        if (handler_table[mid].combined_key == key) {
            return mid;
        }

        if (handler_table[mid].combined_key < key) {
            left = mid + 1;
        } else {
            right = mid - 1;
        }
    }
    return 0xFFFF;  // Not found
}

// Free a message slot back to the pool
static void free_msg_slot(int slot_index) {
    if (slot_index < 0 || slot_index >= DCM_RX_QUEUE_SIZE) {
        return;
    }

    k_mutex_lock(&msg_pool_mutex, K_FOREVER);

    // Free any dynamic memory in the message
    dashio_rx_msg_free(&msg_pool[slot_index]);

    // Mark slot as available
    msg_pool_used[slot_index] = false;

    k_mutex_unlock(&msg_pool_mutex);
}

// Allocate a message slot from the pool
static int allocate_msg_slot(void) {
    k_mutex_lock(&msg_pool_mutex, K_FOREVER);

    for (int i = 0; i < DCM_RX_QUEUE_SIZE; i++) {
        if (!msg_pool_used[i]) {
            msg_pool_used[i] = true;
            k_mutex_unlock(&msg_pool_mutex);
            return i;
        }
    }

    k_mutex_unlock(&msg_pool_mutex);
    return -1; // No free slots
}

int send_rx_msg_to_dcm(const dashio_rx_msg_t *dashio_message) {
    // Allocate a slot from the message pool
    int slot_index = allocate_msg_slot();
    if (slot_index < 0) {
        return -ENOMEM; // No free slots available
    }

    // Initialize the message in the allocated slot
    dashio_rx_msg_init(&msg_pool[slot_index]);

    // Copy directly into the pool
    int copy_ret = dashio_rx_msg_copy(dashio_message, &msg_pool[slot_index]);
    if (copy_ret != 0) {
        free_msg_slot(slot_index);
        return copy_ret;
    }

    // Put only the index into the queue
    int ret = k_msgq_put(&dcm_rx_queue, &slot_index, K_MSEC(500));
    if (ret != 0) {
        // Send failed - free the slot
        free_msg_slot(slot_index);
    }
    return ret;
}

// Function to receive messages from the queue
int receive_rx_msg_from_dcm(dashio_rx_msg_t **msg, k_timeout_t timeout) {
    int slot_index;

    // Get the index from the queue
    int ret = k_msgq_get(&dcm_rx_queue, &slot_index, timeout);
    if (ret != 0) {
        return ret;
    }

    // Return pointer to the message in the pool
    *msg = &msg_pool[slot_index];
    return 0;
}

#if IS_ENABLED(CONFIG_DASHIO_BLE)
static void bt_ready(int err) {
    if (err) {
        LOG_ERR("Bluetooth init failed: %d\n", err);
        return;
    }

    LOG_DBG("Loading BT settings...\n");

    int ret = settings_load_subtree("bt");
    if (ret){
        LOG_ERR("Bluetooth settings failed (err %d)\n", ret);
    }

    uint8_t ble_power = 3; // nRF5430 power -40, -20, -16, -12, -8, -4, 0, +3 dBm (default is 0)
    ble_set_peripheral_power(ble_power, ble_power);

    ble_client_begin(dashio_device.device_type);

    LOG_INF("Bluetooth LE enabled\n");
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
int dashio_format_layout_revisions(char *buffer, size_t buffer_size) {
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
        len = snprintf(buffer, buffer_size, "%d", CONFIG_DASHIO_CFG_COLUMN_1_LAYOUT_REVISION);
#endif

        // Add c2 if defined, or empty field if c3 is defined
        if (c2_defined || c3_defined) {
            int remaining = buffer_size - len;
            int added;

            if (c2_defined) {
#ifdef CONFIG_DASHIO_CFG_COLUMN_2_LAYOUT_REVISION
                added = snprintf(buffer + len, remaining, ",%d", CONFIG_DASHIO_CFG_COLUMN_2_LAYOUT_REVISION);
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
                added = snprintf(buffer + len, remaining, ",%d", CONFIG_DASHIO_CFG_COLUMN_3_LAYOUT_REVISION);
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
                added = snprintf(buffer + len, remaining, ",%d", CONFIG_DASHIO_CFG_COLUMN_2_LAYOUT_REVISION);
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
                added = snprintf(buffer + len, remaining, ",%d", CONFIG_DASHIO_CFG_COLUMN_3_LAYOUT_REVISION);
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
bool dashio_init(const char *device_type, const char *device_name) {
    config_settings_init();

    // Add this for debugging - clears all settings
    //settings_delete("dashio_cfg");
    int err = get_hardware_device_id(dashio_device.device_id, DASHIO_DEVICE_ID_LEN);
    if (err){
        LOG_ERR("Unable to get hardware device ID");
        return err;
    }

    snprintk(dashio_device.device_type, DASHIO_DEVICE_TYPE_LEN, "%s", device_type);

    int ret = dashio_format_layout_revisions(dashio_device.config_revision_str, DASHIO_CFG_REV_LEN);
    if (!ret){
        snprintk(dashio_device.config_revision_str, DASHIO_CFG_REV_LEN, "%d", 0);
    }
    dashio_device.device_id_hash = fnv1a_hash(dashio_device.device_id, DASHIO_DEVICE_ID_LEN-1); //Don't include the null

    ret = dashio_load_device_name(dashio_device.device_name, DASHIO_DEVICE_NAME_LEN);
    if (ret <= 0){
        ret = dashio_save_device_name(device_name, strlen(device_name));
        if (!ret){
            return ret;
        }
        snprintk(dashio_device.device_name, DASHIO_DEVICE_NAME_LEN, "%s", device_name);
    }

    dashio_message_system_init();

    #if IS_ENABLED(CONFIG_DASHIO_BLE)
        if (!ble_client_init(CONFIG_DASHIO_BLE_MAX_CLIENTS)){
            LOG_ERR("Error BLE not started\n");
        }

        err = bt_enable(&bt_ready);

        if (err) {
            LOG_ERR("Bluetooth enable failed (err %d)", err);
            return 0;
        }
    #endif
    #if IS_ENABLED(CONFIG_DASHIO_NETWORKING)
        err = dashio_net_init(NULL);
        if (err){
            printk("Dashio net init err: %d\n", err);
        }

        #ifdef CONFIG_DASHIO_WIFI
            char ssid[256];
            char pwd_buff[256];
            err = dashio_load_wifi_credentials(ssid, 256, pwd_buff, 256);
            if (!err){
                err = dashio_wifi_connect(ssid, pwd_buff);
                if (err){
                    printk("wifi connect err: %d\n", err);
                }
            else{
                printk("wifi load creds err: %d\n", err);
            }
            }

        #endif
        #if IS_ENABLED(CONFIG_DASHIO_TCP)
            bool res = tcp_conn_init();
            if (!res){
                printk("TCP failed to start\n");
            }
        #endif
        // #if IS_ENABLED(CONFIG_DASHIO_MQTT)
        //     #if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
        //         char dash_username[256];
        //         char dash_password[256];
        //         err = dashio_load_dash_credentials(dash_username, 256, dash_password, 256);
        //         if (!err){
        //             err = mqtt_conn_init(dashio_device.device_id, dash_username, dash_password);
        //             if (err){
        //                 printk("mqtt connect err: %d\n", err);
        //             }
        //         } else {
        //             printk("dash load creds err: %d\n", err);
        //         }
        //     #else
        //         err = mqtt_conn_init(dashio_device.device_id, CONFIG_DASHIO_DASH_USERNAME, CONFIG_DASHIO_DASH_USERNAME);
        //         if (err) {
        //             printk("mqtt connect err: %d\n", err);
        //         }
        //     #endif
        // #endif
    #endif
    dcm_tid = k_thread_create(
        &dcm_thread_data,
        dcm_stack_area,
        K_THREAD_STACK_SIZEOF(dcm_stack_area),
        dcm_task_function,
        NULL,
        NULL,
        NULL,
        DCM_PRIORITY,
        0,
        K_NO_WAIT
    );
     k_thread_name_set(dcm_tid, "DashIO Connection Manager");
    return true;
}

void process_dashio_message(dashio_rx_msg_t *rx_message) {
    printk("DCM RX control type: %d\n", rx_message->control_type);
    if (rx_message->control_type == DASHIO_CONTROL_WHO){
        dashio_send_who(&rx_message->dashio_from_connection);
        return;
    }
    if (rx_message->device_id_hash != dashio_device.device_id_hash){
        // Filter out messages not for this device.
        return;
    }
    switch (rx_message->control_type) {
        case DASHIO_CONTROL_CONNECT:
            LOG_DBG("Rx: CONNECT");
            dashio_send_connect(&rx_message->dashio_from_connection);
            break;
        case DASHIO_CONTROL_CONFIG:
            LOG_DBG("Rx: CONFIG");
            dashio_send_config(&rx_message->dashio_from_connection, rx_message->control_data.cfg_request.req_id, rx_message->control_data.cfg_request.screen_width);
            break;
        case DASHIO_CONTROL_STATUS:
            // TODO: Status
            LOG_DBG("Rx: STATUS");
            break;
        case DASHIO_CONTROL_DEVICE_NAME:
            LOG_DBG("Rx: NAME");
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_NAME)
            dashio_set_device_name(&rx_message->dashio_from_connection, rx_message->control_data.text);
#endif
            break;
        case DASHIO_CONTROL_WIFI:
             LOG_DBG("Rx: WIFI");
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_WIFI)
            int err = dashio_set_wifi(&rx_message->dashio_from_connection, rx_message->control_data.credentials.credential, rx_message->control_data.credentials.password);
            if (!err){
                err = dashio_wifi_connect(rx_message->control_data.credentials.credential, rx_message->control_data.credentials.password);
                if (err){
                    printk("wifi connect err: %d\n", err);
                }
            }
#endif
            break;
        case DASHIO_CONTROL_DASHIO:
            LOG_DBG("Rx: DASHIO");
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
            dashio_set_dash_login(&rx_message->dashio_from_connection, rx_message->control_data.credentials.credential, rx_message->control_data.credentials.password);

#endif
            break;
        case DASHIO_EVENT_MQTT:
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
            printk("DASHIO MQTT EVENT: %d\n", rx_message->control_data.dashio_event);
                switch(rx_message->control_data.dashio_event){
                    case DASHIO_MQTT_EVT_CONNECTED:
                        printk("Sending announce\n");
                        dashio_send_mqtt_on_connect_message(&rx_message->dashio_from_connection, dashio_device.device_id);
                        break;
                    case DASHIO_MQTT_EVT_DISCONNECTED:
                        break;
                }
#endif
            break;
        case DASHIO_EVENT_BLE:
#if IS_ENABLED(CONFIG_DASHIO_BLE)
#endif
            break;
        case DASHIO_EVENT_NET:
#if IS_ENABLED(DASHIO_NETWORKING)
                switch(rx_message->control_data.dashio_event){
                    case DASHIO_NET_EVT_IPV4_DHCP_BOUND:
    #if IS_ENABLED(CONFIG_DASHIO_MQTT)
                        if (mqtt_is_initialized) {
                            printk("MQTT already connected, skipping initialization\n");
                            break;
                        }
        #if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
                        printk("Loading Dash credentials from PSA...\n");
                        int err = dashio_load_dash_credentials(dash_username, 32, dash_password, 32);
                        if (err) {
                            printk("Failed to load dash credentials: %d\n", err);
                            break;
                        }
                        bool result = mqtt_conn_init(dash_username, dash_password);
                        if (result) {
                            mqtt_is_initialized = true;
                        }
        #else
                        err = mqtt_conn_init(dashio_device.device_id, CONFIG_DASHIO_DASH_USERNAME, CONFIG_DASHIO_DASH_USERNAME);
                        if (err) {
                            printk("mqtt connect err: %d\n", err);
                        } else {
                            mqtt_is_initialized = true;
                        }
                    break;
        #endif
    #endif
                case DASHIO_NET_EVT_IPV4_ADDR_ADD:
                    break;
                }
#endif

            break;

        case DASHIO_EVENT_WIFI:
#if IS_ENABLED(DASHIO_WIFI)
#endif
            break;
        case DASHIO_CONTROL_LOG:
        case DASHIO_CONTROL_TIME_GRAPH:
        case DASHIO_CONTROL_MAP:
            LOG_DBG("Rx: DSM Request\n");
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
        // TODO: dsm request
#endif
            break;
        default:
            {
                uint16_t index = find_msg_handler_id(rx_message->control_type, rx_message->control_id_hash);
                if (index < DASHIO_MAX_TOTAL_MSG_HANDLERS){
                    handler_table[index].handler(rx_message);
                }
            }
            break;
    }
}

// Function to free the message after processing
void free_received_msg(dashio_rx_msg_t *msg) {
    // Calculate the slot index from the message pointer
    int slot_index = msg - msg_pool;
    free_msg_slot(slot_index);
}

void dcm_task_function(void *p1, void *p2, void *p3) {
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    dashio_rx_msg_t *rx_message;

    while (1) {
        while (receive_rx_msg_from_dcm(&rx_message, K_FOREVER) == 0) {
            process_dashio_message(rx_message);  /* Process the message */
            free_received_msg(rx_message);       /* Clean up */
        }
    }
    return;
}
