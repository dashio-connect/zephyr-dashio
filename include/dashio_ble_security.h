/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file dashio_ble_security.h
 * @brief DashIO BLE session security (responder side), compatible with the Dash app.
 *
 * Handshake (app = initiator, device = responder):
 *   app -> \t<id>\tCONNECT\t<nonceI_b64>\t<pubI_b64>\n
 *   dev -> \t<id>\tCONNECT\t<nonceR_b64>\t<pubR_b64>\n     (dash_sec_responder_connect)
 *   app -> \t<id>\tSEC\tTAG\t<tag_b64>\n                    (dash_sec_verify_tag_b64)
 *   dev -> \t<id>\tSEC\tTAG\tSUCCESS\n or FAIL
 * then either side may send
 *   \t<id>\tENC\t<counter>\t<gcmTag_b64>\t<cipher_b64>\n  (dash_sec_encrypt_message /
 * dash_sec_decrypt_message)
 *
 * Keys: X25519 ECDH, HKDF-SHA256 (salt = nonceI || nonceR, ikm = shared || password),
 * HMAC-SHA256 key confirmation over pubI || pubR || nonceI || nonceR, AES-256-GCM with
 * nonce = 4 zero bytes || 64-bit big-endian counter, AAD = "\t<id>\tENC\t\n".
 *
 * All functions lock internally, so a session can be shared between the BLE
 * receive thread, application send threads and the disconnect callback.
 */

#ifndef DASHIO_BLE_SECURITY_H
#define DASHIO_BLE_SECURITY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DASH_SEC_NONCE_LEN         16
#define DASH_SEC_PUB_KEY_LEN       32
#define DASH_SEC_KEY_LEN           32
#define DASH_SEC_NONCE_B64_LEN     24 /* 16 bytes, base64 with padding */
#define DASH_SEC_PUB_KEY_B64_LEN   44 /* 32 bytes, base64 with padding */
#define DASH_SEC_TAG_B64_LEN       44 /* 32-byte HMAC confirmation tag */
#define DASH_SEC_GCM_TAG_B64_LEN   24 /* 16-byte GCM tag */
#define DASH_SEC_MAX_PLAINTEXT_LEN 200

/* S1 password: 11 ASCII bytes, no terminator */
#define DASH_SEC_DEFAULT_KEY     "DDK56038471"
#define DASH_SEC_DEFAULT_KEY_LEN (sizeof(DASH_SEC_DEFAULT_KEY) - 1)

/* A password that may be bound into the key derivation */
struct dash_sec_password {
	const uint8_t *password;
	size_t len;
};

typedef enum {
	DASH_SEC_NOT_AUTH = 0,
	DASH_SEC_AUTH_FAIL,
	DASH_SEC_AUTHENTICATED
} dash_sec_auth_state_t;

struct dash_sec_session {
	dash_sec_auth_state_t auth_state;
	bool keys_ready;
	uint8_t initiator_pub[DASH_SEC_PUB_KEY_LEN];
	uint8_t responder_pub[DASH_SEC_PUB_KEY_LEN];
	uint8_t initiator_nonce[DASH_SEC_NONCE_LEN];
	uint8_t responder_nonce[DASH_SEC_NONCE_LEN];
	uint8_t tx_key[DASH_SEC_KEY_LEN];
	uint8_t rx_key[DASH_SEC_KEY_LEN];
	uint8_t confirm_key[DASH_SEC_KEY_LEN];
	uint8_t shared[32]; /* ECDH secret, kept only until the tag is verified */
	uint64_t tx_counter;
	uint64_t rx_counter;
	/* Authenticated when a new CONNECT came (the Dash app repeats the handshake every few
	 * seconds): still trusted until that handshake's SEC TAG. Set by dashio_ble_secure_link.c. */
	bool renewing;
};

/**
 * @brief Wipe all keys and state and set the session to DASH_SEC_NOT_AUTH.
 *
 * Call on connect, on disconnect, and before every new handshake.
 */
