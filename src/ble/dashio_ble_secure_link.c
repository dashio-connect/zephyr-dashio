/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * BLE security in the DCM (CONFIG_DASHIO_BLE_SECURITY): the handshake, ENC messages, and holding
 * back a BLE connection's messages until it has authenticated. The protocol itself is in
 * dashio_ble_security.c, and each BLE connection's session is in dashio_ble_peripheral.c, which
 * also encrypts the private replies as it sends them.
 */

#include <string.h>
#include <zephyr/logging/log.h>

#include <dashio_ble_security.h>
#include <dashio_internals.h>
#ifdef CONFIG_DASHIO_BLE_SECURITY_S2
#include <dashio_ble_keys.h>
#endif

LOG_MODULE_REGISTER(dashio_ble_secure_link, CONFIG_DASHIO_BLE_LOG_LEVEL);

/* Parses decrypted messages. Only the DCM thread uses it. */
static dashio_rx_message_t decrypted_parser;

const char *dashio_ble_sec_level(void)
{
#ifdef CONFIG_DASHIO_BLE_SECURITY_S2
	if (dash_sec_keys_s2_active()) {
		return "S2";
	}
#endif
	return "S1";
}

static void reply(const dashio_rx_msg_t *msg, const char *control, const char *a, const char *b)
{
	char message[DASHIO_MAX_DEVICE_ID_LEN + DASH_SEC_PUB_KEY_B64_LEN + 64];
	int len = snprintk(message, sizeof(message), "\t%s\t%s\t%s\t%s\n", dashio_device.device_id,
			   control, a, b);

	if (len > 0 && (size_t)len < sizeof(message)) {
		(void)dashio_send_message(message, len, &msg->dashio_from_connection);
	}
}

static void secure_connect(struct dash_sec_session *session, const dashio_rx_msg_t *msg)
{
	const dashio_sec_connect_msg_t *connect = &msg->control_data.sec_connect;
	const uint8_t *password = (const uint8_t *)DASH_SEC_DEFAULT_KEY;
	size_t password_len = DASH_SEC_DEFAULT_KEY_LEN;
	char nonce_b64[DASH_SEC_NONCE_B64_LEN + 1];
	char pub_b64[DASH_SEC_PUB_KEY_B64_LEN + 1];

#ifdef CONFIG_DASHIO_BLE_SECURITY_S2
	/* At S2 the current key is tried first; the previous and pending ones at SEC TAG */
	struct dash_sec_key_set keys;

	if (dash_sec_keys_get(&keys) == 0) {
		password = (const uint8_t *)keys.primary;
		password_len = strlen(keys.primary);
	}
#endif
	/* The app repeats the handshake every few seconds on an authenticated link. Until its
	 * SEC TAG, the link stays trusted, or messages sent meanwhile (an OTA chunk) are lost. */
	bool renewing = dash_sec_is_authenticated(session);
	int err = dash_sec_responder_connect(session, connect->nonce, connect->public_key, password,
					     password_len, nonce_b64, sizeof(nonce_b64), pub_b64,
					     sizeof(pub_b64));

	session->renewing = renewing && (err == 0);
#ifdef CONFIG_DASHIO_BLE_SECURITY_S2
	memset(&keys, 0, sizeof(keys));
#endif
	if (err == 0) {
		LOG_INF("BLE %u: key exchange started",
			msg->dashio_from_connection.connection_id.ble_connection_handle);
		reply(msg, "CONNECT", nonce_b64, pub_b64);
	} else {
		/* Also a plain CONNECT, from an app that doesn't know security */
		LOG_WRN("Secure CONNECT failed: %d", err);
		reply(msg, "SEC", "TAG", "FAIL");
	}
}

static void verify_tag(struct dash_sec_session *session, const dashio_rx_msg_t *msg)
{
	struct dash_sec_password alts[2];
	size_t num_alts = 0;

	if (strcmp(msg->control_data.sec.kind, "TAG") != 0) {
		return;
	}
	session->renewing = false; // Trusted from here only if this tag verifies
#ifdef CONFIG_DASHIO_BLE_SECURITY_S2
	struct dash_sec_key_set keys;

	if (dash_sec_keys_get(&keys) == 0) {
		for (size_t i = 0; i < keys.num_alts; i++) {
			alts[num_alts].password = (const uint8_t *)keys.alts[i];
			alts[num_alts].len = strlen(keys.alts[i]);
			num_alts++;
		}
	}
#endif
	bool verified =
		dash_sec_verify_tag_b64_alt(session, msg->control_data.sec.value, alts, num_alts);
#ifdef CONFIG_DASHIO_BLE_SECURITY_S2
	memset(&keys, 0, sizeof(keys));
#endif
	if (verified) {
		LOG_INF("BLE %u: authenticated",
			msg->dashio_from_connection.connection_id.ble_connection_handle);
		reply(msg, "SEC", "TAG", "SUCCESS");
		dashio_app_event(DASHIO_APP_EVT_BLE_AUTHENTICATED, &msg->dashio_from_connection, 0);
	} else {
		LOG_WRN("BLE %u: tag not verified",
			msg->dashio_from_connection.connection_id.ble_connection_handle);
		reply(msg, "SEC", "TAG", "FAIL");
	}
}

