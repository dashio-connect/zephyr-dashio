/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The Device view's table: the device's health, for looking after it remotely. Uptime, firmware
 * version, sensor, IP address, WiFi signal and the Dash server connection.
 */

#include <stdio.h>
#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#ifdef CONFIG_WIFI
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/wifi_mgmt.h>
#endif
#include <dashio.h>
#include "greenhouse.h"

static dashio_table_control_t table;
static int row_uptime, row_firmware, row_sensor, row_ip, row_wifi, row_server;

void system_table_init(void)
{
	dashio_table_init(&table, "SYSTEM", 1);
	row_uptime = dashio_table_add_row(&table, "Uptime", NULL);
	row_firmware = dashio_table_add_row(&table, "Firmware", NULL);
	row_sensor = dashio_table_add_row(&table, "Sensor", NULL);
	row_ip = dashio_table_add_row(&table, "IP address", NULL);
	row_wifi = dashio_table_add_row(&table, "WiFi signal", NULL);
	row_server = dashio_table_add_row(&table, "Dash server", NULL);

	dashio_table_add_data(&table, row_firmware, 0, APP_VERSION_STRING);
	dashio_table_add_data(&table, row_sensor, 0, io_sensor_name());
}

static void update_network(void)
{
	char text[NET_IPV4_ADDR_LEN] = "-";
	struct net_if *iface = net_if_get_default();
	struct in_addr *addr = NULL;

	if (iface != NULL && dashio_network_up()) {
		addr = net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED);
	}
	if (addr != NULL) {
		net_addr_ntop(AF_INET, addr, text, sizeof(text));
	}
	dashio_table_add_data(&table, row_ip, 0, text);

#ifdef CONFIG_WIFI
	struct net_if *wifi = net_if_get_first_wifi();
	struct wifi_iface_status status = {0};

	if (wifi != NULL &&
	    net_mgmt(NET_REQUEST_WIFI_IFACE_STATUS, wifi, &status, sizeof(status)) == 0 &&
	    status.state >= WIFI_STATE_ASSOCIATED) {
		char rssi[16];

		/* As text: the app shows a number with a decimal place */
		snprintf(rssi, sizeof(rssi), "%d dBm", status.rssi);
		dashio_table_add_data(&table, row_wifi, 0, rssi);
	} else {
		dashio_table_add_data(&table, row_wifi, 0, "-");
	}
#else
	dashio_table_add_data(&table, row_wifi, 0, "-");
#endif
}

void system_table_send(void)
{
	char text[DASHIO_TABLE_MAX_ITEM_LEN];
	uint32_t minutes = (uint32_t)(k_uptime_get() / 60000);

	snprintf(text, sizeof(text), "%ud %02u:%02u", minutes / (24 * 60), minutes / 60 % 24,
		 minutes % 60);
	dashio_table_add_data(&table, row_uptime, 0, text);
	update_network();
	bool server = dashio_connected(DASHIO_MQTT_CONN) || dashio_connected(DASHIO_LTE_CONN);

	dashio_table_add_data(&table, row_server, 0, server ? "Connected" : "Not connected");
	dashio_send_table(&table);
}
