/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef BLEPERIPHERAL_H
#define BLEPERIPHERAL_H

#pragma once

#include <dashio_ble_defines.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_MANAGER_PRIORITY 5

/* Set up the client slots and start the BLE thread */
bool ble_client_init(void);

/* TX power in dBm for advertising and connections (a vendor command; not every controller has
 * it) */
void ble_set_peripheral_power(int8_t adv_dbm, int8_t conn_dbm);

/* Start advertising as DEVICE_NAME_PREFIX and id */
void ble_client_begin(const char *id);

/* Turn BLE on or off: off stops advertising and disconnects every phone */
int ble_set_enabled(bool enable);
bool ble_is_enabled(void);

/* The number of phones connected */
uint8_t get_num_connections(void);

#ifdef __cplusplus
}
#endif

#endif
