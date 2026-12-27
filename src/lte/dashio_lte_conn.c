/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The Dash server connection through an LTE modem (CONFIG_DASHIO_LTE, DASHIO_LTE_CONN), which runs
 * MQTT and TLS itself (CONFIG_DASHIO_MODEM, the zephyr-dashio-modem module). Messages from the
 * server go straight to the library's parser; the library sends everything, ONLINE and the WHO
 * announce included (dashio_server.c), and OFFLINE before stopping on purpose. The driver has
 * OFFLINE as its will.
 *
 * With CONFIG_DASHIO_CERT, a modem that can (dashio_modem_cert_supported()) logs in with the
 * device's certificate, as WiFi MQTT does (dashio_mqtt_conn.c): cert_login() chooses before each
 * open, and gives the driver the CA, certificate and key as PEM for its TLS stack.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/zbus/zbus.h>

#include <dashio.h>
#include <dashio_internals.h>
#include <dashio_led.h>
#include <dashio_modem.h>
#include <dashio_lte_conn.h>
#include <dashio_rx_msg_parser.h>
#if IS_ENABLED(CONFIG_DASHIO_CERT)
#include <zephyr/sys/base64.h>
#include <zephyr/sys/crc.h>
#include <dashio_cert.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
#include <dashio_installation.h>
#endif

LOG_MODULE_REGISTER(dashio_lte_conn, CONFIG_DASHIO_MODEM_LOG_LEVEL);

#define LTE_TX_STACK_SIZE 2048
#define LTE_TX_PRIORITY   5
#define LTE_RSSI_WAIT_S   5 // Longest a registration waits for the signal strength

DASHIO_TX_QUEUE_DEFINE(lte_tx_queue, DASHIO_LTE_CONN_BIT);

/* The modem driver keeps a pointer to the config, and reads it each time it starts */
static char username[DASHIO_MODEM_USERNAME_MAX_LEN];
static char password[DASHIO_MODEM_PASSWORD_MAX_LEN];
static char topic_prefix[DASHIO_MODEM_USERNAME_MAX_LEN]; // This session's: see cert_login()
static char apn[DASHIO_MODEM_APN_MAX_LEN];
static char plmn[16];
BUILD_ASSERT(DASHIO_MAX_DEVICE_ID_LEN <= DASHIO_MODEM_DEVICE_ID_MAX_LEN,
	     "The modem's device ID is too short");
#ifdef CONFIG_DASHIO_DATA_OTA
BUILD_ASSERT(CONFIG_DASHIO_MODEM_RX_DATA_SIZE >= CONFIG_DASHIO_OTA_CHUNK_SIZE,
	     "The modem can't receive an OTA chunk: raise CONFIG_DASHIO_MODEM_RX_DATA_SIZE");
#endif

static dashio_modem_config_t modem_config = {
	.device_id = dashio_device.device_id,
	.username = username,
	.password = password,
	.topic_prefix = topic_prefix,
	.apn = apn,
	.network = plmn,
	.gnss_mode = DASHIO_LTS_GNSS_DISABLED,
	.auto_shutdown = false,
};

static dashio_rx_message_t lte_parser; // Messages from the Dash server

void dashio_modem_received(const char *data, size_t len)
{
	(void)dashio_rx_feed(&lte_parser, data, len);
}

static K_MUTEX_DEFINE(lte_lock);
static bool lte_initialized;   // lte_conn_init() has set up the driver
static bool lte_failed;        // The modem isn't the driver's: never started again
static bool lte_wanted = true; // dashio_lte_set_enabled()
static bool lte_running;       // Started, and not yet powered down or asleep
static bool lte_asleep;        // Asleep in PSM (EG800G): the next start wakes it
static bool lte_restart;       // Start again once powered down: new settings
static atomic_t lte_connected; // MQTT connected through the modem
static atomic_t fix_running;   // A fix from dashio_gnss_fix_request(): set under lte_lock
static bool fix_gnss_on;       // It has the GNSS on. Under lte_lock

/* A message is sent whole: up to the modem's message size, e.g. a storage manager upload */
static char DASHIO_PSRAM_BSS tx_text[DASHIO_MODEM_MSG_MAX_LEN + 1];

