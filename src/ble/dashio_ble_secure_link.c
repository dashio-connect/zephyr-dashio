/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * BLE security in the DCM (CONFIG_DASHIO_BLE_SECURITY): the handshake, ENC messages, and holding
 * back a BLE connection's messages until it has authenticated. The protocol is in
 * src/security/dashio_security.c and the handshake's steps in dashio_secure_link.c. Each BLE
 * connection's session is in dashio_ble_peripheral.c, which also encrypts the private replies as
 * it sends them.
 */

#include <string.h>
#include <zephyr/logging/log.h>

#include <dashio_security.h>
#include <dashio_internals.h>

LOG_MODULE_REGISTER(dashio_ble_secure_link, CONFIG_DASHIO_BLE_LOG_LEVEL);

/* Room for a handshake reply: the device ID and a CONNECT's nonce and key */
#define REPLY_SIZE (DASHIO_MAX_DEVICE_ID_LEN + DASH_SEC_PUB_KEY_B64_LEN + 64)

/* Parses decrypted messages. Only the DCM thread uses it. */
static dashio_rx_message_t decrypted_parser;

static void send_reply(const dashio_rx_msg_t *msg, const char *reply, int len)
{
	if (len > 0) {
		(void)dashio_send_message(reply, len, &msg->dashio_from_connection);
	}
}

static void secure_connect(struct dash_sec_session *session, const dashio_rx_msg_t *msg)
{
	char reply[REPLY_SIZE];

	/* The app repeats the handshake every few seconds on an authenticated link. Until its
	 * SEC TAG, the link stays trusted, or messages sent meanwhile (an OTA chunk) are lost. */
	bool renewing = dash_sec_is_authenticated(session);
	int len = dashio_sec_connect(session, &msg->control_data.sec_connect, false, reply,
				     sizeof(reply));

	session->renewing = renewing && dash_sec_keys_ready(session);
	if (dash_sec_keys_ready(session)) {
		LOG_INF("BLE %u: key exchange started",
			msg->dashio_from_connection.connection_id.ble_connection_handle);
	}
	send_reply(msg, reply, len);
}

static void verify_tag(struct dash_sec_session *session, const dashio_rx_msg_t *msg)
{
	char reply[REPLY_SIZE];
	int len;

	if (strcmp(msg->control_data.sec.kind, "TAG") != 0) {
		return;
	}
	session->renewing = false; // Trusted from here only if this tag verifies
	bool verified =
		dashio_sec_verify(session, msg->control_data.sec.value, reply, sizeof(reply), &len);

	send_reply(msg, reply, len);
	if (verified) {
		LOG_INF("BLE %u: authenticated",
			msg->dashio_from_connection.connection_id.ble_connection_handle);
		dashio_app_event(DASHIO_APP_EVT_BLE_AUTHENTICATED, &msg->dashio_from_connection, 0);
	} else {
		LOG_WRN("BLE %u: tag not verified",
			msg->dashio_from_connection.connection_id.ble_connection_handle);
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
		char reply[REPLY_SIZE];

		send_reply(msg, reply,
			   snprintk(reply, sizeof(reply), "\t%s\tSEC\tENC\tFAIL\n",
				    dashio_device.device_id));
		return;
	}
	/* Handle it as if it had arrived in plain text, straight away */
	decrypted_parser.deliver = deliver_decrypted;
	decrypted_parser.dashio_connection = msg->dashio_from_connection;
	decrypted_parser.encrypted = true;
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
	switch (dashio_sec_msg_control(message, len)) {
	case DASHIO_CONTROL_BUS: // Always: the app that sends BUS takes ENC replies
		return true;
	case DASHIO_CONTROL_DEVICE_NAME:
	case DASHIO_CONTROL_WIFI:
	case DASHIO_CONTROL_DASHIO:
	case DASHIO_CONTROL_TCP:
		return IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES);
	default:
		return false;
	}
}
