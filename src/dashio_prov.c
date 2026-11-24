/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The settings the Dash app changes in its provisioning menu, beyond the name and logins: BLE
 * Button Enable (BBE), LTE PLMN and APN, GNSS and flight mode (FLMD). Each is offered by the
 * layout's deviceSetup and turned on in Kconfig (CONFIG_DASHIO_APP_SET_*). The app sends
 * "\t<id>\tPROV\t<setting>\t<value>[\t<value2>]\n"; the device saves it, replies
 * "\t<id>\tPROV\t<setting>\n" and publishes DASHIO_APP_EVT_PROV_SET. When the app opens the menu
 * ("\t<id>\tPROV\n") the device sends each setting's value.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include <dashio.h>
#include <dashio_internals.h>

LOG_MODULE_REGISTER(dashio_prov, CONFIG_DASHIO_LOG_LEVEL);

#define BBE_KEY           "dashio_cfg/prov/bbe"
#define PLMN_KEY          "dashio_cfg/prov/plmn"
#define APN_KEY           "dashio_cfg/prov/apn"
#define GNSS_MODE_KEY     "dashio_cfg/prov/gnss_mode"
#define GNSS_INTERVAL_KEY "dashio_cfg/prov/gnss_interval"
#define FLMD_KEY          "dashio_cfg/prov/flmd"

#define PLMN_SIZE 8  // MCC and MNC: 5 or 6 digits
#define APN_SIZE  64 // Long enough for the APNs in use; 3GPP allows 100

extern dashio_device_t dashio_device;

struct prov_settings {
	bool ble_button;
	char plmn[PLMN_SIZE];
	char apn[APN_SIZE];
	enum dashio_gnss_mode gnss_mode;
	uint32_t gnss_interval_s;
	bool flight_mode;
};

static K_MUTEX_DEFINE(prov_lock);
static struct prov_settings prov = {
	.ble_button = IS_ENABLED(CONFIG_DASHIO_BLE_BUTTON_DEFAULT_ON),
};

static const char *const gnss_modes[] = {
	[DASHIO_GNSS_OFF] = "OFF",
	[DASHIO_GNSS_ONE_SHOT] = "ONE",
	[DASHIO_GNSS_CONTINUOUS] = "CONT",
};

/*
 * Flight mode with CONFIG_DASHIO_FLIGHT_MODE_RADIOS_OFF: WiFi (and so MQTT and TCP), LTE and BLE
 * off. Off again, they're back on (the Dash server over whichever of WiFi and LTE was enabled),
 * except BLE with BLE Button Enable on: the button turns it on.
 */
static void wifi_off(struct k_work *work)
{
	ARG_UNUSED(work);
	if (dashio_flight_mode()) {
		(void)dashio_wifi_enable(false);
	}
}

/* WiFi goes off a little after MQTT, which says OFFLINE and disconnects cleanly first */
static K_WORK_DELAYABLE_DEFINE(wifi_off_work, wifi_off);
#define MQTT_SIGN_OFF_TIME K_SECONDS(2)

static bool radios_off; // Flight mode has turned them off

static void apply_flight_mode(bool on)
{
	if (!IS_ENABLED(CONFIG_DASHIO_FLIGHT_MODE_RADIOS_OFF) || on == radios_off) {
		return; // Only on a change: turning on what's on would drop its connection
	}
	radios_off = on;
	LOG_INF("Flight mode %s: radios %s", on ? "on" : "off", on ? "off" : "on");
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
	dashio_server_suspend(on);
#endif
	(void)dashio_tcp_enable(!on);
	if (on || !dashio_prov_ble_button()) {
		(void)dashio_ble_enable(!on);
	}
	if (on) {
		(void)dashio_work_reschedule(&wifi_off_work, MQTT_SIGN_OFF_TIME);
	} else {
		(void)k_work_cancel_delayable(&wifi_off_work);
		(void)dashio_wifi_enable(true);
	}
}

static void flight_mode_changed(struct k_work *work)
{
	ARG_UNUSED(work);
	apply_flight_mode(dashio_flight_mode());
}

/* After the reply to the app has gone, as it may go over a radio this turns off */
static K_WORK_DELAYABLE_DEFINE(flight_mode_work, flight_mode_changed);
#define FLIGHT_MODE_REPLY_TIME K_SECONDS(1)

