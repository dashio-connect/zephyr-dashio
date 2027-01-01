/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The device setup WHO sends ("ds"): what the device can do, a bit for each item, so the Dash app
 * offers the settings the firmware takes and the Dash server knows what it can start. Each bit
 * follows the option that builds the code answering it: nothing here is set by the application.
 */

#include <dashio_conn.h>
#include <dashio_internals.h>
#include <zephyr/sys/iterable_sections.h>
#include <zephyr/sys/util.h>

/* A bit's meaning never changes, and none is reused: a new item takes the next one */
enum dashio_setup_bit {
	SETUP_BLE = 0,
	SETUP_TCP = 1,
	SETUP_MQTT = 2, /* The Dash server, over WiFi or LTE */
	SETUP_WIFI = 3, /* The app can set the WiFi credentials... */
	SETUP_NAME = 4,
	SETUP_DASH = 5, /* ...and the Dash login */
	SETUP_RST = 6,
	SETUP_FRST = 7,
	SETUP_CLK = 8,
	SETUP_OTA = 9,
	SETUP_BBE = 10,
	SETUP_PLMN = 11,
	SETUP_APN = 12,
	/* 13: the LTE connection interval (CONI), which the library doesn't have */
	SETUP_GNSS = 14,
	SETUP_FLMD = 15,
	SETUP_UPD = 16, /* The Data Updater: the layout in chunks (DATA CFG GET) */
	SETUP_CRT = 17,
	SETUP_INS = 18,
	SETUP_SAF = 19,
	SETUP_TSK = 20,
	SETUP_BUS = 21, /* A secure bus's handler (DASHIO_BUS_HANDLER_DEFINE()) */
};

#define SETUP_IF(option, bit) (IS_ENABLED(option) ? BIT(bit) : 0U)

uint32_t dashio_device_setup(void)
{
	size_t bus_handlers;

	STRUCT_SECTION_COUNT(dashio_bus_handler, &bus_handlers);

	return BIT(SETUP_CLK) | BIT(SETUP_UPD) | /* Always built in */
	       SETUP_IF(CONFIG_DASHIO_BLE, SETUP_BLE) | SETUP_IF(CONFIG_DASHIO_TCP, SETUP_TCP) |
	       SETUP_IF(CONFIG_DASHIO_DASH_SERVER, SETUP_MQTT) |
	       SETUP_IF(CONFIG_DASHIO_APP_SET_WIFI, SETUP_WIFI) |
	       SETUP_IF(CONFIG_DASHIO_APP_SET_NAME, SETUP_NAME) |
	       SETUP_IF(CONFIG_DASHIO_APP_SET_DASH_LOGIN, SETUP_DASH) |
	       SETUP_IF(CONFIG_DASHIO_APP_RESET, SETUP_RST) |
	       SETUP_IF(CONFIG_DASHIO_APP_FACTORY_RESET, SETUP_FRST) |
	       SETUP_IF(CONFIG_DASHIO_DATA_OTA, SETUP_OTA) |
	       SETUP_IF(CONFIG_DASHIO_APP_SET_BLE_BUTTON, SETUP_BBE) |
	       SETUP_IF(CONFIG_DASHIO_APP_SET_LTE, SETUP_PLMN) |
	       SETUP_IF(CONFIG_DASHIO_APP_SET_LTE, SETUP_APN) |
	       SETUP_IF(CONFIG_DASHIO_APP_SET_GNSS, SETUP_GNSS) |
	       SETUP_IF(CONFIG_DASHIO_APP_SET_FLIGHT_MODE, SETUP_FLMD) |
	       SETUP_IF(CONFIG_DASHIO_CERT, SETUP_CRT) |
	       SETUP_IF(CONFIG_DASHIO_INSTALLATION, SETUP_INS) |
	       SETUP_IF(CONFIG_DASHIO_SAF, SETUP_SAF) | SETUP_IF(CONFIG_DASHIO_TASKS, SETUP_TSK) |
	       ((bus_handlers > 0) ? BIT(SETUP_BUS) : 0U);
}
