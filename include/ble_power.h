/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef BLEPOWER_H
#define BLEPOWER_H

#pragma once

#include <dashio_ble_defines.h>
#include <zephyr/bluetooth/hci_vs.h>
#include <zephyr/sys/byteorder.h>

#ifdef __cplusplus
extern "C" {
#endif

int check_ipc_radio_alive(void);
void read_conn_rssi(uint16_t handle, int8_t *rssi);
void set_tx_power(uint8_t handle_type, uint16_t handle, int8_t tx_pwr_lvl);
void get_tx_power(uint8_t handle_type, uint16_t handle, int8_t *tx_pwr_lvl);

#ifdef __cplusplus
}
#endif

#endif
