/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file dashio_security.h
 * @brief DashIO session security, compatible with the Dash app: S1 and S2 over BLE and TCP, and
 * the same handshake between devices for a connection in another module.
 *
 * A public header (docs/api.md, "Security for a connection in another module"), kept stable
 * across releases like dashio_conn.h: a connection outside the library, such as a secure bus,
 * runs the handshake as either side, in bytes, and encrypts bytes with a session. It needs
 * CONFIG_DASHIO_SECURITY, which the module's Kconfig selects.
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
 * Between devices, in bytes: the initiator's dash_sec_initiator_start() gives nonce I and public
 * key I; the responder's dash_sec_responder_connect_bin() takes them and gives nonce R and public
 * key R (dashio_sec_join_respond() with the device's own passwords); the initiator's
 * dash_sec_initiator_finish() takes those and gives the tag, which the responder checks with
 * dash_sec_verify_tag_alt() (dashio_sec_join_verify()). Then each side encrypts bytes with
 * dash_sec_encrypt_bytes() and its own key.
 *
 * Keys: X25519 ECDH, HKDF-SHA256 (salt = nonceI || nonceR, ikm = shared || password),
 * HMAC-SHA256 key confirmation over pubI || pubR || nonceI || nonceR, AES-256-GCM with
 * nonce = 4 zero bytes || 64-bit big-endian counter, AAD = "\t<id>\tENC\t\n".
 *
 * All functions lock internally, so a session can be shared between a connection's receive and
 * send threads and its disconnect callback.
 */

#ifndef DASHIO_SECURITY_H
#define DASHIO_SECURITY_H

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
#define DASH_SEC_MAX_PLAINTEXT_LEN 200 /* Over BLE; TCP sets its own with the _buf functions */
#define DASH_SEC_GCM_TAG_LEN       16
#define DASH_SEC_TAG_LEN           32 /* The key confirmation tag, in bytes */

/* Work space dash_sec_encrypt_message_buf() and dash_sec_decrypt_message_buf() need for a
 * plaintext of up to len bytes */
#define DASH_SEC_WORK_SIZE(len) ((len) + DASH_SEC_GCM_TAG_LEN)

/* The longest ENC message a plaintext of up to len bytes becomes: the base64 of the ciphertext,
 * plus the device ID, counter, GCM tag, tabs and newline */
#define DASH_SEC_ENC_MSG_SIZE(len) (((len) + 2) / 3 * 4 + 128)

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
	bool keys_ready; /* tx_key and rx_key are set */
	/* The handshake in progress: from CONNECT until its SEC TAG */
	bool handshake;
	bool rekeying; /* The handshake's keys replace the ones in use when its tag verifies */
	uint8_t initiator_pub[DASH_SEC_PUB_KEY_LEN];
	uint8_t responder_pub[DASH_SEC_PUB_KEY_LEN];
	uint8_t initiator_nonce[DASH_SEC_NONCE_LEN];
	uint8_t responder_nonce[DASH_SEC_NONCE_LEN];
	uint8_t next_tx_key[DASH_SEC_KEY_LEN]; /* The handshake's keys, until its tag verifies */
	uint8_t next_rx_key[DASH_SEC_KEY_LEN];
	uint8_t confirm_key[DASH_SEC_KEY_LEN];
	uint8_t shared[32]; /* ECDH secret, kept only until the tag is verified */
	/* The keys in use, and their counters */
	uint8_t tx_key[DASH_SEC_KEY_LEN];
	uint8_t rx_key[DASH_SEC_KEY_LEN];
	uint64_t tx_counter;
	uint64_t rx_counter;
	/* Authenticated when a new CONNECT came (the Dash app repeats the handshake every few
	 * seconds): still trusted until that handshake's SEC TAG. Set by the BLE link. */
	bool renewing;
	/* The initiator's side (dash_sec_initiator_start()), and its private key until
	 * dash_sec_initiator_finish() */
	bool initiator;
	uint8_t initiator_private[32];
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
 * @brief As dash_sec_responder_connect(), but an authenticated session keeps its keys.
 *
 * Over TCP everything after the handshake is encrypted, so a new handshake on an authenticated
 * session mustn't drop its keys: messages already on their way use them. Its keys are kept, and
 * it stays authenticated, until the new handshake's tag verifies, which switches both directions
 * to the new keys (dash_sec_verify_tag_b64_alt()). A session that isn't authenticated starts
 * afresh, as with dash_sec_responder_connect().
 */
int dash_sec_responder_rekey(struct dash_sec_session *s, const char *nonce_b64, const char *pub_b64,
			     const uint8_t *password, size_t password_len, char *out_nonce_b64,
			     size_t out_nonce_b64_size, char *out_pub_b64, size_t out_pub_b64_size);

/**
 * @brief Verify the initiator's key confirmation tag (SEC TAG).
 *
 * On success the session becomes DASH_SEC_AUTHENTICATED, using the handshake's keys. On failure
 * it is reset and left as DASH_SEC_AUTH_FAIL, so the initiator must CONNECT again.
 */
bool dash_sec_verify_tag_b64(struct dash_sec_session *s, const char *tag_b64);

/**
 * @brief As dash_sec_verify_tag_b64(), also accepting alternative passwords.
 *
 * The tag is checked against the password given to dash_sec_responder_connect()
 * first, then against each alternative in turn. If an alternative matches, the
 * session keys are re-derived from it. Used by S2, where the device accepts its
 * current, previous and pending keys, and by an NFC tap's key.
 *
 * @param matched If not NULL, set to the index of the alternative that matched, or -1 when
 *                none did (the tag matched the first password, or nothing).
 */
bool dash_sec_verify_tag_b64_alt(struct dash_sec_session *s, const char *tag_b64,
				 const struct dash_sec_password *alt_passwords,
				 size_t num_alt_passwords, int *matched);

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
 * @brief As dash_sec_encrypt_message(), with the caller's work space: for longer messages.
 *
 * The plaintext may be up to work_size - DASH_SEC_GCM_TAG_LEN bytes (DASH_SEC_WORK_SIZE()).
 */
int dash_sec_encrypt_message_buf(struct dash_sec_session *s, const char *message,
				 size_t message_len, char *out, size_t out_size, uint8_t *work,
				 size_t work_size);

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

/**
 * @brief As dash_sec_decrypt_message(), with the caller's work space: for longer messages.
 *
 * The plaintext may be up to work_size - DASH_SEC_GCM_TAG_LEN bytes (DASH_SEC_WORK_SIZE()), and
 * out must hold it with the device ID around it.
 */
int dash_sec_decrypt_message_buf(struct dash_sec_session *s, const char *device_id,
				 const char *counter_str, const char *gcm_tag_b64,
				 const char *cipher_b64, char *out, size_t out_size, uint8_t *work,
				 size_t work_size);

/**
 * @brief As dash_sec_responder_connect(), in bytes: for a connection that carries them.
 *
 * @param nonce_i The initiator's nonce
 * @param pub_i The initiator's public key
 * @param nonce_r Receives the responder's nonce
 * @param pub_r Receives the responder's public key
 * @return 0; -EINVAL for a password over 64 bytes; another negative error if a crypto operation
 *	failed. The session is reset on failure.
 */
int dash_sec_responder_connect_bin(struct dash_sec_session *s,
				   const uint8_t nonce_i[DASH_SEC_NONCE_LEN],
				   const uint8_t pub_i[DASH_SEC_PUB_KEY_LEN],
				   const uint8_t *password, size_t password_len,
				   uint8_t nonce_r[DASH_SEC_NONCE_LEN],
				   uint8_t pub_r[DASH_SEC_PUB_KEY_LEN]);

/**
 * @brief As dash_sec_verify_tag_b64_alt(), in bytes.
 *
 * @param tag The initiator's key confirmation tag; NULL fails as a wrong one does
 */
bool dash_sec_verify_tag_alt(struct dash_sec_session *s, const uint8_t tag[DASH_SEC_TAG_LEN],
			     const struct dash_sec_password *alt_passwords,
			     size_t num_alt_passwords, int *matched);

/**
 * @brief Start a handshake as the initiator: the role the Dash app has with a device.
 *
 * Resets the session, and makes a new X25519 key pair and nonce I, for the responder.
 *
 * @param nonce_i Receives nonce I
 * @param pub_i Receives public key I
 * @return 0, or a negative error if a crypto operation failed (the session is reset)
 */
int dash_sec_initiator_start(struct dash_sec_session *s, uint8_t nonce_i[DASH_SEC_NONCE_LEN],
			     uint8_t pub_i[DASH_SEC_PUB_KEY_LEN]);

/**
 * @brief Finish the initiator's handshake with the responder's reply.
 *
 * Derives the keys with the password, as the responder does, and makes the key confirmation tag
 * to send it. The session can encrypt at once (its keys are ready, counters from 0), and becomes
 * DASH_SEC_AUTHENTICATED when a message from the responder first decrypts: until then nothing
 * shows the responder had the password.
 *
 * @param nonce_r The responder's nonce
 * @param pub_r The responder's public key
 * @param tag Receives the tag
 * @return 0; -EINVAL without dash_sec_initiator_start() first, or for a password over 64 bytes;
 *	another negative error if a crypto operation failed. The session is reset on failure.
 */
int dash_sec_initiator_finish(struct dash_sec_session *s, const uint8_t nonce_r[DASH_SEC_NONCE_LEN],
			      const uint8_t pub_r[DASH_SEC_PUB_KEY_LEN], const uint8_t *password,
			      size_t password_len, uint8_t tag[DASH_SEC_TAG_LEN]);

/**
 * @brief The additional data of an ENC message for a device: "\t<device ID>\tENC\t\n"
 *
 * @return Its length, or -ENOMEM if out is too small
 */
int dash_sec_aad(const char *device_id, uint8_t *out, size_t size);

/**
 * @brief Encrypt bytes with the session's send key, as S1/S2's ENC does
 *
 * AES-256-GCM with the nonce 4 zero bytes || the 64-bit big-endian counter, and the caller's
 * additional data (such as dash_sec_aad()'s). The counter then goes up by one.
 *
 * @param cipher Receives the ciphertext: len bytes
 * @param tag Receives the 16-byte GCM tag
 * @param counter Receives the counter used, for the receiver
 * @return 0; -ENOTCONN if the session has no keys; -EINVAL for a missing buffer; another
 *	negative error if encryption failed
 */
int dash_sec_encrypt_bytes(struct dash_sec_session *s, const uint8_t *aad, size_t aad_len,
			   const uint8_t *plain, size_t len, uint8_t *cipher,
			   uint8_t tag[DASH_SEC_GCM_TAG_LEN], uint64_t *counter);

/**
 * @brief Decrypt bytes with the session's receive key
 *
 * A counter below the next one expected is a replay. On success the receive counter goes on
 * from this one, and an initiator's session becomes DASH_SEC_AUTHENTICATED.
 *
 * @param plain Receives the plaintext: len bytes, all zero if it didn't verify
 * @return len; -ENOTCONN if the session has no keys; -EALREADY for a replay; -EBADMSG if it
 *	didn't verify (a wrong key, tag, counter or additional data); -EINVAL for a missing buffer
 */
int dash_sec_decrypt_bytes(struct dash_sec_session *s, const uint8_t *aad, size_t aad_len,
			   uint64_t counter, const uint8_t tag[DASH_SEC_GCM_TAG_LEN],
			   const uint8_t *cipher, size_t len, uint8_t *plain);

/**
 * @brief The responder's side of a handshake from another device (joining a secure bus)
 *
 * As dash_sec_responder_connect_bin(), with the device's own passwords: its S2 keys, current,
 * previous and pending, as over BLE, then the caller's (an install code, an NFC tap's key). Never
 * S1's built-in key: it's public, so anyone could join with it. The first of them derives the
 * keys; dashio_sec_join_verify() tries the others.
 *
 * @param passwords The caller's passwords, after the S2 keys; may be NULL with count 0
 * @return 0; -ENOENT with no password at all; as dash_sec_responder_connect_bin() otherwise
 */
int dashio_sec_join_respond(struct dash_sec_session *s, const uint8_t nonce_i[DASH_SEC_NONCE_LEN],
			    const uint8_t pub_i[DASH_SEC_PUB_KEY_LEN],
			    const struct dash_sec_password *passwords, size_t count,
			    uint8_t nonce_r[DASH_SEC_NONCE_LEN],
			    uint8_t pub_r[DASH_SEC_PUB_KEY_LEN]);

/**
 * @brief Check the initiator's tag after dashio_sec_join_respond(), with the same passwords
 *
 * @param matched If not NULL, set to the index in passwords of the caller's password that
 *	matched, or -1 for an S2 key or none (so the caller can retire a used tap key)
 * @return true if the tag verified: the session is authenticated, with that password's keys
 */
bool dashio_sec_join_verify(struct dash_sec_session *s, const uint8_t tag[DASH_SEC_TAG_LEN],
			    const struct dash_sec_password *passwords, size_t count, int *matched);

/**
 * @brief Whether the device has an S2 key (CONFIG_DASHIO_SECURITY_S2, and one the Dash server
 * has confirmed): what a device waiting to join says it joins with
 */
bool dashio_sec_s2_active(void);

#ifdef DASH_SEC_TESTING
/* Deterministic variant of dash_sec_initiator_start() for test vectors */
int dash_sec_initiator_start_fixed(struct dash_sec_session *s, const uint8_t my_private[32],
				   const uint8_t my_nonce[DASH_SEC_NONCE_LEN],
				   uint8_t nonce_i[DASH_SEC_NONCE_LEN],
				   uint8_t pub_i[DASH_SEC_PUB_KEY_LEN]);
/* Deterministic variant of dash_sec_responder_connect() for test vectors */
int dash_sec_responder_connect_fixed(struct dash_sec_session *s, const char *nonce_b64,
				     const char *pub_b64, const uint8_t *password,
				     size_t password_len, const uint8_t my_private[32],
				     const uint8_t my_nonce[DASH_SEC_NONCE_LEN],
				     char *out_nonce_b64, size_t out_nonce_b64_size,
				     char *out_pub_b64, size_t out_pub_b64_size);
/* Deterministic variant of dash_sec_responder_rekey() */
int dash_sec_responder_rekey_fixed(struct dash_sec_session *s, const char *nonce_b64,
				   const char *pub_b64, const uint8_t *password, size_t password_len,
				   const uint8_t my_private[32],
				   const uint8_t my_nonce[DASH_SEC_NONCE_LEN], char *out_nonce_b64,
				   size_t out_nonce_b64_size, char *out_pub_b64,
				   size_t out_pub_b64_size);
#endif

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_SECURITY_H */
