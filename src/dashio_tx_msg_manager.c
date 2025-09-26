#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <string.h>
#include <dashio_internals.h>
#include <zephyr/zbus/zbus.h>

/* Configuration */
#if !IS_ENABLED(CONFIG_DASHIO_BLE) && !IS_ENABLED(CONFIG_DASHIO_TCP) && !IS_ENABLED(CONFIG_DASHIO_MQTT)
#error "At least one DashIO transport (BLE, TCP, or MQTT) must be enabled"
#endif

#ifndef CONFIG_DASHIO_MAX_NUMBER_CONTROLS
    #define CONFIG_DASHIO_MAX_NUMBER_CONTROLS 30
#endif

#ifndef CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH
    #define CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH 1024
#endif

#define DASHIO_MSG_SIZE_SMALL  100   // Most common

#define DASHIO_SMALL_POOL_SIZE  22
#define DASHIO_LONG_POOL_SIZE 11

#define WHO_INDEX 0
#define CONNECT_INDEX 1
#define CONFIG_INDEX 2
#define DASH_REPLY 3

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_NAME)
    #define USE_DASH_REPLY
#endif
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_CLOCK)
    #define USE_DASH_REPLY
#endif
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_WIFI)
    #define USE_DASH_REPLY
#endif
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
    #define USE_DASH_REPLY
#endif

// First config file
#ifdef CONFIG_DASHIO_CFG_FILE_COLUMN_1
    bool has_cfg_1 = true;
    #if __has_include("config_1.c64")
        const char config_1[] =
        #include "config_1.c64"
        "\n"; // Append newline
    #else
        #pragma message("Warning: config_1.c64 not found")
        const char config_1[] = "";
    #endif
#else
    const char config_1[] = "";
    bool has_cfg_1 = false;
#endif

// Second config file
#ifdef CONFIG_DASHIO_CFG_FILE_COLUMN_2
    bool has_cfg_2 = true;
    #if __has_include("config_2.c64")
        const char config_2[] =
        #include "config_2.c64"
        "\n"; // Append newline
    #else
        #pragma message("Warning: Config file 2 not found")
        const char config_2[] = "";
    #endif
#else
    const char config_2[] = "";
    bool has_cfg_2 = false;
#endif

// Third config file
#ifdef CONFIG_DASHIO_CFG_FILE_COLUMN_3
    bool has_cfg_3 = true;
    #if __has_include("config_3.c64")
        const char config_3[] =
        #include "config_3.c64"
        "\n"; // Append newline
    #else
        #pragma message("Warning: Config file 3 not found")
        const char config_3[] = "";
    #endif
#else
    const char config_3[] = "";
    bool has_cfg_3 = false;
#endif

extern dashio_device_t dashio_device; // Declaration from dashio_connection_manager

// Message structure pool (fixed size)
static int status_count = 0;
static int total_count = 0;

/* Message Array and management */
static dashio_tx_message_t message_pool[CONFIG_DASHIO_MAX_NUMBER_CONTROLS + 3]; // Add two for WHO, CFG, and CONNECT messages
static dashio_tx_message_t* status_messages[CONFIG_DASHIO_MAX_NUMBER_CONTROLS]; // Pointers to status messages

// Tiered message buffer pools
K_MEM_SLAB_DEFINE(small_msg_pool, DASHIO_MSG_SIZE_SMALL, DASHIO_SMALL_POOL_SIZE, 4);
K_MEM_SLAB_DEFINE(long_msg_pool, CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, DASHIO_LONG_POOL_SIZE, 4);

// Pool configuration
static const struct {
    struct k_mem_slab *slab;
    size_t size;
    const char *name;
} msg_pools[MSG_POOL_COUNT] = {
    [MSG_POOL_SMALL]  = { &small_msg_pool,  DASHIO_MSG_SIZE_SMALL,  "small" },
    [MSG_POOL_LONG] = { &long_msg_pool, CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, "long" }
};

static struct k_mutex pool_lock;
static uint32_t next_message_id = 1;

/* Connection status tracking */
static atomic_t connection_busy_mask = ATOMIC_INIT(0);

/* zbus channel for outbound messages */
// TODO: ifdef the observers
// ZBUS_CHAN_DEFINE(
//     dashio_outbound_chan,
//     dashio_tx_message_t*,
//     NULL,
//     NULL,
//     ZBUS_OBSERVERS(
//         ble_outbound_sub,
//         tcp_outbound_sub
//     ),
//     ZBUS_MSG_INIT(0)
// );

