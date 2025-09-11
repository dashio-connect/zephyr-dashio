#ifndef BLEPERIPHERAL_H
#define BLEPERIPHERAL_H

#pragma once

#include "bleDash.h"
#include "blePeripheralISO.h"
#include "blePower.h"
#include <zephyr/sys/reboot.h>

#ifdef __cplusplus
extern "C" {
#endif

enum Dash_Monitor_State {
    MONITOR_OK,
    MONITOR_WRN,
    MONITOR_ERR,
};

struct BLEclientHolder {
    struct bt_conn *conn;
    uint16_t connectionHandle;
    uint8_t sendErrorCtr;
    struct k_sem notify_sem;
    atomic_t notify_pending;
};

/**
 * @brief Structure for ble messages
 */
struct ble_message {
    uint16_t handle;
    uint16_t ble_message_len;
    char ble_message[];
};

#define BLE_TX_QUEUE_SIZE 4
#define BLE_RX_QUEUE_SIZE 4

typedef void dashio_message_received_fn(uint16_t handle, const char *message, uint16_t length);
typedef void dashio_process_message_fn(void);
typedef void dash_monitor_message_fn(const char *message, enum Dash_Monitor_State state);

extern uint8_t maxBLEclients;
extern uint16_t maxBLEmessageSize;
extern struct BLEclientHolder *bleClients;
extern dash_monitor_message_fn *on_per_monitor_message;

#define BLE_MANAGER_STACK_SIZE 4096
#define BLE_MANAGER_PRIORITY 5

bool ble_client_init(dashio_message_received_fn *_on_dash_message_received, dashio_process_message_fn _on_dash_msg_process, const char *dashType);
void ble_set_peripheral_power(uint8_t _adv_power, uint8_t _conn_power);
void ble_client_begin(const char *id);
//int ble_notify_message(struct BLEclientHolder *bleClient, const char *message);
int ble_send_message(uint16_t handle, const char *message, uint16_t ble_message_len);
int ble_send_message_all(const char *message, uint16_t ble_message_len);
int ble_update_adv_data(const char *id);
int bond_count();
void disconnect_bond_conn();
void set_ble_connection_inactive(struct bt_conn *conn);
void ble_dashio_msg_trigger_fn(void);
bool has_connection(void);
bool per_is_bond_conn(struct bt_conn *conn);

#ifdef __cplusplus
}
#endif


#endif