/* The GNSS mode: the app's setting, or else Kconfig's */
static void load_gnss_settings(void)
{
	if (IS_ENABLED(CONFIG_DASHIO_APP_SET_GNSS)) {
		enum dashio_gnss_mode mode;
		uint32_t interval_s;
		static const dashio_lte_gnss_mode_t modes[] = {
			[DASHIO_GNSS_OFF] = DASHIO_LTS_GNSS_DISABLED,
			[DASHIO_GNSS_ONE_SHOT] = DASHIO_LTS_GNSS_ONE_SHOT,
			[DASHIO_GNSS_CONTINUOUS] = DASHIO_LTS_GNSS_CONTINUOUS,
		};

		dashio_prov_gnss(&mode, &interval_s);
		modem_config.gnss_mode = modes[mode];
		modem_config.gnss_interval_s = MAX(interval_s, 1);
	} else {
		modem_config.gnss_mode = IS_ENABLED(CONFIG_DASHIO_GNSS_MODE_ONE_SHOT)
						 ? DASHIO_LTS_GNSS_ONE_SHOT
					 : IS_ENABLED(CONFIG_DASHIO_GNSS_MODE_CONTINUOUS)
						 ? DASHIO_LTS_GNSS_CONTINUOUS
						 : DASHIO_LTS_GNSS_DISABLED;
		modem_config.gnss_interval_s = CONFIG_DASHIO_GNSS_INTERVAL;
	}
	if (atomic_get(&fix_running) && modem_config.gnss_mode == DASHIO_LTS_GNSS_DISABLED) {
		/* A requested fix: every fix, for fix_end() to choose from. A SIM7672 reads these
		 * as it runs. */
		modem_config.gnss_mode = DASHIO_LTS_GNSS_CONTINUOUS;
		modem_config.gnss_interval_s = 1;
	}
}

static void load_settings(void)
{
	apn[0] = '\0';
	plmn[0] = '\0';
	(void)dashio_prov_lte(plmn, sizeof(plmn), apn, sizeof(apn));
	// Not set from the app: the build's settings
	if (apn[0] == '\0') {
		snprintk(apn, sizeof(apn), "%s", CONFIG_DASHIO_LTE_APN);
	}
	if (plmn[0] == '\0') {
		snprintk(plmn, sizeof(plmn), "%s", CONFIG_DASHIO_LTE_PLMN);
	}
	load_gnss_settings();
}

/*
 * Start or stop GNSS for the current mode. The drivers read the mode and interval from the config
 * as they go, so a new interval needs no restart; a SIM7672 can't be stopped and started at once.
 */
static bool gnss_started; // Since the modem started

static void apply_gnss(void)
{
	if (fix_gnss_on) {
		return; // A requested fix has it on: a start again would reset an LC76G
	}
	if (modem_config.gnss_mode == DASHIO_LTS_GNSS_DISABLED) {
		if (gnss_started) { // Never started: nothing to stop (an LC76G fails to suspend)
			dashio_modem_gnss_stop();
			gnss_started = false;
		}
	} else {
		dashio_modem_gnss_start();
		gnss_started = true;
	}
}

/* The last fix, for dashio_gnss_last_fix() */
static K_MUTEX_DEFINE(gnss_lock);
static struct dashio_gnss_fix last_fix;
static bool have_fix;

static void gnss_fix_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	dashio_app_event(DASHIO_APP_EVT_GNSS_FIX, NULL, 0);
#ifdef CONFIG_DASHIO_GNSS_TRACK_ID
	struct dashio_gnss_fix fix;

	(void)dashio_gnss_last_fix(&fix);
	(void)dashio_send_map_waypoint(CONFIG_DASHIO_GNSS_MAP_ID, CONFIG_DASHIO_GNSS_TRACK_ID,
				       fix.latitude, fix.longitude);
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
	/* The track's history, for the Dash server */
	(void)dashio_store_map_point(CONFIG_DASHIO_GNSS_MAP_ID, CONFIG_DASHIO_GNSS_TRACK_ID,
				     fix.latitude, fix.longitude);
#endif
#endif
}

static K_WORK_DEFINE(gnss_fix_work, gnss_fix_work_fn);

/*
 * A requested fix (dashio_gnss_fix_request()) keeps the best fix the GNSS gives until one is good
 * enough or the timeout, then fix_end() makes it the last fix.
 */
static struct dashio_gnss_fix best_fix; // Under gnss_lock
static bool have_best;