/* Conditionally add each observer */
#if IS_ENABLED(CONFIG_DASHIO_BLE)
#define DASHIO_OBSERVERS_BLE ble_outbound_sub,
#else
#define DASHIO_OBSERVERS_BLE
#endif

#if IS_ENABLED(CONFIG_DASHIO_TCP)
#define DASHIO_OBSERVERS_TCP tcp_outbound_sub,
#else
#define DASHIO_OBSERVERS_TCP
#endif

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
#define DASHIO_OBSERVERS_MQTT mqtt_outbound_sub,
#else
#define DASHIO_OBSERVERS_MQTT
#endif

#if IS_ENABLED(CONFIG_DASHIO_SERIAL)
#define DASHIO_OBSERVERS_SERIAL serial_outbound_sub,
#else
#define DASHIO_OBSERVERS_SERIAL
#endif

#if IS_ENABLED(CONFIG_DASHIO_QUEUE)
#define DASHIO_OBSERVERS_QUEUE queue_outbound_sub,
#else
#define DASHIO_OBSERVERS_QUEUE
#endif

/* Combine all enabled observers - remove the trailing comma with a dummy entry */
#define DASHIO_ALL_OBSERVERS \
    DASHIO_OBSERVERS_BLE \
    DASHIO_OBSERVERS_TCP \
    DASHIO_OBSERVERS_MQTT \
    DASHIO_OBSERVERS_SERIAL \
    DASHIO_OBSERVERS_QUEUE \
    /* Dummy entry to handle trailing comma */ \
    NULL

/* Helper macro to clean up trailing commas */
#define REMOVE_TRAILING_COMMA(...) __VA_ARGS__

#define DASHIO_CLEAN_OBSERVERS REMOVE_TRAILING_COMMA( \
    DASHIO_OBSERVERS_BLE \
    DASHIO_OBSERVERS_TCP \
    DASHIO_OBSERVERS_MQTT \
    DASHIO_OBSERVERS_SERIAL \
    DASHIO_OBSERVERS_QUEUE \
)

/* zbus channel for outbound messages with conditional observers */
ZBUS_CHAN_DEFINE(
    dashio_outbound_chan,
    dashio_tx_message_t*,
    NULL,
    NULL,
    ZBUS_OBSERVERS(DASHIO_CLEAN_OBSERVERS),
    ZBUS_MSG_INIT(0)
);


// Determine which pool tier to use based on message length
static msg_pool_tier_t get_pool_tier(size_t length) {
    if (length <= DASHIO_MSG_SIZE_SMALL) return MSG_POOL_SMALL;
    if (length <= CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH) return MSG_POOL_LONG;
    return MSG_POOL_COUNT; // Invalid
}

// Allocate message buffer from appropriate tier
static char* alloc_message_buffer(size_t length, msg_pool_tier_t *tier) {
    *tier = get_pool_tier(length);
    if (*tier >= MSG_POOL_COUNT) {
        return NULL;
    }

    char *buffer;
    if (k_mem_slab_alloc(msg_pools[*tier].slab, (void**)&buffer, K_NO_WAIT) == 0) {
        return buffer;
    }

    // Try next larger tier if current is full
    for (int t = *tier + 1; t < MSG_POOL_COUNT; t++) {
        if (k_mem_slab_alloc(msg_pools[t].slab, (void**)&buffer, K_NO_WAIT) == 0) {
            *tier = t;
            return buffer;
        }
    }
    return NULL;
}

// Free message buffer back to appropriate tier
static void free_message_buffer(char *buffer, msg_pool_tier_t tier) {
    if (tier < MSG_POOL_COUNT && buffer) {
        k_mem_slab_free(msg_pools[tier].slab, buffer);
    }
}

