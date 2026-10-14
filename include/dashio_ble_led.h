/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_BLE_LED_H
#define DASHIO_BLE_LED_H

#include <zephyr/sys/util.h>

/*
 * BLE status LED, on the board's devicetree "ble-led" alias (CONFIG_DASHIO_BLE_LED): on while a
 * client is connected, and flicked the other way for each message sent or received. The calls do
 * nothing on boards without a ble-led.
 */

#if IS_ENABLED(CONFIG_DASHIO_BLE_LED)

void dashio_ble_led_connected(void);
void dashio_ble_led_disconnected(void);
void dashio_ble_led_traffic(void);

#else

static inline void dashio_ble_led_connected(void)
{
}

static inline void dashio_ble_led_disconnected(void)
{
}

static inline void dashio_ble_led_traffic(void)
{
}

#endif

#endif /* DASHIO_BLE_LED_H */