/* The stored settings, during dashio_init()'s settings_load(): one read of the store for all */
static int prov_settings_set(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	const char *next;
	int err = 0;

	k_mutex_lock(&prov_lock, K_FOREVER);
	if (IS_ENABLED(CONFIG_DASHIO_APP_SET_BLE_BUTTON) && settings_name_steq(key, "bbe", &next) &&
	    next == NULL) {
		err = dashio_settings_read_value(len, read_cb, cb_arg, &prov.ble_button,
						 sizeof(prov.ble_button));
	} else if (IS_ENABLED(CONFIG_DASHIO_APP_SET_LTE) && settings_name_steq(key, "plmn", &next) &&
		   next == NULL) {
		err = dashio_settings_read_string(len, read_cb, cb_arg, prov.plmn, sizeof(prov.plmn));
	} else if (IS_ENABLED(CONFIG_DASHIO_APP_SET_LTE) && settings_name_steq(key, "apn", &next) &&
		   next == NULL) {
		err = dashio_settings_read_string(len, read_cb, cb_arg, prov.apn, sizeof(prov.apn));
	} else if (IS_ENABLED(CONFIG_DASHIO_APP_SET_GNSS) &&
		   settings_name_steq(key, "gnss_mode", &next) && next == NULL) {
		err = dashio_settings_read_value(len, read_cb, cb_arg, &prov.gnss_mode,
						 sizeof(prov.gnss_mode));
	} else if (IS_ENABLED(CONFIG_DASHIO_APP_SET_GNSS) &&
		   settings_name_steq(key, "gnss_interval", &next) && next == NULL) {
		err = dashio_settings_read_value(len, read_cb, cb_arg, &prov.gnss_interval_s,
						 sizeof(prov.gnss_interval_s));
	} else if (IS_ENABLED(CONFIG_DASHIO_APP_SET_FLIGHT_MODE) &&
		   settings_name_steq(key, "flmd", &next) && next == NULL) {
		err = dashio_settings_read_value(len, read_cb, cb_arg, &prov.flight_mode,
						 sizeof(prov.flight_mode));
	}
	k_mutex_unlock(&prov_lock);
	return err;
}

SETTINGS_STATIC_HANDLER_DEFINE(dashio_prov, "dashio_cfg/prov", NULL, prov_settings_set, NULL,
			       NULL);

/* After settings_load(), which read the settings in */
void dashio_prov_load(void)
{
	k_mutex_lock(&prov_lock, K_FOREVER);
	if (prov.gnss_mode >= ARRAY_SIZE(gnss_modes)) {
		prov.gnss_mode = DASHIO_GNSS_OFF;
	}
	k_mutex_unlock(&prov_lock);
	if (IS_ENABLED(CONFIG_DASHIO_FLIGHT_MODE_RADIOS_OFF) && dashio_flight_mode()) {
		/* Before the connections start, so none does: nothing to sign off from */
		LOG_INF("Flight mode on: radios off");
		radios_off = true;
		(void)dashio_wifi_enable(false);
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
		dashio_server_suspend(true);
#endif
		(void)dashio_tcp_enable(false);
		(void)dashio_ble_enable(false);
	}
}

static int parse_on_off(const char *value, bool *on)
{
	if (strcmp(value, "ON") == 0) {
		*on = true;
	} else if (strcmp(value, "OFF") == 0) {
		*on = false;
	} else {
		return -EINVAL;
	}
	return 0;
}

static int set_on_off(bool *setting, const char *key, const char *value)
{
	bool on;
	int err = parse_on_off(value, &on);

	if (err == 0) {
		*setting = on;
		err = settings_save_one(key, setting, sizeof(*setting));
	}
	return err;
}

static int set_string(char *setting, size_t size, const char *key, const char *value)
{
	size_t len = strlen(value);

	if (len >= size) {
		return -EINVAL;
	}
	memcpy(setting, value, len + 1);
	return settings_save_one(key, setting, len);
}

