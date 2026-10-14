/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * BLE status LED, as DashIO's earlier embedded library's ble_led.c: on while a client is connected, off
 * otherwise, and flicked the other way for CONFIG_DASHIO_BLE_LED_FLICK_MS on each message sent
 * or received. A flick is followed by a gap as long, so steady traffic shows as flashing rather
 * than a solid inverted LED.
 */

#include <zephyr/drivers/gpio.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include <dashio_ble_led.h>

LOG_MODULE_REGISTER(dashio_ble_led, CONFIG_DASHIO_BLE_LOG_LEVEL);

static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(ble_led), gpios);

static atomic_t connections;

/* Flick phases */
#define FLICK_IDLE 0
#define FLICK_ON   1 // The LED is inverted
#define FLICK_GAP  2 // Showing the connection state, before another flick can start
static atomic_t flick = ATOMIC_INIT(FLICK_IDLE);

static void show_connections(void)
{
	gpio_pin_set_dt(&led, atomic_get(&connections) > 0);
}

static void flick_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(flick_work, flick_work_handler);

static void flick_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	if (atomic_get(&flick) == FLICK_ON) {
		atomic_set(&flick, FLICK_GAP);
		show_connections();
		k_work_schedule(&flick_work, K_MSEC(CONFIG_DASHIO_BLE_LED_FLICK_MS));
	} else {
		atomic_set(&flick, FLICK_IDLE);
	}
}

void dashio_ble_led_connected(void)
{
	atomic_inc(&connections);
	if (atomic_get(&flick) != FLICK_ON) {
		show_connections();
	}
}

void dashio_ble_led_disconnected(void)
{
	if (atomic_dec(&connections) <= 0) {
		atomic_set(&connections, 0); // Not expected: more disconnections than connections
	}
	if (atomic_get(&flick) != FLICK_ON) {
		show_connections();
	}
}

void dashio_ble_led_traffic(void)
{
	if (atomic_cas(&flick, FLICK_IDLE, FLICK_ON)) {
		gpio_pin_set_dt(&led, atomic_get(&connections) == 0);
		k_work_schedule(&flick_work, K_MSEC(CONFIG_DASHIO_BLE_LED_FLICK_MS));
	}
}

static int dashio_ble_led_init(void)
{
	if (!gpio_is_ready_dt(&led)) {
		LOG_ERR("ble-led GPIO not ready");
		return -ENODEV;
	}
	return gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);
}

SYS_INIT(dashio_ble_led_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
