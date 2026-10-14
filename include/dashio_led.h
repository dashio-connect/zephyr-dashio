/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_LED_H
#define DASHIO_LED_H

#include <zephyr/sys/util.h>

/*
 * Connection status LEDs, on the board's devicetree "ble-led", "tcp-led" and "mqtt-led" aliases
 * (CONFIG_DASHIO_BLE_LED, CONFIG_DASHIO_TCP_LED, CONFIG_DASHIO_MQTT_LED): on while the connection
 * has a client or is up, and flicked the other way for each message sent or received. The calls do
 * nothing for an LED the board doesn't have.
 */

enum dashio_led {
	DASHIO_LED_BLE,
	DASHIO_LED_TCP,
	DASHIO_LED_MQTT,
	DASHIO_LED_COUNT
};

#if IS_ENABLED(CONFIG_DASHIO_LEDS)

/* A client connected, or the connection came up */
void dashio_led_connected(enum dashio_led led);

/* A client disconnected, or the connection went down */
void dashio_led_disconnected(enum dashio_led led);

/* A message was sent or received */
void dashio_led_traffic(enum dashio_led led);

#else

static inline void dashio_led_connected(enum dashio_led led)
{
	ARG_UNUSED(led);
}

static inline void dashio_led_disconnected(enum dashio_led led)
{
	ARG_UNUSED(led);
}

static inline void dashio_led_traffic(enum dashio_led led)
{
	ARG_UNUSED(led);
}

#endif

#endif /* DASHIO_LED_H */
