/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef BLEPERIPHERAL_H
#define BLEPERIPHERAL_H

#pragma once

#include <dashio_ble_defines.h>
#include <ble_power.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_MANAGER_PRIORITY 5

bool ble_client_init(uint8_t max_num_clients);

void ble_set_peripheral_power(uint8_t _adv_power, uint8_t _conn_power);

void ble_client_begin(const char *id);

/* Turn BLE on or off: off stops advertising and disconnects every phone */
int ble_set_enabled(bool enable);
bool ble_is_enabled(void);

/* The number of phones connected */
uint8_t get_num_connections(void);

int ble_update_adv_data(const char *id);

void set_ble_connection_inactive(struct bt_conn *conn);

bool has_connection(void);

#ifdef __cplusplus
}
#endif

#endif