static int set_gnss(const char *mode, const char *interval)
{
	char *end;
	unsigned long seconds;
	size_t m;

	if (interval == NULL) {
		return -EINVAL;
	}
	for (m = 0; m < ARRAY_SIZE(gnss_modes); m++) {
		if (strcmp(mode, gnss_modes[m]) == 0) {
			break;
		}
	}
	errno = 0;
	seconds = strtoul(interval, &end, 10);
	if (m == ARRAY_SIZE(gnss_modes) || end == interval || *end != '\0' || errno != 0 ||
	    seconds > UINT32_MAX) {
		return -EINVAL;
	}
	prov.gnss_mode = (enum dashio_gnss_mode)m;
	prov.gnss_interval_s = (uint32_t)seconds;
	int err = settings_save_one(GNSS_MODE_KEY, &prov.gnss_mode, sizeof(prov.gnss_mode));

	if (err == 0) {
		err = settings_save_one(GNSS_INTERVAL_KEY, &prov.gnss_interval_s,
					sizeof(prov.gnss_interval_s));
	}
	return err;
}

/* Apply a setting from the app. Returns which, or a negative error. */
static int set_setting(const dashio_prov_msg_t *p)
{
	const char *value = (p->value != NULL) ? p->value : "";
	int err = -ENOTSUP;
	int setting = -ENOTSUP;

	k_mutex_lock(&prov_lock, K_FOREVER);
	if (IS_ENABLED(CONFIG_DASHIO_APP_SET_BLE_BUTTON) && strcmp(p->setting, "BBE") == 0) {
		setting = DASHIO_PROV_BLE_BUTTON;
		err = set_on_off(&prov.ble_button, BBE_KEY, value);
	} else if (IS_ENABLED(CONFIG_DASHIO_APP_SET_LTE) && strcmp(p->setting, "PLMN") == 0) {
		setting = DASHIO_PROV_LTE_PLMN;
		err = set_string(prov.plmn, sizeof(prov.plmn), PLMN_KEY, value);
	} else if (IS_ENABLED(CONFIG_DASHIO_APP_SET_LTE) && strcmp(p->setting, "APN") == 0) {
		setting = DASHIO_PROV_LTE_APN;
		err = set_string(prov.apn, sizeof(prov.apn), APN_KEY, value);
	} else if (IS_ENABLED(CONFIG_DASHIO_APP_SET_GNSS) && strcmp(p->setting, "GNSS") == 0) {
		setting = DASHIO_PROV_GNSS;
		err = set_gnss(value, p->value2);
	} else if (IS_ENABLED(CONFIG_DASHIO_APP_SET_FLIGHT_MODE) &&
		   strcmp(p->setting, "FLMD") == 0) {
		setting = DASHIO_PROV_FLIGHT_MODE;
		err = set_on_off(&prov.flight_mode, FLMD_KEY, value);
	}
	k_mutex_unlock(&prov_lock);
	return (err == 0) ? setting : err;
}

static void send_prov(const dashio_connection_t *to, const char *setting, const char *value,
		      const char *value2)
{
	char message[DASHIO_MAX_DEVICE_ID_LEN + APN_SIZE + 32];
	int len = snprintk(message, sizeof(message), "\t%s\tPROV\t%s%s%s%s%s\n",
			   dashio_device.device_id, setting, value ? "\t" : "", value ? value : "",
			   value2 ? "\t" : "", value2 ? value2 : "");

	if (len > 0 && len < (int)sizeof(message)) {
		(void)dashio_send_message(message, len, to);
	}
}

/* A setting changed in the app: store it and reply */
static void prov_set(const dashio_rx_msg_t *msg)
{
	const dashio_prov_msg_t *p = &msg->control_data.prov;
	int setting = set_setting(p);

	if (setting < 0) {
		LOG_WRN("Provisioning setting %s not set: %d", p->setting, setting);
		return;
	}
	LOG_INF("Provisioning setting %s set", p->setting);
	send_prov(&msg->dashio_from_connection, p->setting, NULL, NULL);
	dashio_app_event(DASHIO_APP_EVT_PROV_SET, &msg->dashio_from_connection, setting);
	if (setting == DASHIO_PROV_FLIGHT_MODE) {
		(void)dashio_work_reschedule(&flight_mode_work, FLIGHT_MODE_REPLY_TIME);
	}
}

