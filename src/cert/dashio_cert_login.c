/*
 * dashio_cert_login.c
 *
 * The device's states around the Dash server connection (CONFIG_DASHIO_CERT), as the spec's
 * "The device's states" has them. The connection chooses the login for each session, WiFi MQTT
 * (dashio_mqtt_conn.c) or LTE (dashio_lte_conn.c, a modem that can); this follows their events
 * on the DCM queue:
 * - PENDING, the first certificate login: CERT, the stored password erased, SVR_STATUS.
 * - PENDING, back on the password after a refusal: SVR_STATUS with lastError.
 * - PASSWORD, logged in with the password (CONFIG_DASHIO_CERT_AUTO_ISSUE): SVR_CSR, again after
 *   60 s without an answer, doubling to an hour.
 * - CERT, within CONFIG_DASHIO_CERT_RENEW_DAYS of the certificate's expiry by the clock: SVR_CSR
 *   with renew, for a new key, at most once a day, retried as above. The renewed certificate is
 *   tried at once; it replaces its predecessor once it logs in (dashio_cert_confirm()), and if the
 *   broker refuses it the MQTT connection rolls back to the predecessor.
 * - A certificate installed: a new session, which uses it.
 * A new Dash login from the app moves the device back to PASSWORD (dashio_set_dash_login()): the
 * owner has given a password to use.
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/clock.h>

#include <dashio_cert.h>
#include <dashio_internals.h>
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
#include <dashio_mqtt_conn.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
#include <dashio_lte_conn.h>
#endif

LOG_MODULE_DECLARE(dashio_cert, CONFIG_DASHIO_CERT_LOG_LEVEL);

#define REQUEST_RETRY_MIN_S 60
#define REQUEST_RETRY_MAX_S 3600
#define RENEW_INTERVAL_MS   (24 * 60 * 60 * 1000) // At most one renewal a day
#define DAY_S               (24 * 60 * 60)

static uint32_t request_retry_s;
static bool request_new_key; // The next request is for a new key; its retries use the same one
static bool renewing;        // The requests are renewals
static int64_t renew_asked_at; // Uptime of the last renewal, 0 for none

/* Logged in to the Dash server with the certificate, over whichever transport is on */
static bool cert_login(void)
{
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	if (dashio_mqtt_cert_login()) {
		return true;
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	if (dashio_lte_cert_login()) {
		return true;
	}
#endif
	return false;
}

/* A new session on the Dash server connection, which chooses its login afresh */
static void restart_session(void)
{
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	dashio_mqtt_restart();
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	dashio_lte_reopen();
#endif
}

#if !IS_ENABLED(CONFIG_DASHIO_CERT_KEEP_PASSWORD)
static void forget_password(void)
{
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	dashio_mqtt_forget_password();
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	dashio_lte_forget_password();
#endif
}
#endif

static void request_certificate(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(request_work, request_certificate);

/* SVR_CSR, until the server answers or the connection goes */
static void request_certificate(struct k_work *work)
{
	struct dashio_cert_info info;

	ARG_UNUSED(work);
	dashio_cert_get_info(&info);
	if (renewing ? !cert_login() || info.state != DASHIO_CERT_STATE_CERT
		     : !dashio_server_connected() || info.state != DASHIO_CERT_STATE_PASSWORD) {
		return;
	}
	(void)dashio_cert_send_server_request(renewing, request_new_key);
	request_new_key = false;
	(void)dashio_work_reschedule(&request_work, K_SECONDS(request_retry_s));
	request_retry_s = MIN(request_retry_s * 2, REQUEST_RETRY_MAX_S);
}

/* The first login with the certificate: no going back to the password */
static void enter_cert(void)
{
	int err = dashio_cert_set_state(DASHIO_CERT_STATE_CERT);

	if (err) {
		LOG_ERR("Can't save the CERT state: %d", err);
		return;
	}
	dashio_cert_set_last_error(0);
#if IS_ENABLED(CONFIG_DASHIO_CERT_KEEP_PASSWORD)
	LOG_WRN("Certificate login works; the password is kept (CONFIG_DASHIO_CERT_KEEP_PASSWORD)");
#else
	forget_password();
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
	err = dashio_erase_dash_password();
	if (err) {
		LOG_ERR("Can't erase the Dash password: %d", err);
	}
#endif
	if (CONFIG_DASHIO_DASH_PASSWORD[0] != '\0') {
		LOG_WRN("CONFIG_DASHIO_DASH_PASSWORD is in the firmware: it can't be erased");
	}
	LOG_INF("Certificate login works: the password is erased");
#endif
}

static void start_requests(bool renew, bool new_key)
{
	renewing = renew;
	request_new_key = new_key;
	request_retry_s = REQUEST_RETRY_MIN_S;
	(void)dashio_work_reschedule(&request_work, K_NO_WAIT);
}

/* In CERT, logged in with the certificate: renew it in its last year, by the clock */
static void check_renewal(void)
{
	struct dashio_cert_info info;
	struct timespec now;

	dashio_cert_get_info(&info);
	if (!cert_login() || info.state != DASHIO_CERT_STATE_CERT ||
	    !info.has_cert || !dashio_clock_valid() ||
	    sys_clock_gettime(SYS_CLOCK_REALTIME, &now) != 0) {
		return;
	}
	if (now.tv_sec > info.not_after) {
		dashio_cert_set_last_error(DASHIO_CRT_EXPIRED); // The server will refuse it soon
	}
	if (now.tv_sec < info.not_after - (int64_t)CONFIG_DASHIO_CERT_RENEW_DAYS * DAY_S ||
	    dashio_cert_renewal_untried() ||
	    (renew_asked_at != 0 && k_uptime_get() - renew_asked_at < RENEW_INTERVAL_MS)) {
		return;
	}
	LOG_INF("Certificate expires in %lld days: renewing", (info.not_after - now.tv_sec) / DAY_S);
	renew_asked_at = k_uptime_get();
	start_requests(true, true);
}

static void server_connected(void)
{
	struct dashio_cert_info info;

	dashio_cert_get_info(&info);
	if (cert_login()) {
		if (info.state == DASHIO_CERT_STATE_PENDING) {
			enter_cert();
			(void)dashio_cert_send_server_status();
		} else if (dashio_cert_confirm()) {
			dashio_cert_set_last_error(0); // A renewed certificate has worked
			(void)dashio_cert_send_server_status();
		} else if (info.last_error != 0) {
			dashio_cert_set_last_error(0); // It works again
			(void)dashio_cert_send_server_status();
		}
		check_renewal();
	} else if (info.state == DASHIO_CERT_STATE_PENDING) {
		(void)dashio_cert_send_server_status(); // Fell back to the password, with lastError
	} else if (info.state == DASHIO_CERT_STATE_PASSWORD &&
		   IS_ENABLED(CONFIG_DASHIO_CERT_AUTO_ISSUE)) {
		/* A new key if it had a certificate: given up for a new login, perhaps revoked */
		start_requests(false, info.has_cert);
	}
}

static void cert_event(const struct dashio_app_event_msg *evt)
{
	switch (evt->event) {
	case DASHIO_APP_EVT_MQTT_CONNECTED:
	case DASHIO_APP_EVT_LTE_CONNECTED:
		server_connected();
		break;
	case DASHIO_APP_EVT_CLOCK_SET:
		check_renewal(); // The server's CLK, just after connecting
		break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
	case DASHIO_APP_EVT_LTE_DISCONNECTED:
		(void)k_work_cancel_delayable(&request_work);
		break;
	case DASHIO_APP_EVT_CERT_INSTALLED:
		(void)k_work_cancel_delayable(&request_work);
		restart_session(); // Log in with it
		break;
	case DASHIO_APP_EVT_CERT_REFUSED:
		if (evt->value == DASHIO_CRT_REFUSED || evt->value == DASHIO_CRT_NOT_DUE) {
			/* Not the owner's device, a request it won't sign, or a renewal before the
			 * last year: try again on the next connection (a renewal, the next day), not
			 * every hour */
			(void)k_work_cancel_delayable(&request_work);
		} else if (evt->value == DASHIO_CRT_RATE_LIMIT) {
			(void)dashio_work_reschedule(&request_work, K_SECONDS(REQUEST_RETRY_MIN_S));
		}
		break;
	default:
		break;
	}
}
DASHIO_EVENT_HANDLER_DEFINE(cert_login, 6, cert_event);