static void fix_end(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(fix_end_work, fix_end);

/* A known HDOP beats an unknown one, a lower one a higher; else the later fix */
static bool better_fix(const struct dashio_gnss_fix *fix, const struct dashio_gnss_fix *than)
{
	if (fix->hdop <= 0.0) {
		return than->hdop <= 0.0;
	}
	return than->hdop <= 0.0 || fix->hdop <= than->hdop;
}

/* From the driver's thread: keep it, and tell the application from the library's work queue */
static void on_gnss(const dashio_gnss_info_t *info)
{
	if (info == NULL || !info->ok) {
		return;
	}
	time_t utc = dashio_gnss_get_timestamp(info);
	struct dashio_gnss_fix fix = {
		.latitude = dashio_gnss_get_corrected_latitude(info),
		.longitude = dashio_gnss_get_corrected_longitude(info),
		.altitude = info->altitude,
		.speed = info->speed,
		.course = info->course,
		.hdop = info->hdop,
		.uptime_ms = k_uptime_get(),
		.utc = utc > 0 ? utc : 0,
	};

	k_mutex_lock(&gnss_lock, K_FOREVER);
	if (atomic_get(&fix_running)) {
		bool good = fix.hdop > 0.0 && fix.hdop * 10.0 <= CONFIG_DASHIO_GNSS_FIX_HDOP;

		if (!have_best || better_fix(&fix, &best_fix)) {
			best_fix = fix;
			have_best = true;
		}
		k_mutex_unlock(&gnss_lock);
		if (good) {
			(void)dashio_work_reschedule(&fix_end_work, K_NO_WAIT);
		}
		return;
	}
	if (modem_config.gnss_mode == DASHIO_LTS_GNSS_DISABLED) {
		k_mutex_unlock(&gnss_lock);
		return; // A late one from a GNSS being stopped
	}
	last_fix = fix;
	have_fix = true;
	k_mutex_unlock(&gnss_lock);
	dashio_work_submit(&gnss_fix_work);
}

int dashio_gnss_fix_request(uint32_t timeout_s)
{
	int err = 0;

	if (timeout_s == 0) {
		return -EINVAL;
	}
	k_mutex_lock(&lte_lock, K_FOREVER);
	if (!lte_initialized) {
		err = -EAGAIN;
	} else if (atomic_get(&fix_running)) {
		err = -EALREADY;
	} else if (modem_config.gnss_mode != DASHIO_LTS_GNSS_DISABLED) {
		err = -EBUSY; // The GNSS mode runs it
	} else if (!dashio_modem_gnss_standalone() && !lte_running) {
		err = -EAGAIN; // A SIM7672's GNSS: only with the modem
	}
	if (err == 0) {
		k_mutex_lock(&gnss_lock, K_FOREVER);
		have_best = false;
		k_mutex_unlock(&gnss_lock);
		atomic_set(&fix_running, 1);
		load_gnss_settings();
		LOG_INF("GNSS fix requested, for up to %u s", timeout_s);
		dashio_modem_gnss_start();
		fix_gnss_on = true;
		(void)dashio_work_reschedule(&fix_end_work, K_SECONDS(timeout_s));
	}
	k_mutex_unlock(&lte_lock);
	return err;
}

/* On the library's work queue: a good enough fix came, or the timeout */
static void fix_end(struct k_work *work)
{
	struct dashio_gnss_fix fix;
	bool got;

	ARG_UNUSED(work);
	k_mutex_lock(&lte_lock, K_FOREVER);
	if (!atomic_cas(&fix_running, 1, 0)) {
		k_mutex_unlock(&lte_lock);
		return; // Ended already
	}
	bool gnss_on = fix_gnss_on;

	fix_gnss_on = false;
	load_gnss_settings();
	if (gnss_on && modem_config.gnss_mode == DASHIO_LTS_GNSS_DISABLED) {
		dashio_modem_gnss_stop();
		gnss_started = false;
	} else if (lte_running) {
		/* Off stops a SIM7672's GNSS that started again with the modem; a mode the app set
		 * meanwhile takes over */
		apply_gnss();
	}
	k_mutex_unlock(&lte_lock);

	k_mutex_lock(&gnss_lock, K_FOREVER);
	got = have_best;
	if (got) {
		fix = best_fix;
		last_fix = fix;
		have_fix = true;
	}
	have_best = false;
	k_mutex_unlock(&gnss_lock);
	if (got) {
		LOG_INF("GNSS fix, HDOP %d tenths", (int)(fix.hdop * 10.0 + 0.5));
		gnss_fix_work_fn(NULL);
	} else {
		LOG_WRN("No GNSS fix");
		dashio_app_event(DASHIO_APP_EVT_GNSS_FIX_FAILED, NULL, -ETIMEDOUT);
	}
}

int dashio_gnss_last_fix(struct dashio_gnss_fix *fix)
{
	int err = -ENODATA;

	k_mutex_lock(&gnss_lock, K_FOREVER);
	if (have_fix) {
		*fix = last_fix;
		err = 0;
	}
	k_mutex_unlock(&gnss_lock);
	return err;
}

static void lte_event(enum dashio_app_event event, int64_t value)
{
	dashio_connection_t conn;

	dashio_conn_lte_init(&conn, DASHIO_MQTT_MSG_NONE);
	dashio_app_event(event, &conn, value);
}

/*
 * Registration comes and goes in many places in the drivers: watch for it each second while the
 * modem runs, on the system work queue, which also reports the modem powering down after it.
 */
static bool lte_registered;
static int rssi_wait_s;       // Registered, waiting for the modem's AT+CSQ
static atomic_t powered_down; // The modem powered down: report it
static int powerdown_err;

static void registration_check(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(registration_work, registration_check);
static void on_mqtt_connect(bool connected, dashio_lte_error_t error);

static void registration_check(struct k_work *work)
{
	ARG_UNUSED(work);
	dashio_lte_state_t state = dashio_modem_get_lte_state();
	bool registered = (state == DASHIO_LTE_CONNECTED);

	/* Powering down on purpose isn't losing the network: LTE_POWERED_DOWN says so */
	if (state == DASHIO_LTE_POWERED_DOWN || state == DASHIO_LTE_RADIO_OFF ||
	    state >= DASHIO_LTE_MODULE_REQ_SHUTDOWN) {
		lte_registered = false;
	}
	/* The modem asks for the signal strength a few seconds after registering: report it with it */
	if (registered && !lte_registered && dashio_modem_rssi_dbm() == 0 &&
	    rssi_wait_s++ < LTE_RSSI_WAIT_S) {
		registered = false;
	}
	if (registered != lte_registered) {
		rssi_wait_s = 0;
		lte_registered = registered;
		if (registered) {
			int rssi = dashio_modem_rssi_dbm();

			if (rssi != 0) {
				LOG_INF("LTE registered, RSSI %d dBm", rssi);
			} else {
				LOG_INF("LTE registered, RSSI unknown");
			}
			lte_event(DASHIO_APP_EVT_LTE_REGISTERED, rssi);
		} else {
			LOG_INF("LTE registration lost");
			lte_event(DASHIO_APP_EVT_LTE_REGISTRATION_LOST, 0);
		}
	}
	/* A backstop for a driver that drops MQTT without saying so, or the reconnect isn't reported */
	if (state < DASHIO_LTE_MODULE_REQ_SHUTDOWN && atomic_get(&lte_connected) &&
	    dashio_modem_get_mqtt_state() == DASHIO_LTE_MQTT_DISCONNECTED) {
		LOG_WRN("LTE MQTT dropped without a report");
		on_mqtt_connect(false, registered ? DASHIO_LTE_ERR_MQTT_CONNECTION_LOST
						  : DASHIO_LTE_ERR_MQTT_NO_NETWORK);
	}
	if (atomic_cas(&powered_down, 1, 0)) {
		lte_event(DASHIO_APP_EVT_LTE_POWERED_DOWN, powerdown_err);
	}
	k_mutex_lock(&lte_lock, K_FOREVER);
	if (lte_running) {
		(void)dashio_work_reschedule(&registration_work, K_SECONDS(1));
	}
	k_mutex_unlock(&lte_lock);
}

/* Start the modem, with the current login and settings. Call with lte_lock held. */
static void lte_start(void)
{
	if (lte_failed) {
		return;
	}
	load_settings();
	int err = dashio_modem_start();

	if (err) {
		// -EAGAIN: held off for about a day after a permanent reject (SIM, subscription or APN)
		LOG_ERR("LTE modem not started: %d", err);
		lte_event(DASHIO_APP_EVT_LTE_ERROR, err);
		return;
	}
	lte_running = true;
	lte_asleep = false; // Waking, if it was asleep
	(void)dashio_work_reschedule(&registration_work, K_SECONDS(1));
	apply_gnss();
}

/* Start the modem if it's wanted and isn't running. Call with lte_lock held. */
static void start_if_wanted(void)
{
	if (lte_wanted && lte_initialized && !lte_running) {
		lte_start();
	}
}

/*
 * Stop the modem. The driver publishes OFFLINE and disconnects cleanly first, so the server doesn't
 * publish the will. With may_sleep, an EG800G may sleep in PSM in place of powering down
 * (dashio_lte_set_off_time()); without, one asleep is powered off. Call with lte_lock held.
 */
static void lte_stop(bool may_sleep)
{
	if (lte_running || (lte_asleep && !may_sleep)) {
		dashio_modem_request_stop(may_sleep);
	}
}

/*
 * From the driver's thread, or the registration check. LTE_DISCONNECTED's value: 0 when the modem
 * powered down (LTE_POWERED_DOWN says why), -ENETDOWN when the network went, -ECONNRESET when
 * the server link did.
 */
static void on_mqtt_connect(bool connected, dashio_lte_error_t error)
{
	int64_t value = 0;

	if (!atomic_cas(&lte_connected, !connected, connected)) {
		return;
	}
	if (connected) {
		LOG_INF("Connected to the Dash server over LTE");
		dashio_led_connected(DASHIO_LED_MQTT);
	} else {
		LOG_INF("Disconnected from the Dash server over LTE: %d", error);
		dashio_led_disconnected(DASHIO_LED_MQTT);
		if (error == DASHIO_LTE_ERR_NONE) {
			value = 0;
		} else if (error == DASHIO_LTE_ERR_MQTT_NO_NETWORK ||
			   dashio_modem_get_lte_state() != DASHIO_LTE_CONNECTED) {
			value = -ENETDOWN;
		} else {
			value = -ECONNRESET;
		}
	}
	lte_event(connected ? DASHIO_APP_EVT_LTE_CONNECTED : DASHIO_APP_EVT_LTE_DISCONNECTED, value);
}

/* Start again with new settings, once powered down: not from the driver's own callback */
static void restart_after_powerdown(struct k_work *work)
{
	ARG_UNUSED(work);
	k_mutex_lock(&lte_lock, K_FOREVER);
	/* Asleep: turned on again while it was going to sleep, which the start then wakes */
	if (lte_restart || lte_asleep) {
		lte_restart = false;
		start_if_wanted();
	}
	k_mutex_unlock(&lte_lock);
}

static K_WORK_DEFINE(restart_work, restart_after_powerdown);

static void on_powerdown(int err)
{
	LOG_INF("LTE modem powered down: %d", err);
	on_mqtt_connect(false, DASHIO_LTE_ERR_NONE);
	k_mutex_lock(&lte_lock, K_FOREVER);
	lte_running = false;
	lte_asleep = false;
	gnss_started = false; // Powered down with the modem
	if (!dashio_modem_gnss_standalone()) {
		fix_gnss_on = false; // A SIM7672's went with it, unless the modem starts again
	}
	k_mutex_unlock(&lte_lock);
	powerdown_err = err;
	atomic_set(&powered_down, 1);
	(void)dashio_work_reschedule(&registration_work, K_NO_WAIT);
	dashio_work_submit(&restart_work);
}

/* From the driver's thread: the modem is asleep in PSM, still registered, in place of powering down */
static void on_psm(int tau_s)
{
	LOG_INF("LTE modem asleep in PSM, TAU %d s", tau_s);
	on_mqtt_connect(false, DASHIO_LTE_ERR_NONE);
	k_mutex_lock(&lte_lock, K_FOREVER);
	lte_running = false;
	lte_asleep = true;
	k_mutex_unlock(&lte_lock);
	lte_event(DASHIO_APP_EVT_LTE_PSM, tau_s);
	dashio_work_submit(&restart_work);
}

/* From the driver's thread: the modem isn't the one the driver is for, and is powered down */
static void on_error(int err)
{
	k_mutex_lock(&lte_lock, K_FOREVER);
	lte_failed = true;
	k_mutex_unlock(&lte_lock);
	lte_event(DASHIO_APP_EVT_LTE_ERROR, err);
}

#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
/* From the driver's thread: the device's own announce, an SDU UPDATE, was published or dropped */
static void on_announce_published(int err)
{
	dashio_dsm_published(err);
}
#endif

/* From the driver's thread: poor signal holds the open back for backoff_s */
static void on_signal_poor(int backoff_s)
{
	lte_event(DASHIO_APP_EVT_LTE_SIGNAL_POOR, backoff_s);
}

/* From the driver's thread: the Dash server refused the login, e.g. a wrong password */
static void on_login_refused(int ret_code)
{
	lte_event(DASHIO_APP_EVT_SERVER_LOGIN_REFUSED, ret_code);
}

#if IS_ENABLED(CONFIG_DASHIO_CERT)
/* PENDING: a refused certificate falls back to the password for an hour */
#define CERT_FALLBACK_MS (60 * 60 * 1000)
#define PEM_MAX_LEN(der) (DASHIO_BASE64_LEN(der) + DASHIO_BASE64_LEN(der) / 64 + 64)

static char DASHIO_PSRAM_BSS ca_pem[PEM_MAX_LEN(CONFIG_DASHIO_CERT_MAX_SIZE)];
static char DASHIO_PSRAM_BSS crt_pem[PEM_MAX_LEN(CONFIG_DASHIO_CERT_MAX_SIZE)];
static char DASHIO_PSRAM_BSS key_pem[PEM_MAX_LEN(DASHIO_CERT_KEY_DER_MAX_LEN)];
static char cert_client_id[sizeof("d-") + DASHIO_MAX_DEVICE_ID_LEN];
static dashio_modem_cert_t modem_cert = {
	.client_id = cert_client_id,
	.ca_pem = ca_pem,
	.crt_pem = crt_pem,
	.key_pem = key_pem,
};
static atomic_t session_cert;   // This session logs in with the certificate
static int64_t cert_retry_at;   // PENDING, after a refusal: when to try the certificate again

/* DER as PEM, the 64-character lines between BEGIN and END. Returns its length, or -ENOMEM. */
static int to_pem(const char *label, const uint8_t *der, size_t len, char *out, size_t size)
{
	int at = snprintk(out, size, "-----BEGIN %s-----\n", label);

	for (size_t i = 0; i < len; i += 48) {
		size_t line_len;

		if (base64_encode(out + at, size - at, &line_len, der + i, MIN(48, len - i)) != 0 ||
		    at + line_len + 1 >= size) {
			return -ENOMEM;
		}
		at += line_len;
		out[at++] = '\n';
	}
	at += snprintk(out + at, size - at, "-----END %s-----\n", label);
	return at < (int)size ? at : -ENOMEM;
}

/* The CA, certificate and key as PEM, if they've changed since last time */
static int build_pems(void)
{
	uint8_t key_der[DASHIO_CERT_KEY_DER_MAX_LEN];
	const uint8_t *crt;
	const uint8_t *ca;
	size_t crt_len;
	size_t ca_len;
	uint32_t generation;
	int key_len;
	int len;

	crt = dashio_cert_crt(&crt_len);
	ca = dashio_cert_ca(&ca_len);
	if (crt == NULL) {
		return -ENOENT;
	}
	generation = crc32_ieee_update(crc32_ieee(crt, crt_len), ca, ca_len) | 1; // Never 0
	if (generation == modem_cert.generation) {
		return 0;
	}
	len = to_pem("CERTIFICATE", ca, ca_len, ca_pem, sizeof(ca_pem));
	if (len < 0) {
		return len;
	}
	modem_cert.ca_len = len;
	len = to_pem("CERTIFICATE", crt, crt_len, crt_pem, sizeof(crt_pem));
	if (len < 0) {
		return len;
	}
	modem_cert.crt_len = len;
	key_len = dashio_cert_export_key(key_der, sizeof(key_der));
	len = key_len < 0 ? key_len : to_pem("EC PRIVATE KEY", key_der, key_len, key_pem,
					      sizeof(key_pem));
	memset(key_der, 0, sizeof(key_der));
	if (len < 0) {
		return len;
	}
	modem_cert.key_len = len;
	modem_cert.generation = generation;
	return 0;
}

/* From the driver's thread, before each MQTT open: the certificate in CERT, and in PENDING unless
 * it was refused in the last hour; otherwise the password. In CERT a certificate that can't be set
 * up gives no login, as the WiFi connection: a device with a certificate never falls back to the
 * password (an installation's must not log in under the owner's topics), and the password may
 * have been erased. */
static const dashio_modem_cert_t *cert_login(void)
{
	struct dashio_cert_info info;
	bool use_cert;

	dashio_cert_get_info(&info);
	use_cert = info.state == DASHIO_CERT_STATE_CERT ||
		   (info.state == DASHIO_CERT_STATE_PENDING && k_uptime_get() >= cert_retry_at);
	if (use_cert) {
		int err = build_pems();

		if (err && info.state == DASHIO_CERT_STATE_CERT) {
			LOG_ERR("Certificate login not set up: %d. Not connecting: the certificate "
				"login only", err);
			atomic_set(&session_cert, false);
			return DASHIO_MODEM_NO_LOGIN;
		}
		if (err) {
			LOG_ERR("Certificate login not set up: %d", err);
			use_cert = false;
		}
	}
	snprintk(cert_client_id, sizeof(cert_client_id), "d-%s", dashio_device.device_id);
	atomic_set(&session_cert, use_cert);
	/* The topics: an installation's account (a certificate session), else the owner's */
	k_mutex_lock(&lte_lock, K_FOREVER);
	snprintk(topic_prefix, sizeof(topic_prefix), "%s", username);
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
	if (use_cert && dashio_installation_topic_prefix(topic_prefix, sizeof(topic_prefix)) == 0) {
		LOG_INF("Topics under installation %s", topic_prefix);
	}
#endif
	k_mutex_unlock(&lte_lock);
	if (use_cert) {
		LOG_INF("Logging in with the certificate");
	}
	return use_cert ? &modem_cert : NULL;
}

static void cert_retry(struct k_work *work)
{
	ARG_UNUSED(work);
	LOG_INF("Trying the certificate again");
	dashio_modem_mqtt_reopen();
}
static K_WORK_DELAYABLE_DEFINE(cert_retry_work, cert_retry);

/* From the driver's thread: an open with the certificate failed */
static void cert_failed(int status)
{
	struct dashio_cert_info info;

	dashio_cert_get_info(&info);
	LOG_WRN("Certificate login failed: %d", status);
	dashio_cert_set_last_error(DASHIO_CRT_HANDSHAKE_REFUSED);
	lte_event(DASHIO_APP_EVT_SERVER_LOGIN_REFUSED, DASHIO_CRT_HANDSHAKE_REFUSED);
	if (info.state == DASHIO_CERT_STATE_CERT && dashio_cert_rollback() == 0) {
		return; // The next open uses the certificate it renewed
	}
	if (info.state == DASHIO_CERT_STATE_PENDING) {
		LOG_WRN("Certificate refused: the password for an hour");
		cert_retry_at = k_uptime_get() + CERT_FALLBACK_MS;
		(void)dashio_work_reschedule(&cert_retry_work, K_MSEC(CERT_FALLBACK_MS));
	}
}

bool dashio_lte_cert_login(void)
{
	return atomic_get(&lte_connected) && atomic_get(&session_cert);
}

void dashio_lte_forget_password(void)
{
	k_mutex_lock(&lte_lock, K_FOREVER);
	memset(password, 0, sizeof(password));
	k_mutex_unlock(&lte_lock);
}
#endif

void dashio_lte_reopen(void)
{
#if IS_ENABLED(CONFIG_DASHIO_CERT)
	cert_retry_at = 0; // A new certificate: try it now, not after an earlier one's hour
	(void)k_work_cancel_delayable(&cert_retry_work);
#endif
	dashio_modem_mqtt_reopen();
}

/* The device keeps its hardware ID, whichever connection it uses */
static void on_imei(const char *imei)
{
	LOG_INF("Modem IMEI %s", imei);
}

static void on_publish(const char *topic, int message_id, int error)
{
	ARG_UNUSED(message_id);
	if (error) {
		LOG_WRN("LTE publish to %s failed: %d", topic, error);
	}
}

/* Settings that need a restart: the next start uses them */
static void restart(void)
{
	k_mutex_lock(&lte_lock, K_FOREVER);
	if (lte_running || lte_asleep) { // One asleep in PSM is powered off: a wake keeps the old settings
		lte_restart = true;
		lte_stop(false);
	} else {
		start_if_wanted();
	}
	k_mutex_unlock(&lte_lock);
}

/* A new LTE PLMN or APN from the Dash app: start the modem again with it */
static void app_event(const struct zbus_channel *chan)
{
	const struct dashio_app_event_msg *evt = zbus_chan_const_msg(chan);

	if (evt->event != DASHIO_APP_EVT_PROV_SET) {
		return;
	}
	if (evt->value == DASHIO_PROV_LTE_PLMN || evt->value == DASHIO_PROV_LTE_APN) {
		LOG_INF("New LTE settings: restarting the modem");
		dashio_modem_retry_reject_now(); // They may fix a permanent reject
		restart();
	} else if (evt->value == DASHIO_PROV_GNSS) {
		k_mutex_lock(&lte_lock, K_FOREVER);
		load_gnss_settings();
		if (lte_running) {
			apply_gnss();
		}
		k_mutex_unlock(&lte_lock);
	}
}

ZBUS_LISTENER_DEFINE(dashio_lte_listener, app_event);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, dashio_lte_listener, 0);

/* Send each outbound message through the modem, to the topic for its type */
static void lte_tx_thread(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	dashio_tx_queue_start(&lte_tx_queue);
	while (1) {
		struct net_buf *buf = dashio_tx_queue_get(&lte_tx_queue, K_FOREVER);

		if (buf == NULL) {
			continue;
		}
		const struct dashio_tx_meta *meta = dashio_tx_meta(buf);
		dashio_dash_msg_type type = dashio_conn_is_dash_server(&meta->to)
						    ? meta->to.connection_id.dash_msg_type
						    : DASHIO_MQTT_MSG_DATA;
		size_t len = MIN(buf->len, sizeof(tx_text) - 1);

		memcpy(tx_text, buf->data, len);
		tx_text[len] = '\0';
		net_buf_unref(buf);
		if (!atomic_get(&lte_connected)) {
			continue; // Dropped while disconnected, as over WiFi
		}
		int err;

		switch (type) {
		case DASHIO_MQTT_MSG_ALARM:
			err = dashio_modem_send_alarm(tx_text);
			break;
		case DASHIO_MQTT_MSG_ANNOUNCE:
			err = dashio_modem_send_announce(tx_text);
			break;
		default:
			err = dashio_modem_send_message(tx_text, -1);
			break;
		}
		if (err) {
			LOG_WRN("LTE send failed: %d", err);
		} else {
			dashio_led_traffic(DASHIO_LED_MQTT);
		}
	}
}

K_THREAD_DEFINE(dashio_lte_tx, LTE_TX_STACK_SIZE, lte_tx_thread, NULL, NULL, NULL, LTE_TX_PRIORITY,
		0, 0);

/* From the driver's thread: the broker refused the control topic. True if it goes back. */
static bool sub_refused(void)
{
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
	return dashio_installation_topic_refused();
#else
	return false;
#endif
}

bool lte_conn_init(const char *user, const char *pass)
{
	snprintk(username, sizeof(username), "%s", user);
	snprintk(topic_prefix, sizeof(topic_prefix), "%s", user);
	snprintk(password, sizeof(password), "%s", pass);
	dashio_rx_message_init(&lte_parser);
	dashio_conn_lte_init(&lte_parser.dashio_connection, DASHIO_MQTT_MSG_DATA);
	dashio_modem_set_callbacks(on_mqtt_connect, on_gnss, on_powerdown, on_imei, on_publish, NULL,
				   on_error);
	dashio_modem_set_login_refused_cb(on_login_refused);
	dashio_modem_set_signal_poor_cb(on_signal_poor);
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
	dashio_modem_set_announce_published_cb(on_announce_published);
#endif
#if IS_ENABLED(CONFIG_DASHIO_CERT)
	dashio_modem_set_cert_cbs(cert_login, cert_failed);
#endif
	dashio_modem_set_sub_refused_cb(sub_refused);
	dashio_modem_set_psm_cb(on_psm);
#if defined(CONFIG_DASHIO_GNSS_TRACK_ID) && IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
	(void)dashio_store_add_map_track(CONFIG_DASHIO_GNSS_MAP_ID, CONFIG_DASHIO_GNSS_TRACK_ID,
					 CONFIG_DASHIO_GNSS_TRACK_ID, "");
#endif
	load_settings();
	int err = dashio_modem_init(&modem_config);

	if (err) {
		LOG_ERR("LTE modem init failed: %d", err);
		lte_event(DASHIO_APP_EVT_LTE_ERROR, err);
		return false;
	}
	k_mutex_lock(&lte_lock, K_FOREVER);
	lte_initialized = true;
	start_if_wanted();
	k_mutex_unlock(&lte_lock);
	return true;
}

int dashio_lte_set_enabled(bool enable)
{
	/* The driver refuses messages once it's stopping: hand it those already queued */
	if (!enable && dashio_tx_queue_flush(&lte_tx_queue, K_SECONDS(1)) != 0) {
		LOG_WRN("LTE messages still queued at the stop");
	}
	k_mutex_lock(&lte_lock, K_FOREVER);
	lte_wanted = enable;
	if (enable) {
		start_if_wanted();
	} else if (lte_initialized) {
		lte_restart = false;
		lte_stop(true);
	}
	k_mutex_unlock(&lte_lock);
	return 0;
}

void dashio_lte_power_down(void)
{
	k_mutex_lock(&lte_lock, K_FOREVER);
	if (lte_initialized) {
		lte_stop(false);
	}
	k_mutex_unlock(&lte_lock);
}

int dashio_lte_set_psm_off_time(uint32_t max_off_s)
{
	k_mutex_lock(&lte_lock, K_FOREVER);
	bool changed = (modem_config.psm_off_s != max_off_s);

	modem_config.psm_off_s = max_off_s;
	k_mutex_unlock(&lte_lock);
	if (changed && lte_initialized) {
		dashio_modem_off_time_changed();
	}
	return 0;
}

int dashio_lte_retry(void)
{
	dashio_modem_retry_reject_now();
	k_mutex_lock(&lte_lock, K_FOREVER);
	start_if_wanted();
	k_mutex_unlock(&lte_lock);
	return 0;
}

int dashio_lte_set_login(const char *user, const char *pass)
{
	k_mutex_lock(&lte_lock, K_FOREVER);
	snprintk(username, sizeof(username), "%s", user);
	snprintk(password, sizeof(password), "%s", pass);
	/* Until cert_login() chooses for the next session */
	snprintk(topic_prefix, sizeof(topic_prefix), "%s", user);
	k_mutex_unlock(&lte_lock);
	LOG_INF("Reconnecting with the new Dash login");
	restart();
	return 0;
}

bool dashio_lte_is_connected(void)
{
	return atomic_get(&lte_connected);
}