/* Initialize the message system */
int dashio_message_system_init(const dashio_device_t *dashio_device, const char *device_name)
{
    k_mutex_init(&pool_lock);
    char _device_name[25];
    int ret = dashio_load_device_name(_device_name, 25);
    if (ret <= 0){
        ret = dashio_save_device_name(device_name, strlen(device_name));
        if (!ret){
            return ret;
        }
        snprintk(_device_name, 25, "%s", device_name);
    }

    /* load the configs*/
    if (has_cfg_1){
        save_config1_if_changed(config_1);
    }
    if (has_cfg_2){
        save_config2_if_changed(config_2);
    }
    if (has_cfg_3){
        save_config3_if_changed(config_3);
    }

    /* Initialize message pool */
    for (int i = 0; i < CONFIG_DASHIO_MAX_NUMBER_CONTROLS; i++) {
        k_mutex_init(&message_pool[i].lock);
        message_pool[i].control_type_id_hash = 0;
        message_pool[i].target_mask = 0;
        message_pool[i].message_length = 0;
        switch(i){
            case WHO_INDEX: // WHO
                message_pool[i].message = alloc_message_buffer(DASHIO_MSG_SIZE_SMALL, &message_pool[i].message_pool);
                message_pool[i].message_length = make_who_msg(dashio_device->device_id, dashio_device->device_type, _device_name, dashio_device->config_revision_str, message_pool[i].message, DASHIO_MSG_SIZE_SMALL);
                message_pool[i].control_type_id_hash = (uint64_t)DASHIO_CONTROL_WHO << 56;
                total_count++;
                break;
            case CONNECT_INDEX: // CONNECT
                message_pool[i].message = alloc_message_buffer(DASHIO_MSG_SIZE_SMALL, &message_pool[i].message_pool);
                message_pool[i].message_length = make_connect_msg(dashio_device->device_id, message_pool[i].message, DASHIO_MSG_SIZE_SMALL);
                message_pool[i].control_type_id_hash = (uint64_t)DASHIO_CONTROL_CONNECT << 56;
                total_count++;
                break;
            case CONFIG_INDEX: // Only need one buffer for sending all the configs.
                message_pool[i].message = alloc_message_buffer(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, &message_pool[i].message_pool);
                message_pool[i].control_type_id_hash = (uint64_t)DASHIO_CONTROL_CONFIG64 << 56;
                total_count++;
            break;
#ifdef USE_DASH_REPLY
            case DASH_REPLY:
                message_pool[i].message = alloc_message_buffer(DASHIO_MSG_SIZE_SMALL, &message_pool[i].message_pool);
                message_pool[i].control_type_id_hash = (uint64_t)DASHIO_CONTROL_DEVICE_NAME << 56;
                total_count++;
            break;
#endif
        }
    }
    return 0;
}

/* Wait for all connections to be free*/
int wait_for_all_connections_free(k_timeout_t timeout)
{
    uint32_t busy_connections;
    int64_t end_time = k_uptime_get() + k_ticks_to_ms_floor32(timeout.ticks);

    do {
        busy_connections = atomic_get(&connection_busy_mask);
        if (busy_connections == 0) {
            return 0; /* All connections are free */
        }

        k_sleep(K_MSEC(1)); /* Small delay to avoid busy waiting */

    } while (K_TIMEOUT_EQ(timeout, K_FOREVER) || k_uptime_get() < end_time);
    printk("all: %d\n", busy_connections);
    return -ETIMEDOUT;
}

/* Wait for connections to be free */
int wait_for_connections_free(const dashio_tx_message_t *tx_msg, k_timeout_t timeout)
{
    uint32_t target_mask  = (1 << tx_msg->dashio_to_connection.connection);
    uint32_t busy_connections;
    int64_t end_time = k_uptime_get() + k_ticks_to_ms_floor32(timeout.ticks);

    do {
        busy_connections = atomic_get(&connection_busy_mask) & target_mask;
        if (busy_connections == 0) {
            return 0; /* All target connections are free */
        }

        k_sleep(K_MSEC(1)); /* Small delay to avoid busy waiting */

    } while (K_TIMEOUT_EQ(timeout, K_FOREVER) || k_uptime_get() < end_time);
    printk("connection: %d\n", busy_connections);
    return -ETIMEDOUT;
}

/* Wait for connections to be free */
int sequence_wait_for_connections_free(const dashio_tx_message_t *tx_msg, k_timeout_t timeout)
{
    uint32_t target_mask  = (1 << tx_msg->dashio_to_connection.connection);
    uint32_t busy_connections;
    int64_t end_time = k_uptime_get() + k_ticks_to_ms_floor32(timeout.ticks);

    do {
        busy_connections = atomic_get(&connection_busy_mask) & (target_mask | DASHIO_SEQUENCE_BIT);
        if (busy_connections == DASHIO_SEQUENCE_BIT) {
            return 0; /* All target connections are free */
        }
        k_sleep(K_MSEC(1)); /* Small delay to avoid busy waiting */

    } while (K_TIMEOUT_EQ(timeout, K_FOREVER) || k_uptime_get() < end_time);
    printk("Sequence: %d\n", busy_connections);
    return -ETIMEDOUT;
}