void dash_sec_reset(struct dash_sec_session *s);

/**
 * @brief Handle an incoming secure CONNECT as the responder.
 *
 * Resets the session, creates a new ephemeral X25519 key pair and nonce,
 * and derives the session keys using the given password.
 *
 * @param nonce_b64   Initiator nonce, exactly 24 base64 characters
 * @param pub_b64     Initiator public key, exactly 44 base64 characters
 * @param password    Password bound into the key derivation (DASH_SEC_DEFAULT_KEY for S1)
 * @param out_nonce_b64 Receives our nonce, NUL terminated (at least 25 bytes)
 * @param out_pub_b64   Receives our public key, NUL terminated (at least 45 bytes)
 *
 * @return 0 on success; -EINVAL for malformed input; another negative error
 *         if a crypto operation failed. The session is reset on failure.
 */
int dash_sec_responder_connect(struct dash_sec_session *s, const char *nonce_b64,
			       const char *pub_b64, const uint8_t *password, size_t password_len,
			       char *out_nonce_b64, size_t out_nonce_b64_size, char *out_pub_b64,
			       size_t out_pub_b64_size);

/**
 * @brief Verify the initiator's key confirmation tag (SEC TAG).
 *
 * On success the session becomes DASH_SEC_AUTHENTICATED. On failure it is
 * reset and left as DASH_SEC_AUTH_FAIL, so the initiator must CONNECT again.
 */
bool dash_sec_verify_tag_b64(struct dash_sec_session *s, const char *tag_b64);

/**
 * @brief As dash_sec_verify_tag_b64(), also accepting alternative passwords.
 *
 * The tag is checked against the password given to dash_sec_responder_connect()
 * first, then against each alternative in turn. If an alternative matches, the
 * session keys are re-derived from it. Used by S2, where the device accepts its
 * current, previous and pending keys.
 */
bool dash_sec_verify_tag_b64_alt(struct dash_sec_session *s, const char *tag_b64,
				 const struct dash_sec_password *alt_passwords,
				 size_t num_alt_passwords);

bool dash_sec_is_authenticated(struct dash_sec_session *s);
bool dash_sec_keys_ready(struct dash_sec_session *s);

/**
 * @brief Encrypt a complete DashIO message for sending.
 *
 * "\t<id>\t<rest>\n" becomes "\t<id>\tENC\t<counter>\t<gcmTag_b64>\t<cipher_b64>\n".
 *
 * @return Length written to out (NUL terminated) on success; -ENOTCONN if
 *         the session has no keys; -EMSGSIZE if <rest> exceeds
 *         DASH_SEC_MAX_PLAINTEXT_LEN; -EINVAL for a malformed message;
 *         -ENOMEM if out is too small; another negative error on crypto failure.
 */
int dash_sec_encrypt_message(struct dash_sec_session *s, const char *message, size_t message_len,
			     char *out, size_t out_size);

/**
 * @brief Decrypt the fields of a received ENC message.
 *
 * Rejects counters below the next expected one (replay). On success the
 * receive counter advances and out holds "\t<id>\t<plaintext>\n".
 *
 * @return Length written to out (NUL terminated) on success, negative error otherwise.
 */
int dash_sec_decrypt_message(struct dash_sec_session *s, const char *device_id,
			     const char *counter_str, const char *gcm_tag_b64,
			     const char *cipher_b64, char *out, size_t out_size);

#ifdef DASH_SEC_TESTING
/* Deterministic variant of dash_sec_responder_connect() for test vectors */
int dash_sec_responder_connect_fixed(struct dash_sec_session *s, const char *nonce_b64,
				     const char *pub_b64, const uint8_t *password,
				     size_t password_len, const uint8_t my_private[32],
				     const uint8_t my_nonce[DASH_SEC_NONCE_LEN],
				     char *out_nonce_b64, size_t out_nonce_b64_size,
				     char *out_pub_b64, size_t out_pub_b64_size);
#endif

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_BLE_SECURITY_H */
