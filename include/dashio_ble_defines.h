/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_BLE_DEFINES_H
#define DASHIO_BLE_DEFINES_H

#pragma once

#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/iso.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/printk.h>
#include <stdlib.h>
#include <zephyr/bluetooth/hci_types.h>
#include <zephyr/logging/log.h>
#include <zephyr/bluetooth/hci.h>

#define DEVICE_NAME_PREFIX     "DashIO_"
#define DEVICE_NAME_PREFIX_LEN (sizeof(DEVICE_NAME_PREFIX) - 1)

#define BT_DASH_SERVICE_UUID_VAL                                                                   \
	BT_UUID_128_ENCODE(0x4fafc201, 0x1fb5, 0x459e, 0x8fcc, 0xc5c9c331914b)
/* beb5483e-36e1-4688-b7f5-ea07361b26a8, as the other DashIO libraries, e.g. arduino-dashioESP */
#define BT_DASH_CHAR_UUID_VAL                                                                      \
	BT_UUID_128_ENCODE(0xbeb5483e, 0x36e1, 0x4688, 0xb7f5, 0xea07361b26a8)

#define BT_DASH_SERVICE_UUID BT_UUID_DECLARE_128(BT_DASH_SERVICE_UUID_VAL)
#define BT_DASH_CHAR_UUID    BT_UUID_DECLARE_128(BT_DASH_CHAR_UUID_VAL)

#endif // DASHIO_BLE_DEFINES_H