/* Mark connections as busy */
static void mark_connections_busy(uint32_t target_mask)
{
    atomic_or(&connection_busy_mask, target_mask);
}

/* Mark connections as free */
void dashio_mark_connections_free(uint32_t target_mask)
{
    atomic_and(&connection_busy_mask, ~target_mask);
}

/* Core send function */
int send_message_internal(dashio_tx_message_t *tx_msg)
{
    int err = 0;
    /* Wait for target connections to be free */
    if (tx_msg->dashio_to_connection.connection == DASHIO_ALL_CONN){
        err = wait_for_all_connections_free(K_MSEC(500));
    } else {
        err = wait_for_connections_free(tx_msg, K_MSEC(500));
    }
    if (err) {
        printk("send message wait for connection timeout\n");
        // Mark them as free as they should have cleared after 1/2 sec
        connection_busy_mask = ATOMIC_INIT(0);
        return err;
    }

    /* Mark target connections as busy */
    mark_connections_busy(tx_msg->target_mask);

    /* Publish to zbus */
    err = zbus_chan_pub(&dashio_outbound_chan, &tx_msg, K_MSEC(10));
    if (err) {
        printk("send message zbus err: %d\n", err);
        dashio_mark_connections_free(tx_msg->target_mask);
        return err;
    }
    return 0;
}

/* Signal that a connection has completed sending */
void dashio_send_complete(dashio_connection_type conn_type)
{
    /* Mark this connection type as free */
    uint32_t conn_mask = (1 << conn_type);
    dashio_mark_connections_free(conn_mask);
}

/* Lock a message for reading (connections should call this) */
int lock_message_for_write(dashio_tx_message_t *msg, k_timeout_t timeout)
{
    if (!msg) return -EINVAL;

    return k_mutex_lock(&msg->lock, timeout);
}

/* Unlock a message after reading */
void unlock_message_after_read(dashio_tx_message_t *msg)
{
    if (msg) {
        k_mutex_unlock(&msg->lock);
    }
}

void dashio_send_who(const dashio_connection_t *dashio_to_connection){
    if (dashio_to_connection == NULL){
        return;
    }
    message_pool[WHO_INDEX].target_mask = (1 << dashio_to_connection->connection);
    dashio_conn_copy(dashio_to_connection, &message_pool[WHO_INDEX].dashio_to_connection);
    send_message_internal(&message_pool[WHO_INDEX]);
}

