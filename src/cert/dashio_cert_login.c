/*
 * dashio_cert_login.c
 *
 * The device's states around the Dash server connection (CONFIG_DASHIO_CERT), as the spec's
 * "The device's states" has them. The MQTT connection chooses the login for each session
 * (dashio_mqtt_conn.c); this follows its events on the DCM queue:
 * - PENDING, the first certificate login: CERT, the stored password erased, SVR_STATUS.
 * - PENDING, back on the password after a refusal: SVR_STATUS with lastError.
 * - PASSWORD, logged in with the password (CONFIG_DASHIO_CERT_AUTO_ISSUE): SVR_CSR, again after
 *   60 s without an answer, doubling to an hour.
 * - A certificate installed: a new session, which uses it.
 * A new Dash login from the app moves the device back to PASSWORD (dashio_set_dash_login()): the
 * owner has given a password to use.
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <dashio_cert.h>
#include <dashio_internals.h>
#include <dashio_mqtt_conn.h>

LOG_MODULE_DECLARE(dashio_cert, CONFIG_DASHIO_CERT_LOG_LEVEL);

#define REQUEST_RETRY_MIN_S 60
#define REQUEST_RETRY_MAX_S 3600

static uint32_t request_retry_s;

static void request_certificate(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(request_work, request_certificate);

/* SVR_CSR, until the server answers or the connection goes */
static void request_certificate(struct k_work *work)
{
	struct dashio_cert_info info;

	ARG_UNUSED(work);
	dashio_cert_get_info(&info);
	if (!dashio_mqtt_is_connected() || info.state != DASHIO_CERT_STATE_PASSWORD) {
		return;
	}
	(void)dashio_cert_send_server_request(false);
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
	dashio_mqtt_forget_password();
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

static void mqtt_connected(void)
{
	struct dashio_cert_info info;

	dashio_cert_get_info(&info);
	if (dashio_mqtt_cert_login()) {
		if (info.state == DASHIO_CERT_STATE_PENDING) {
			enter_cert();
			(void)dashio_cert_send_server_status();
		} else if (info.last_error != 0) {
			dashio_cert_set_last_error(0); // It works again
			(void)dashio_cert_send_server_status();
		}
	} else if (info.state == DASHIO_CERT_STATE_PENDING) {
		(void)dashio_cert_send_server_status(); // Fell back to the password, with lastError
	} else if (info.state == DASHIO_CERT_STATE_PASSWORD &&
		   IS_ENABLED(CONFIG_DASHIO_CERT_AUTO_ISSUE)) {
		request_retry_s = REQUEST_RETRY_MIN_S;
		(void)dashio_work_reschedule(&request_work, K_NO_WAIT);
	}
}

static void cert_event(const struct dashio_app_event_msg *evt)
{
	switch (evt->event) {
	case DASHIO_APP_EVT_MQTT_CONNECTED:
		mqtt_connected();
		break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
		(void)k_work_cancel_delayable(&request_work);
		break;
	case DASHIO_APP_EVT_CERT_INSTALLED:
		(void)k_work_cancel_delayable(&request_work);
		dashio_mqtt_restart(); // Log in with it
		break;
	case DASHIO_APP_EVT_CERT_REFUSED:
		if (evt->value == DASHIO_CRT_REFUSED) {
			/* Not the owner's device, or a request it won't sign: try again on the next
			 * connection, not every hour */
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
