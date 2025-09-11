#ifndef BLEPERIPHERAL_H
#define BLEPERIPHERAL_H

#pragma once

#include <dashio_ble_defines.h>
#include <ble_power.h>
#include <zephyr/sys/reboot.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ble_client_holder {
    struct bt_conn *conn;
    uint16_t connection_handle;
    uint8_t send_error_ctr;
    struct k_sem notify_sem;
    atomic_t notify_pending;
};

extern struct ble_client_holder *ble_clients;

#define BLE_MANAGER_STACK_SIZE 4096
#define BLE_MANAGER_PRIORITY 5

bool ble_client_init(uint8_t max_num_clients, char *dash_type);

void ble_set_peripheral_power(uint8_t _adv_power, uint8_t _conn_power);

void ble_client_begin(const char *id);

int ble_update_adv_data(const char *id);

void set_ble_connection_inactive(struct bt_conn *conn);

bool has_connection(void);

#ifdef __cplusplus
}
#endif


#endif