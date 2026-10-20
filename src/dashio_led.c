/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Connection status LEDs, as DashIO's earlier embedded library's ble_led.c: each is on while its connection has a
 * client (BLE, TCP) or is up (MQTT), off otherwise, and flicked the other way for
 * CONFIG_DASHIO_LED_FLICK_MS on each message sent or received. A flick is followed by a gap as
 * long, so steady traffic shows as flashing rather than a solid inverted LED.
 */

#include <zephyr/drivers/gpio.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include <dashio_led.h>

LOG_MODULE_REGISTER(dashio_led, CONFIG_DASHIO_LOG_LEVEL);

/* Flick phases */
#define FLICK_IDLE 0
#define FLICK_ON   1 // The LED is inverted
#define FLICK_GAP  2 // Showing the connection state, before another flick can start

struct status_led {
	struct gpio_dt_spec gpio; // .port is NULL for an LED the board doesn't have
	atomic_t connections;
	atomic_t flick;
	struct k_work_delayable flick_work;
};

#define STATUS_LED(_alias) {.gpio = GPIO_DT_SPEC_GET(DT_ALIAS(_alias), gpios)}

static struct status_led leds[DASHIO_LED_COUNT] = {
#if IS_ENABLED(CONFIG_DASHIO_BLE_LED)
	[DASHIO_LED_BLE] = STATUS_LED(ble_led),
#endif
#if IS_ENABLED(CONFIG_DASHIO_TCP_LED)
	[DASHIO_LED_TCP] = STATUS_LED(tcp_led),
#endif
#if IS_ENABLED(CONFIG_DASHIO_MQTT_LED) && DT_NODE_EXISTS(DT_ALIAS(mqtt_led))
	[DASHIO_LED_MQTT] = STATUS_LED(mqtt_led),
#elif IS_ENABLED(CONFIG_DASHIO_MQTT_LED)
	[DASHIO_LED_MQTT] = STATUS_LED(dash_led), // Some boards call it dash-led
#endif
};

static struct status_led *get_led(enum dashio_led led)
{
	return (led < DASHIO_LED_COUNT && leds[led].gpio.port != NULL) ? &leds[led] : NULL;
}

static void show_connections(struct status_led *led)
{
	gpio_pin_set_dt(&led->gpio, atomic_get(&led->connections) > 0);
}

static void flick_work_handler(struct k_work *work)
{
	struct status_led *led =
		CONTAINER_OF(k_work_delayable_from_work(work), struct status_led, flick_work);

	if (atomic_get(&led->flick) == FLICK_ON) {
		atomic_set(&led->flick, FLICK_GAP);
		show_connections(led);
		k_work_schedule(&led->flick_work, K_MSEC(CONFIG_DASHIO_LED_FLICK_MS));
	} else {
		atomic_set(&led->flick, FLICK_IDLE);
	}
}

void dashio_led_connected(enum dashio_led id)
{
	struct status_led *led = get_led(id);

	if (led == NULL) {
		return;
	}
	atomic_inc(&led->connections);
	if (atomic_get(&led->flick) != FLICK_ON) {
		show_connections(led);
	}
}

void dashio_led_disconnected(enum dashio_led id)
{
	struct status_led *led = get_led(id);

	if (led == NULL) {
		return;
	}
	if (atomic_dec(&led->connections) <= 0) {
		atomic_set(&led->connections, 0); // Not expected: more disconnections than connections
	}
	if (atomic_get(&led->flick) != FLICK_ON) {
		show_connections(led);
	}
}

void dashio_led_traffic(enum dashio_led id)
{
	struct status_led *led = get_led(id);

	if (led != NULL && atomic_cas(&led->flick, FLICK_IDLE, FLICK_ON)) {
		gpio_pin_set_dt(&led->gpio, atomic_get(&led->connections) == 0);
		k_work_schedule(&led->flick_work, K_MSEC(CONFIG_DASHIO_LED_FLICK_MS));
	}
}

static int dashio_led_init(void)
{
	for (int i = 0; i < DASHIO_LED_COUNT; i++) {
		struct status_led *led = get_led(i);

		if (led == NULL) {
			continue;
		}
		k_work_init_delayable(&led->flick_work, flick_work_handler);
		if (!gpio_is_ready_dt(&led->gpio)) {
			LOG_ERR("Status LED %d GPIO not ready", i);
			led->gpio.port = NULL;
			continue;
		}
		gpio_pin_configure_dt(&led->gpio, GPIO_OUTPUT_INACTIVE);
	}
	return 0;
}

SYS_INIT(dashio_led_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
