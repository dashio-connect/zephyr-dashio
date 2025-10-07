#ifndef DASHIO_H
#define DASHIO_H

#pragma once
#define LIBDASHIO_VERSION "1.0"
#include <stdbool.h>
#include <dashio_controls.h>

#include <time.h>
#include <zephyr/posix/sys/time.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DASHIO_TCP_CONN,
    DASHIO_BLE_PERIPHERAL_CONN,
    DASHIO_BLE_CENTRAL_CONN,
    DASHIO_MQTT_CONN,
    DASHIO_SERIAL_CONN,
    DASHIO_QUEUE_CONN,
    DASHIO_ALL_CONN
} dashio_connection_type;

typedef enum {
    DASHIO_MQTT_NONE,
    DASHIO_MQTT_DATA,
    DASHIO_MQTT_ALARM,
    DASHIO_MQTT_ANNOUNCE
} dashio_dash_msg_type;

typedef enum {
    DASHIO_MQTT_EVT_CONNECTED,
    DASHIO_MQTT_EVT_DISCONNECTED,
    DASHIO_MQTT_EVT_MESSAGE_RECEIVED,
    DASHIO_MQTT_EVT_PUBLISH_ACK,
    DASHIO_MQTT_EVT_TLS_ERROR,
    DASHIO_MQTT_EVT_ERROR,
    DASHIO_WIFI_EVT_CONNECTED,
    DASHIO_WIFI_EVT_DISCONNECTED,
    DASHIO_BLE_EVT_ADVERTISING_START,
    DASHIO_BLE_EVT_ADVERTISING_STOP,
    DASHIO_TCP_EVT_MDNS_START,
    DASHIO_TCP_EVT_MDNS_STOP,
    DASHIO_NET_EVT_IPV4_ADDR_ADD,
    DASHIO_NET_EVT_IPV4_DHCP_BOUND
} dashio_event_type;


typedef struct {
    dashio_connection_type connection;
    union {
        uint16_t ble_connection_handle;      // BLE connections
        int tcp_socket_fd;                   // TCP connections
        dashio_dash_msg_type dash_msg_type;  // DASH MQTT connections
        uint8_t serial_port;                 // serial connections
        uint32_t generic_id;                 // Generic fallback
    } connection_id;
} dashio_connection_t;

typedef struct {
    char *req_id;
    time_t from_time;
} dashio_dsm_request_msg_t;

typedef struct {
    char *req_id;
    uint8_t screen_width;
} dashio_cfg_request_msg_t;

typedef struct {
    char *credential;
    char *password;
    char *country_code; // only used for wifi
} dashio_credentials_t;

typedef struct {
    uint64_t device_id_hash;              // Device_id hash
    uint64_t control_id_hash;             // control_id hash
    dashio_controls_t control_type;
    dashio_connection_t dashio_from_connection;
    union{
        dashio_dsm_request_msg_t dsm_request; // LOG, TGRPH, MAP, CLK
        dashio_cfg_request_msg_t cfg_request; // CFG
        dashio_credentials_t credentials;     // DASHIO, WIFI
        dashio_event_type dashio_event;         // MQTT, WIFI, NET, BLE EVENTs
        float rx_float_value;                 // KNOB, SLDR
        char *text;                           // TEXT, CLR, NAME
        int rx_int_value;                     // SLCTR
    } control_data;
} dashio_rx_msg_t;

// message handler function definition
typedef void (*dashio_handler_t)(const dashio_rx_msg_t *msg);


/**
 * @brief Initialize the DashIO system with device configuration
 *
 * Initializes the DashIO framework by setting up the device configuration,
 * obtaining hardware device ID, initializing messaging system, and starting
 * communication threads.
 *
 * @param device_type String specifying the type of device (max DASHIO_DEVICE_TYPE_LEN chars)
 * @param device_name String specifying the device name for identification
 *
 * @return true on successful initialization, false on failure
 */
bool dashio_init(const char *device_type, const char *device_name);

int dashio_register_handler(dashio_controls_t control_type, const char *control_id, dashio_handler_t handler);

// TODO: Move these back to internals
int dashio_save_username(const char *new_addr, const size_t new_addr_len);
ssize_t dashio_load_username(char *addr, size_t addr_len);
int dashio_save_password(const char *new_addr, const size_t new_addr_len);
ssize_t dashio_load_password(char *addr, size_t addr_len);
int dashio_save_device_name(const char *new_name, const size_t new_name_len);
ssize_t dashio_load_device_name(char *name, size_t name_len);
int dashio_save_device_type(const char *new_device_type, const size_t new_device_type_len);
ssize_t dashio_load_device_type(char *device_type, size_t device_type_len);


#ifdef __cplusplus
}
#endif

#endif /* DASHIO_H */