static int deliver_decrypted(const dashio_rx_msg_t *msg)
{
	/* The parser's own message, so it may be handed on as modifiable */
	dashio_dcm_process((dashio_rx_msg_t *)msg, true);
	dashio_rx_msg_release((dashio_rx_msg_t *)msg);
	return 0;
}

static void decrypt(struct dash_sec_session *session, const dashio_rx_msg_t *msg)
{
	/* "\t<id>\t" + up to DASH_SEC_MAX_PLAINTEXT_LEN bytes + "\n" */
	char plain[DASH_SEC_MAX_PLAINTEXT_LEN + DASHIO_MAX_DEVICE_ID_LEN + 8];
	const dashio_enc_msg_t *enc = &msg->control_data.enc;
	int len = dash_sec_decrypt_message(session, dashio_device.device_id, enc->counter,
					   enc->gcm_tag, enc->cipher, plain, sizeof(plain));

	if (len < 0) {
		LOG_WRN("BLE %u: ENC not decrypted: %d",
			msg->dashio_from_connection.connection_id.ble_connection_handle, len);
		reply(msg, "SEC", "ENC", "FAIL");
		return;
	}
	/* Handle it as if it had arrived in plain text, straight away */
	decrypted_parser.deliver = deliver_decrypted;
	decrypted_parser.dashio_connection = msg->dashio_from_connection;
	(void)dashio_rx_feed(&decrypted_parser, plain, len);
	dashio_rx_message_reset(&decrypted_parser);
	memset(plain, 0, sizeof(plain));
}

bool dashio_ble_sec_handle(const dashio_rx_msg_t *msg, bool decrypted)
{
	uint16_t handle = msg->dashio_from_connection.connection_id.ble_connection_handle;
	struct dash_sec_session *session = dashio_ble_session(handle);

	if (session == NULL) {
		LOG_WRN("BLE %u: no connection, message dropped", handle);
		return true;
	}
	switch (msg->control_type) {
	case DASHIO_CONTROL_CONNECT:
		secure_connect(session, msg);
		return true;
	case DASHIO_CONTROL_SECURITY:
		verify_tag(session, msg);
		return true;
	case DASHIO_CONTROL_ENCRYPTED:
		if (decrypted) {
			LOG_WRN("BLE %u: ENC inside ENC dropped", handle);
		} else {
			decrypt(session, msg);
		}
		return true;
	default:
		if (decrypted) {
			/* Logged by type only: it may hold credentials */
			LOG_INF("BLE %u: decrypted control %d", handle, msg->control_type);
		}
		/* Nothing else until the connection has authenticated */
		if (dash_sec_is_authenticated(session) || session->renewing) {
			return false;
		}
		LOG_WRN("BLE %u: control %d dropped: not authenticated", handle, msg->control_type);
		return true;
	}
}

bool dashio_ble_sec_is_private(const char *message, size_t len)
{
	/* The control is the second field: "\t<id>\t<control>\t..." */
	const char *id;
	char control[8];
	size_t n = 0;

	if (len < 2 || message[0] != '\t') {
		return false;
	}
	id = memchr(message + 1, '\t', len - 1);
	if (id == NULL) {
		return false;
	}
	for (const char *p = id + 1; p < message + len && *p != '\t' && *p != '\n'; p++) {
		if (n == sizeof(control) - 1) {
			return false;
		}
		control[n++] = *p;
	}
	control[n] = '\0';

	switch (parse_dashio_control(control)) {
	case DASHIO_CONTROL_DEVICE_NAME:
	case DASHIO_CONTROL_WIFI:
	case DASHIO_CONTROL_DASHIO:
	case DASHIO_CONTROL_TCP:
		return true;
	default:
		return false;
	}
}

#ifdef CONFIG_DASHIO_BLE_SECURITY_S2
/* The Dash server echoes SEC KEY once it has stored the device's new BLE key */
static enum dashio_msg_result server_key_msg(dashio_rx_msg_t *msg)
{
	if (msg->dashio_from_connection.connection == DASHIO_MQTT_CONN &&
	    strcmp(msg->control_data.sec.kind, "KEY") == 0) {
		dash_sec_keys_on_server_key(msg->control_data.sec.value);
	}
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(server_key, DASHIO_CONTROL_SECURITY, server_key_msg);

#if !IS_ENABLED(CONFIG_DASHIO_LTE) // The LTE modem driver announces the key itself
/* Connected to the Dash server: announce a new or unconfirmed BLE key */
static void keys_event(const struct dashio_app_event_msg *evt)
{
	if (evt->event == DASHIO_APP_EVT_MQTT_CONNECTED) {
		dash_sec_keys_on_mqtt_connected();
	}
}
DASHIO_EVENT_HANDLER_DEFINE(ble_keys, 5, keys_event);
#endif
#endif
