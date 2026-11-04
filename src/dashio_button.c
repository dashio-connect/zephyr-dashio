/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The board's ble-sw button (CONFIG_DASHIO_BUTTON), a gpio-keys node read through Zephyr's input
 * subsystem. With BLE Button Enable on (BBE, from the Dash app, or from the first boot with
 * CONFIG_DASHIO_BLE_BUTTON_DEFAULT_ON), BLE is off until a press turns
 * it on for CONFIG_DASHIO_BLE_BUTTON_TIMEOUT seconds, and for that long after the last phone
 * disconnects; a press while it's on turns it off. Holding the button for 10 s does a factory
 * reset (CONFIG_DASHIO_BUTTON_FACTORY_RESET).
 */

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/zbus/zbus.h>

#include <dashio.h>
#include <dashio_internals.h>
#if IS_ENABLED(CONFIG_DASHIO_BLE)
#include <dashio_ble_peripheral.h>
#endif

LOG_MODULE_REGISTER(dashio_button, CONFIG_DASHIO_LOG_LEVEL);

#define BLE_SW                DT_ALIAS(ble_sw)
#define BLE_SW_CODE           DT_PROP(BLE_SW, zephyr_code)
#define FACTORY_RESET_HOLD_MS 10000

#ifdef CONFIG_DASHIO_BLE_BUTTON_TIMEOUT
#define BLE_ON_TIME K_SECONDS(CONFIG_DASHIO_BLE_BUTTON_TIMEOUT)
#else
#define BLE_ON_TIME K_NO_WAIT
#endif

static int64_t pressed_at; // k_uptime_get() at the press, 0 while released

/* BLE Button Enable: BLE only runs after a press */
static bool ble_button_mode(void)
{
	return IS_ENABLED(CONFIG_DASHIO_BLE) && dashio_prov_ble_button();
}

static bool ble_on(void)
{
#if IS_ENABLED(CONFIG_DASHIO_BLE)
	return ble_is_enabled();
#else
	return false;
#endif
}

/* The time is up: BLE goes off, unless a phone is still connected (its disconnect restarts it) */
static void ble_time_up(struct k_work *work)
{
	ARG_UNUSED(work);
	if (!ble_button_mode() || dashio_connected(DASHIO_BLE_PERIPHERAL_CONN)) {
		return;
	}
	LOG_INF("BLE off (BLE Button Enable)");
	(void)dashio_ble_enable(false);
}

static K_WORK_DELAYABLE_DEFINE(ble_time_up_work, ble_time_up);

static void short_press(struct k_work *work)
{
	ARG_UNUSED(work);
	if (IS_ENABLED(CONFIG_DASHIO_FLIGHT_MODE_RADIOS_OFF) && dashio_flight_mode()) {
		LOG_INF("Flight mode off: button");
		(void)dashio_set_flight_mode(false);
		if (ble_button_mode()) { // BLE on for a while, to connect
			(void)dashio_ble_enable(true);
			(void)dashio_work_reschedule(&ble_time_up_work, BLE_ON_TIME);
		}
		return;
	}
	if (!ble_button_mode()) {
		return;
	}
	if (ble_on()) {
		(void)k_work_cancel_delayable(&ble_time_up_work);
		LOG_INF("BLE off: button");
		(void)dashio_ble_enable(false);
	} else {
		LOG_INF("BLE on: button");
		(void)dashio_ble_enable(true);
		(void)dashio_work_reschedule(&ble_time_up_work, BLE_ON_TIME);
	}
}

static K_WORK_DEFINE(short_press_work, short_press);

static void held(struct k_work *work)
{
	ARG_UNUSED(work);
	LOG_WRN("Button held: factory reset");
	(void)dashio_factory_reset();
}

static K_WORK_DELAYABLE_DEFINE(held_work, held);

static void button_input(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);
	if (evt->type != INPUT_EV_KEY || evt->code != BLE_SW_CODE) {
		return;
	}
	if (evt->value) {
		pressed_at = k_uptime_get();
		if (IS_ENABLED(CONFIG_DASHIO_BUTTON_FACTORY_RESET)) {
			(void)dashio_work_reschedule(&held_work, K_MSEC(FACTORY_RESET_HOLD_MS));
		}
		return;
	}
	if (pressed_at == 0) {
		return;
	}
	bool was_held = k_uptime_get() - pressed_at >= FACTORY_RESET_HOLD_MS;

	pressed_at = 0;
	(void)k_work_cancel_delayable(&held_work);
	if (!was_held) {
		dashio_work_submit(&short_press_work);
	}
}

INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_PARENT(BLE_SW)), button_input, NULL);

/* A phone disconnecting starts the time again; BBE turned on or off in the app applies now */
static void app_event(const struct zbus_channel *chan)
{
	const struct dashio_app_event_msg *evt = zbus_chan_const_msg(chan);

	if (evt->event == DASHIO_APP_EVT_BLE_DISCONNECTED && ble_button_mode() && ble_on()) {
		(void)dashio_work_reschedule(&ble_time_up_work, BLE_ON_TIME);
	} else if (evt->event == DASHIO_APP_EVT_PROV_SET && evt->value == DASHIO_PROV_BLE_BUTTON) {
		if (ble_button_mode()) {
			/* Probably over BLE: off once the time is up after disconnecting */
			(void)dashio_work_reschedule(&ble_time_up_work, BLE_ON_TIME);
		} else {
			(void)k_work_cancel_delayable(&ble_time_up_work);
			(void)dashio_ble_enable(true);
		}
	}
}

ZBUS_LISTENER_DEFINE(dashio_button_listener, app_event);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, dashio_button_listener, 0);

void dashio_button_init(void)
{
	if (ble_button_mode()) {
		LOG_INF("BLE off until the button is pressed (BLE Button Enable)");
		(void)dashio_ble_enable(false);
	}
}
