/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * What the secure connections (BLE, CONFIG_DASHIO_BLE_SECURITY; TCP, CONFIG_DASHIO_TCP_SECURITY)
 * share: the security level WHO reports, the handshake's two steps with their replies, and S2's
 * keys through the Dash server. The protocol itself is in dashio_security.c; each connection keeps
 * its clients' sessions and decides what goes encrypted.
 */

#include <string.h>
#include <zephyr/logging/log.h>

#include <dashio_security.h>
#include <dashio_internals.h>
#ifdef CONFIG_DASHIO_SECURITY_S2
#include <dashio_sec_keys.h>
#endif
#ifdef CONFIG_DASHIO_NFC_TAP_KEY
#include <dashio_nfc.h>
#endif

LOG_MODULE_REGISTER(dashio_secure_link, CONFIG_DASHIO_SECURITY_LOG_LEVEL);

/* The handshake's other passwords: S2's previous and pending keys, or at S1 an NFC tap's keys */
#ifdef CONFIG_DASHIO_NFC_TAP_KEY
#define ALT_PASSWORDS MAX(2, DASHIO_NFC_TAP_KEYS)
#else
#define ALT_PASSWORDS 2
#endif

const char *dashio_sec_level(void)
{
#ifdef CONFIG_DASHIO_SECURITY_S2
	if (dash_sec_keys_s2_active()) {
		return "S2";
	}
#endif
	return "S1";
}

static int reply(char *out, size_t size, const char *control, const char *a, const char *b)
{
	int len = snprintk(out, size, "\t%s\t%s\t%s\t%s\n", dashio_device.device_id, control, a, b);

	return (len > 0 && (size_t)len < size) ? len : -ENOMEM;
}

int dashio_sec_connect(struct dash_sec_session *session, const dashio_sec_connect_msg_t *connect,
		       bool rekey, char *out, size_t out_size)
{
	const uint8_t *password = (const uint8_t *)DASH_SEC_DEFAULT_KEY;
	size_t password_len = DASH_SEC_DEFAULT_KEY_LEN;
	char nonce_b64[DASH_SEC_NONCE_B64_LEN + 1];
	char pub_b64[DASH_SEC_PUB_KEY_B64_LEN + 1];
	int err;

#ifdef CONFIG_DASHIO_SECURITY_S2
	/* At S2 the current key is tried first; the previous and pending ones at SEC TAG */
	struct dash_sec_key_set keys;

	if (dash_sec_keys_get(&keys) == 0) {
		password = (const uint8_t *)keys.primary;
		password_len = strlen(keys.primary);
	}
#endif
	if (rekey) {
		err = dash_sec_responder_rekey(session, connect->nonce, connect->public_key,
					       password, password_len, nonce_b64, sizeof(nonce_b64),
					       pub_b64, sizeof(pub_b64));
	} else {
		err = dash_sec_responder_connect(session, connect->nonce, connect->public_key,
						 password, password_len, nonce_b64,
						 sizeof(nonce_b64), pub_b64, sizeof(pub_b64));
	}
#ifdef CONFIG_DASHIO_SECURITY_S2
	memset(&keys, 0, sizeof(keys));
#endif
	if (err == 0) {
		return reply(out, out_size, "CONNECT", nonce_b64, pub_b64);
	}
	/* Also a plain CONNECT, from an app that doesn't know security */
	LOG_WRN("Secure CONNECT failed: %d", err);
	return reply(out, out_size, "SEC", "TAG", "FAIL");
}

bool dashio_sec_verify(struct dash_sec_session *session, const char *tag, char *out,
		       size_t out_size, int *out_len)
{
	struct dash_sec_password alts[ALT_PASSWORDS] = {0}; // Only num_alts are read: GCC can't tell
	size_t num_alts = 0;
	bool s2 = false;

#ifdef CONFIG_DASHIO_SECURITY_S2
	struct dash_sec_key_set keys;

	if (dash_sec_keys_get(&keys) == 0) {
		s2 = true;
		for (size_t i = 0; i < keys.num_alts; i++) {
			alts[num_alts].password = (const uint8_t *)keys.alts[i];
			alts[num_alts].len = strlen(keys.alts[i]);
			num_alts++;
		}
	}
#endif
#ifdef CONFIG_DASHIO_NFC_TAP_KEY
	/* At S1 a phone that read the NFC tag may use its tap key: at S2 the account decides */
	char tap_keys[DASHIO_NFC_TAP_KEYS][DASHIO_NFC_TAP_KEY_LEN + 1];
	size_t num_tap = s2 ? 0 : dashio_nfc_tap_keys(tap_keys);

	BUILD_ASSERT(ARRAY_SIZE(alts) >= DASHIO_NFC_TAP_KEYS);
	for (size_t i = 0; i < num_tap; i++) {
		alts[i].password = (const uint8_t *)tap_keys[i];
		alts[i].len = DASHIO_NFC_TAP_KEY_LEN;
	}
	num_alts = s2 ? num_alts : num_tap;
#endif
	int matched;
	bool verified = dash_sec_verify_tag_b64_alt(session, tag, alts, num_alts, &matched);

#ifdef CONFIG_DASHIO_NFC_TAP_KEY
	if (verified && !s2 && matched >= 0) {
		dashio_nfc_tap_key_used(tap_keys[matched]);
	}
	memset(tap_keys, 0, sizeof(tap_keys));
#endif
#ifdef CONFIG_DASHIO_SECURITY_S2
	memset(&keys, 0, sizeof(keys));
#endif
	ARG_UNUSED(s2);
	*out_len = reply(out, out_size, "SEC", "TAG", verified ? "SUCCESS" : "FAIL");
	return verified;
}

dashio_controls_t dashio_sec_msg_control(const char *message, size_t len)
{
	/* The control is the second field: "\t<id>\t<control>\t..." */
	const char *id;
	char control[8];
	size_t n = 0;

	if (len < 2 || message[0] != '\t') {
		return DASHIO_CONTROL_INVALID;
	}
	id = memchr(message + 1, '\t', len - 1);
	if (id == NULL) {
		return DASHIO_CONTROL_INVALID;
	}
	for (const char *p = id + 1; p < message + len && *p != '\t' && *p != '\n'; p++) {
		if (n == sizeof(control) - 1) {
			return DASHIO_CONTROL_INVALID;
		}
		control[n++] = *p;
	}
	control[n] = '\0';
	return parse_dashio_control(control);
}

#ifdef CONFIG_DASHIO_SECURITY_S2
/* The Dash server echoes SEC KEY once it has stored the device's new key */
static enum dashio_msg_result server_key_msg(dashio_rx_msg_t *msg)
{
	if (dashio_conn_is_dash_server(&msg->dashio_from_connection) &&
	    strcmp(msg->control_data.sec.kind, "KEY") == 0) {
		dash_sec_keys_on_server_key(msg->control_data.sec.value);
	}
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(server_key, DASHIO_CONTROL_SECURITY, server_key_msg);

/* Connected to the Dash server: announce a new or unconfirmed key */
static void keys_event(const struct dashio_app_event_msg *evt)
{
	if (evt->event == DASHIO_APP_EVT_MQTT_CONNECTED ||
	    evt->event == DASHIO_APP_EVT_LTE_CONNECTED) {
		dash_sec_keys_on_mqtt_connected();
	}
}
DASHIO_EVENT_HANDLER_DEFINE(sec_keys, 5, keys_event);
#endif