void dashio_send_connect(const dashio_connection_t *dashio_to_connection){
    if (dashio_to_connection == NULL){
        return;
    }
    message_pool[CONNECT_INDEX].target_mask = (1 << dashio_to_connection->connection);
    dashio_conn_copy(dashio_to_connection, &message_pool[CONNECT_INDEX].dashio_to_connection);
    send_message_internal(&message_pool[CONNECT_INDEX]);
}

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_NAME)
void dashio_set_device_name(const dashio_connection_t *dashio_to_connection, const char *device_name){
    printk("Changing name to %s\n", device_name);
    int err = dashio_save_device_name(device_name, strlen(device_name));
    if (err){
        return;
    }
    /* Wait for target connections to be free */
    err = wait_for_all_connections_free(K_MSEC(500));
    if (err) {
        return;
    }
    message_pool[WHO_INDEX].message_length = make_who_msg(dashio_device.device_id, dashio_device.device_type, device_name, dashio_device.config_revision_str, message_pool[WHO_INDEX].message, DASHIO_MSG_SIZE_SMALL);
    // Start a send sequence
    message_pool[DASH_REPLY].target_mask = DASHIO_ALL_CONN_BIT;
    message_pool[DASH_REPLY].message_length = make_name_msg(dashio_device.device_id, device_name, message_pool[DASH_REPLY].message, DASHIO_MSG_SIZE_SMALL);
    dashio_conn_all_init(&message_pool[DASH_REPLY].dashio_to_connection);
    send_message_internal(&message_pool[DASH_REPLY]);
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_WIFI)
int dashio_set_wifi(const dashio_connection_t *dashio_to_connection, const char *wifi_ssid,  const char *wifi_password){
    printk("Setting Wifi\n");
    int err = dashio_store_wifi_credentials(wifi_ssid, wifi_password);
    if (err){
        printk("Wifi store failed: %d\n", err);
        return err;
    }
    /* Wait for target connections to be free */
    err = wait_for_connections_free(dashio_to_connection, K_MSEC(500));
    if (err) {
        return err;
    }
    // Start a send sequence
    message_pool[DASH_REPLY].target_mask = (1 << dashio_to_connection->connection);
    message_pool[DASH_REPLY].message_length = make_wifi_msg(dashio_device.device_id, message_pool[DASH_REPLY].message, DASHIO_MSG_SIZE_SMALL);
    dashio_conn_copy(dashio_to_connection, &message_pool[DASH_REPLY].dashio_to_connection);
    send_message_internal(&message_pool[DASH_REPLY]);
    return 0;
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
void dashio_set_dash_login(const dashio_connection_t *dashio_to_connection, const char *username, const char *password){
    printk("Setting Dash Login\n");
    int err = dashio_store_dash_credentials(username, password);
    if (err){
        printk("Dass login store failed: %d\n", err);
        return;
    }
    /* Wait for target connections to be free */
    err = wait_for_connections_free(dashio_to_connection, K_MSEC(500));
    if (err) {
        return;
    }
    // Start a send sequence
    message_pool[DASH_REPLY].target_mask = (1 << dashio_to_connection->connection);
    message_pool[DASH_REPLY].message_length = make_dashio_msg(dashio_device.device_id, message_pool[DASH_REPLY].message, DASHIO_MSG_SIZE_SMALL);
    dashio_conn_copy(dashio_to_connection, &message_pool[CONNECT_INDEX].dashio_to_connection);
    send_message_internal(&message_pool[DASH_REPLY]);
}
#endif

void dashio_send_config(const dashio_connection_t *dashio_to_connection, const char* app_id, int config_number){
    if (dashio_to_connection == NULL){
        return;
    }
    /* Wait for target connections to be free */
    int ret = wait_for_connections_free(dashio_to_connection, K_MSEC(500));
    if (ret != 0) {
        printk("send message wait for connection timeout");
        return;
    }
    // Start a send sequence
    message_pool[CONFIG_INDEX].target_mask  = (1 << dashio_to_connection->connection);
    mark_connections_busy(DASHIO_SEQUENCE_BIT);
    message_pool[CONFIG_INDEX].message_length = make_cfg_msg_hdr(dashio_device.device_id, app_id, message_pool[CONFIG_INDEX].message, CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH);
    dashio_conn_copy(dashio_to_connection, &message_pool[CONFIG_INDEX].dashio_to_connection);
    send_message_internal(&message_pool[CONFIG_INDEX]);

    switch (config_number){
        case 1:
            if (has_cfg_1) {
                send_config_from_settings(1, &message_pool[CONFIG_INDEX]);
            } else if (has_cfg_2) {
                send_config_from_settings(2, &message_pool[CONFIG_INDEX]);
            } else if (has_cfg_3) {
                send_config_from_settings(3, &message_pool[CONFIG_INDEX]);
            }
            break;
        case 2:
            if (has_cfg_2){
                send_config_from_settings(2, &message_pool[CONFIG_INDEX]);
            } else if (has_cfg_1) {
                send_config_from_settings(1, &message_pool[CONFIG_INDEX]);
            } else if (has_cfg_3) {
                send_config_from_settings(3, &message_pool[CONFIG_INDEX]);
            }
            break;
        case 3:
            if (has_cfg_3){
                send_config_from_settings(3, &message_pool[CONFIG_INDEX]);
            } else if (has_cfg_2) {
                send_config_from_settings(2, &message_pool[CONFIG_INDEX]);
            } else if (has_cfg_1) {
                send_config_from_settings(1, &message_pool[CONFIG_INDEX]);
            }
            break;
        default:
            break;
    }
    // end of send sequence
    dashio_mark_connections_free(DASHIO_SEQUENCE_BIT);
}

void dashio_send_button_bool(const dashio_connection_t *dashio_to_connection, bool on_off){

}