int dashio_set_flight_mode(bool on)
{
	if (!IS_ENABLED(CONFIG_DASHIO_APP_SET_FLIGHT_MODE)) {
		return -ENOTSUP;
	}
	k_mutex_lock(&prov_lock, K_FOREVER);
	prov.flight_mode = on;
	int err = settings_save_one(FLMD_KEY, &prov.flight_mode, sizeof(prov.flight_mode));

	k_mutex_unlock(&prov_lock);
	dashio_app_event(DASHIO_APP_EVT_PROV_SET, NULL, DASHIO_PROV_FLIGHT_MODE);
	(void)dashio_work_reschedule(&flight_mode_work, K_NO_WAIT);
	return err;
}

/* The settings' values, for the app's provisioning menu */
static void prov_send_values(const dashio_connection_t *to)
{
	struct prov_settings now;
	char interval[12];

	k_mutex_lock(&prov_lock, K_FOREVER);
	now = prov;
	k_mutex_unlock(&prov_lock);

	if (IS_ENABLED(CONFIG_DASHIO_APP_SET_BLE_BUTTON)) {
		send_prov(to, "BBE", now.ble_button ? "ON" : "OFF", NULL);
	}
	if (IS_ENABLED(CONFIG_DASHIO_APP_SET_LTE)) {
		send_prov(to, "PLMN", now.plmn, NULL);
		send_prov(to, "APN", now.apn, NULL);
	}
	if (IS_ENABLED(CONFIG_DASHIO_APP_SET_GNSS)) {
		snprintk(interval, sizeof(interval), "%u", now.gnss_interval_s);
		send_prov(to, "GNSS", gnss_modes[now.gnss_mode], interval);
	}
	if (IS_ENABLED(CONFIG_DASHIO_APP_SET_FLIGHT_MODE)) {
		send_prov(to, "FLMD", now.flight_mode ? "ON" : "OFF", NULL);
	}
}

/*
 * PROV: a setting (BBE, PLMN, APN, GNSS, FLMD), or, with none, the app opening its provisioning
 * menu. That asks for the settings' values, and the states of the controls in the menu's Menus,
 * then goes to the application's handler.
 */
static enum dashio_msg_result prov_msg(dashio_rx_msg_t *msg)
{
	if (msg->control_data.prov.setting != NULL) {
		prov_set(msg);
		return DASHIO_MSG_DONE;
	}
	prov_send_values(&msg->dashio_from_connection);
	dashio_send_container_states(&msg->dashio_from_connection, msg->control_type,
				     msg->control_id_hash);
	return DASHIO_MSG_TO_APP;
}
DASHIO_MSG_HANDLER_DEFINE(prov, DASHIO_CONTROL_PROVISIONING, prov_msg);

bool dashio_prov_ble_button(void)
{
	return (IS_ENABLED(CONFIG_DASHIO_APP_SET_BLE_BUTTON) ||
		IS_ENABLED(CONFIG_DASHIO_BLE_BUTTON_DEFAULT_ON)) &&
	       prov.ble_button;
}

int dashio_prov_lte(char *plmn, size_t plmn_size, char *apn, size_t apn_size)
{
	if (!IS_ENABLED(CONFIG_DASHIO_APP_SET_LTE)) {
		return -ENOTSUP;
	}
	k_mutex_lock(&prov_lock, K_FOREVER);
	snprintk(plmn, plmn_size, "%s", prov.plmn);
	snprintk(apn, apn_size, "%s", prov.apn);
	k_mutex_unlock(&prov_lock);
	return 0;
}

void dashio_prov_gnss(enum dashio_gnss_mode *mode, uint32_t *interval_s)
{
	k_mutex_lock(&prov_lock, K_FOREVER);
	*mode = IS_ENABLED(CONFIG_DASHIO_APP_SET_GNSS) ? prov.gnss_mode : DASHIO_GNSS_OFF;
	*interval_s = IS_ENABLED(CONFIG_DASHIO_APP_SET_GNSS) ? prov.gnss_interval_s : 0;
	k_mutex_unlock(&prov_lock);
}

bool dashio_flight_mode(void)
{
	return IS_ENABLED(CONFIG_DASHIO_APP_SET_FLIGHT_MODE) && prov.flight_mode;
}
