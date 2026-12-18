/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file dashio_security.c
 * @brief DashIO session security (responder side), using the PSA Crypto API.
 *
 * Wire compatible with the DashIO BLE security protocol the Dash app uses, which TCP uses too.
 */
#include <dashio_security.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psa/crypto.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/base64.h>

LOG_MODULE_REGISTER(dashio_security, CONFIG_DASHIO_SECURITY_LOG_LEVEL);

#define GCM_TAG_LEN        DASH_SEC_GCM_TAG_LEN
#define GCM_NONCE_LEN      12
#define CONFIRM_TAG_LEN    32
#define MAX_PASSWORD_LEN   64
#define MAX_COUNTER_DIGITS 20 /* UINT64_MAX */

static const char INFO_INIT_TO_RESP[] = "dash-initiator-to-responder";
static const char INFO_RESP_TO_INIT[] = "dash-responder-to-initiator";
static const char INFO_CONFIRM[] = "dash-key-confirmation";

static K_MUTEX_DEFINE(dash_sec_mutex);

static void secure_zero(void *buf, size_t len)
{
	volatile uint8_t *p = buf;

	while (len--) {
		*p++ = 0;
	}
}

static void session_reset(struct dash_sec_session *s)
{
	secure_zero(s, sizeof(*s));
	s->auth_state = DASH_SEC_NOT_AUTH;
	s->keys_ready = false;
}

void dash_sec_reset(struct dash_sec_session *s)
{
	k_mutex_lock(&dash_sec_mutex, K_FOREVER);
	session_reset(s);
	k_mutex_unlock(&dash_sec_mutex);
}

/* Decode base64 that must produce exactly expected_len bytes */
static int b64_decode_exact(uint8_t *dst, size_t expected_len, const char *src, size_t src_len)
{
	size_t olen = 0;

	if (base64_decode(dst, expected_len, &olen, (const uint8_t *)src, src_len) != 0 ||
	    olen != expected_len) {
		return -EINVAL;
	}
	return 0;
}

static int b64_encode_str(char *dst, size_t dst_size, const uint8_t *src, size_t src_len,
			  size_t *out_len)
{
	size_t olen = 0;

	/* base64_encode() NUL terminates and needs room for it */
	if (base64_encode((uint8_t *)dst, dst_size, &olen, src, src_len) != 0) {
		return -ENOMEM;
	}
	if (out_len) {
		*out_len = olen;
	}
	return 0;
}

static int hkdf_sha256(const uint8_t *salt, size_t salt_len, const uint8_t *ikm, size_t ikm_len,
		       const char *info, uint8_t out[DASH_SEC_KEY_LEN])
{
	psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
	psa_status_t status;

	status = psa_key_derivation_setup(&op, PSA_ALG_HKDF(PSA_ALG_SHA_256));
	if (status == PSA_SUCCESS) {
		status = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, salt,
							salt_len);
	}
	if (status == PSA_SUCCESS) {
		status = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SECRET, ikm,
							ikm_len);
	}
	if (status == PSA_SUCCESS) {
		status = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_INFO,
							(const uint8_t *)info, strlen(info));
	}
	if (status == PSA_SUCCESS) {
		status = psa_key_derivation_output_bytes(&op, out, DASH_SEC_KEY_LEN);
	}
	psa_key_derivation_abort(&op);

	if (status != PSA_SUCCESS) {
		LOG_ERR("HKDF failed: %d", status);
		return -EIO;
	}
	return 0;
}

/* Generate (or, for tests, import) an X25519 key pair and compute the shared secret */
static int x25519_exchange(const uint8_t *fixed_private,
			   const uint8_t peer_pub[DASH_SEC_PUB_KEY_LEN],
			   uint8_t my_pub[DASH_SEC_PUB_KEY_LEN], uint8_t shared[32])
{
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t key_id = PSA_KEY_ID_NULL;
	psa_status_t status;
	size_t olen = 0;

	psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_MONTGOMERY));
	psa_set_key_bits(&attr, 255);
	psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DERIVE);
	psa_set_key_algorithm(&attr, PSA_ALG_ECDH);

	if (fixed_private) {
		status = psa_import_key(&attr, fixed_private, 32, &key_id);
	} else {
		status = psa_generate_key(&attr, &key_id);
	}
	psa_reset_key_attributes(&attr);
	if (status != PSA_SUCCESS) {
		LOG_ERR("X25519 key creation failed: %d", status);
		return -EIO;
	}

	status = psa_export_public_key(key_id, my_pub, DASH_SEC_PUB_KEY_LEN, &olen);
	if (status == PSA_SUCCESS && olen != DASH_SEC_PUB_KEY_LEN) {
		status = PSA_ERROR_GENERIC_ERROR;
	}
	if (status == PSA_SUCCESS) {
		status = psa_raw_key_agreement(PSA_ALG_ECDH, key_id, peer_pub, DASH_SEC_PUB_KEY_LEN,
					       shared, 32, &olen);
		if (status == PSA_SUCCESS && olen != 32) {
			status = PSA_ERROR_GENERIC_ERROR;
		}
	}
	psa_destroy_key(key_id);

	if (status != PSA_SUCCESS) {
		LOG_ERR("X25519 exchange failed: %d", status);
		return -EIO;
	}
	return 0;
}

static int import_key(psa_key_type_t type, psa_algorithm_t alg, psa_key_usage_t usage,
		      const uint8_t key[DASH_SEC_KEY_LEN], psa_key_id_t *key_id)
{
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
	psa_status_t status;

	psa_set_key_type(&attr, type);
	psa_set_key_bits(&attr, DASH_SEC_KEY_LEN * 8);
	psa_set_key_usage_flags(&attr, usage);
	psa_set_key_algorithm(&attr, alg);
	status = psa_import_key(&attr, key, DASH_SEC_KEY_LEN, key_id);
	psa_reset_key_attributes(&attr);

	return (status == PSA_SUCCESS) ? 0 : -EIO;
}

/* Derive the responder's tx/rx keys and the confirmation key from the shared secret and a password
 */
static int derive_session_keys(const struct dash_sec_session *s, const uint8_t *password,
			       size_t password_len, uint8_t tx_key[DASH_SEC_KEY_LEN],
			       uint8_t rx_key[DASH_SEC_KEY_LEN],
			       uint8_t confirm_key[DASH_SEC_KEY_LEN])
{
	uint8_t salt[2 * DASH_SEC_NONCE_LEN];
	uint8_t ikm[sizeof(s->shared) + MAX_PASSWORD_LEN];
	int ret;

	if (password_len > MAX_PASSWORD_LEN) {
		return -EINVAL;
	}

	memcpy(salt, s->initiator_nonce, DASH_SEC_NONCE_LEN);
	memcpy(salt + DASH_SEC_NONCE_LEN, s->responder_nonce, DASH_SEC_NONCE_LEN);
	memcpy(ikm, s->shared, sizeof(s->shared));
	memcpy(ikm + sizeof(s->shared), password, password_len);

	size_t ikm_len = sizeof(s->shared) + password_len;

	/* Responder receives with the initiator-to-responder key and transmits with the other */
	ret = hkdf_sha256(salt, sizeof(salt), ikm, ikm_len, INFO_INIT_TO_RESP, rx_key);
	if (ret == 0) {
		ret = hkdf_sha256(salt, sizeof(salt), ikm, ikm_len, INFO_RESP_TO_INIT, tx_key);
	}
	if (ret == 0) {
		ret = hkdf_sha256(salt, sizeof(salt), ikm, ikm_len, INFO_CONFIRM, confirm_key);
	}

	secure_zero(ikm, sizeof(ikm));
	return ret;
}

/* Forget the handshake: its keys and secrets, not the keys in use */
static void handshake_reset(struct dash_sec_session *s)
{
	secure_zero(s->initiator_pub, sizeof(s->initiator_pub));
	secure_zero(s->responder_pub, sizeof(s->responder_pub));
	secure_zero(s->initiator_nonce, sizeof(s->initiator_nonce));
	secure_zero(s->responder_nonce, sizeof(s->responder_nonce));
	secure_zero(s->next_tx_key, sizeof(s->next_tx_key));
	secure_zero(s->next_rx_key, sizeof(s->next_rx_key));
	secure_zero(s->confirm_key, sizeof(s->confirm_key));
	secure_zero(s->shared, sizeof(s->shared));
	s->handshake = false;
}

/* Use the handshake's keys from now on, each direction's counter from 0 */
static void use_next_keys(struct dash_sec_session *s)
{
	memcpy(s->tx_key, s->next_tx_key, DASH_SEC_KEY_LEN);
	memcpy(s->rx_key, s->next_rx_key, DASH_SEC_KEY_LEN);
	s->tx_counter = 0;
	s->rx_counter = 0;
	s->keys_ready = true;
	s->rekeying = false;
}

/*
 * A CONNECT: a new key pair and nonce, and the handshake's keys from them. With keep (rekey) on an
 * authenticated session, the keys in use stay until the tag verifies; otherwise the session
 * starts afresh and uses the new keys at once, as BLE does.
 */
static int responder_connect(struct dash_sec_session *s, const char *nonce_b64, const char *pub_b64,
			     const uint8_t *password, size_t password_len,
			     const uint8_t *fixed_private, const uint8_t *fixed_nonce, bool keep,
			     char *out_nonce_b64, size_t out_nonce_b64_size, char *out_pub_b64,
			     size_t out_pub_b64_size)
{
	int ret;

	keep = keep && (s->auth_state == DASH_SEC_AUTHENTICATED);
	if (keep) {
		handshake_reset(s);
	} else {
		session_reset(s);
	}

	if (!nonce_b64 || !pub_b64 || strlen(nonce_b64) != DASH_SEC_NONCE_B64_LEN ||
	    strlen(pub_b64) != DASH_SEC_PUB_KEY_B64_LEN || password_len > MAX_PASSWORD_LEN) {
		ret = -EINVAL;
	} else if (b64_decode_exact(s->initiator_nonce, DASH_SEC_NONCE_LEN, nonce_b64,
				    DASH_SEC_NONCE_B64_LEN) ||
		   b64_decode_exact(s->initiator_pub, DASH_SEC_PUB_KEY_LEN, pub_b64,
				    DASH_SEC_PUB_KEY_B64_LEN)) {
		ret = -EINVAL;
	} else {
		ret = psa_crypto_init() == PSA_SUCCESS ? 0 : -EIO;
	}
	if (ret == 0) {
		if (fixed_nonce) {
			memcpy(s->responder_nonce, fixed_nonce, DASH_SEC_NONCE_LEN);
		} else if (psa_generate_random(s->responder_nonce, DASH_SEC_NONCE_LEN) !=
			   PSA_SUCCESS) {
			ret = -EIO;
		}
	}
	if (ret == 0) {
		/* The shared secret is kept until the tag is verified, so that
		 * alternative passwords can be tried (see dash_sec_verify_tag_b64_alt) */
		ret = x25519_exchange(fixed_private, s->initiator_pub, s->responder_pub, s->shared);
	}
	if (ret == 0) {
		ret = derive_session_keys(s, password, password_len, s->next_tx_key, s->next_rx_key,
					  s->confirm_key);
	}
	if (ret == 0) {
		if (b64_encode_str(out_nonce_b64, out_nonce_b64_size, s->responder_nonce,
				   DASH_SEC_NONCE_LEN, NULL) ||
		    b64_encode_str(out_pub_b64, out_pub_b64_size, s->responder_pub,
				   DASH_SEC_PUB_KEY_LEN, NULL)) {
			ret = -ENOMEM;
		}
	}

	if (ret == 0) {
		s->handshake = true;
		if (keep) {
			s->rekeying = true; // The keys in use stay until the tag verifies
		} else {
			use_next_keys(s); // BLE: ENC may come before the tag
		}
	} else {
		session_reset(s); // Even a kept session: a bad CONNECT ends it
	}
	return ret;
}

int dash_sec_responder_connect(struct dash_sec_session *s, const char *nonce_b64,
			       const char *pub_b64, const uint8_t *password, size_t password_len,
			       char *out_nonce_b64, size_t out_nonce_b64_size, char *out_pub_b64,
			       size_t out_pub_b64_size)
{
	k_mutex_lock(&dash_sec_mutex, K_FOREVER);
	int ret =
		responder_connect(s, nonce_b64, pub_b64, password, password_len, NULL, NULL, false,
				  out_nonce_b64, out_nonce_b64_size, out_pub_b64, out_pub_b64_size);
	k_mutex_unlock(&dash_sec_mutex);
	return ret;
}

int dash_sec_responder_rekey(struct dash_sec_session *s, const char *nonce_b64, const char *pub_b64,
			     const uint8_t *password, size_t password_len, char *out_nonce_b64,
			     size_t out_nonce_b64_size, char *out_pub_b64, size_t out_pub_b64_size)
{
	k_mutex_lock(&dash_sec_mutex, K_FOREVER);
	int ret =
		responder_connect(s, nonce_b64, pub_b64, password, password_len, NULL, NULL, true,
				  out_nonce_b64, out_nonce_b64_size, out_pub_b64, out_pub_b64_size);
	k_mutex_unlock(&dash_sec_mutex);
	return ret;
}

#ifdef DASH_SEC_TESTING
int dash_sec_responder_connect_fixed(struct dash_sec_session *s, const char *nonce_b64,
				     const char *pub_b64, const uint8_t *password,
				     size_t password_len, const uint8_t my_private[32],
				     const uint8_t my_nonce[DASH_SEC_NONCE_LEN],
				     char *out_nonce_b64, size_t out_nonce_b64_size,
				     char *out_pub_b64, size_t out_pub_b64_size)
{
	k_mutex_lock(&dash_sec_mutex, K_FOREVER);
	int ret = responder_connect(s, nonce_b64, pub_b64, password, password_len, my_private,
				    my_nonce, false, out_nonce_b64, out_nonce_b64_size, out_pub_b64,
				    out_pub_b64_size);
	k_mutex_unlock(&dash_sec_mutex);
	return ret;
}

int dash_sec_responder_rekey_fixed(struct dash_sec_session *s, const char *nonce_b64,
				   const char *pub_b64, const uint8_t *password,
				   size_t password_len, const uint8_t my_private[32],
				   const uint8_t my_nonce[DASH_SEC_NONCE_LEN], char *out_nonce_b64,
				   size_t out_nonce_b64_size, char *out_pub_b64,
				   size_t out_pub_b64_size)
{
	k_mutex_lock(&dash_sec_mutex, K_FOREVER);
	int ret = responder_connect(s, nonce_b64, pub_b64, password, password_len, my_private,
				    my_nonce, true, out_nonce_b64, out_nonce_b64_size, out_pub_b64,
				    out_pub_b64_size);
	k_mutex_unlock(&dash_sec_mutex);
	return ret;
}
#endif

/* Constant-time check of a confirmation tag against a confirmation key */
static bool tag_matches(const struct dash_sec_session *s,
			const uint8_t confirm_key[DASH_SEC_KEY_LEN],
			const uint8_t tag[CONFIRM_TAG_LEN])
{
	uint8_t transcript[2 * DASH_SEC_PUB_KEY_LEN + 2 * DASH_SEC_NONCE_LEN];
	psa_algorithm_t alg = PSA_ALG_HMAC(PSA_ALG_SHA_256);
	psa_key_id_t key_id = PSA_KEY_ID_NULL;
	bool ok = false;

	/* Both public keys, then both nonces, initiator's first */
	memcpy(transcript, s->initiator_pub, DASH_SEC_PUB_KEY_LEN);
	memcpy(transcript + DASH_SEC_PUB_KEY_LEN, s->responder_pub, DASH_SEC_PUB_KEY_LEN);
	memcpy(transcript + 2 * DASH_SEC_PUB_KEY_LEN, s->initiator_nonce, DASH_SEC_NONCE_LEN);
	memcpy(transcript + 2 * DASH_SEC_PUB_KEY_LEN + DASH_SEC_NONCE_LEN, s->responder_nonce,
	       DASH_SEC_NONCE_LEN);

	if (import_key(PSA_KEY_TYPE_HMAC, alg, PSA_KEY_USAGE_VERIFY_MESSAGE, confirm_key,
		       &key_id) == 0) {
		/* psa_mac_verify() compares in constant time */
		ok = (psa_mac_verify(key_id, alg, transcript, sizeof(transcript), tag,
				     CONFIRM_TAG_LEN) == PSA_SUCCESS);
		psa_destroy_key(key_id);
	}
	return ok;
}

bool dash_sec_verify_tag_b64_alt(struct dash_sec_session *s, const char *tag_b64,
				 const struct dash_sec_password *alt_passwords,
				 size_t num_alt_passwords, int *matched)
{
	uint8_t tag[CONFIRM_TAG_LEN];
	bool ok = false;
	bool alt = false;

	if (matched != NULL) {
		*matched = -1;
	}
	k_mutex_lock(&dash_sec_mutex, K_FOREVER);

	/* A repeated tag after the handshake is checked again, as BLE always did */
	if ((s->handshake || s->auth_state == DASH_SEC_AUTHENTICATED) && tag_b64 &&
	    strlen(tag_b64) == DASH_SEC_TAG_B64_LEN &&
	    b64_decode_exact(tag, sizeof(tag), tag_b64, DASH_SEC_TAG_B64_LEN) == 0) {
		ok = tag_matches(s, s->confirm_key, tag);

		/* Other passwords only during the handshake: the shared secret goes after it */
		for (size_t i = 0; !ok && s->handshake && alt_passwords && i < num_alt_passwords;
		     i++) {
			uint8_t tx_key[DASH_SEC_KEY_LEN];
			uint8_t rx_key[DASH_SEC_KEY_LEN];
			uint8_t confirm_key[DASH_SEC_KEY_LEN];

			if (derive_session_keys(s, alt_passwords[i].password, alt_passwords[i].len,
						tx_key, rx_key, confirm_key) == 0 &&
			    tag_matches(s, confirm_key, tag)) {
				memcpy(s->next_tx_key, tx_key, DASH_SEC_KEY_LEN);
				memcpy(s->next_rx_key, rx_key, DASH_SEC_KEY_LEN);
				memcpy(s->confirm_key, confirm_key, DASH_SEC_KEY_LEN);
				ok = true;
				alt = true;
				if (matched != NULL) {
					*matched = (int)i;
				}
			}
			secure_zero(tx_key, sizeof(tx_key));
			secure_zero(rx_key, sizeof(rx_key));
			secure_zero(confirm_key, sizeof(confirm_key));
		}
	}

	if (ok) {
		/* A new session (BLE) already uses the keys, unless an alternative password
		 * matched; a kept one (rekey) switches to them here */
		if (alt || s->rekeying) {
			use_next_keys(s);
		}
		/* The secret and the next keys are no longer needed; the transcript and
		 * confirmation key stay, for a repeated tag */
		secure_zero(s->shared, sizeof(s->shared));
		secure_zero(s->next_tx_key, sizeof(s->next_tx_key));
		secure_zero(s->next_rx_key, sizeof(s->next_rx_key));
		s->handshake = false;
		s->auth_state = DASH_SEC_AUTHENTICATED;
	} else {
		session_reset(s);
		s->auth_state = DASH_SEC_AUTH_FAIL;
	}

	k_mutex_unlock(&dash_sec_mutex);
	return ok;
}

bool dash_sec_verify_tag_b64(struct dash_sec_session *s, const char *tag_b64)
{
	return dash_sec_verify_tag_b64_alt(s, tag_b64, NULL, 0, NULL);
}

bool dash_sec_is_authenticated(struct dash_sec_session *s)
{
	k_mutex_lock(&dash_sec_mutex, K_FOREVER);
	bool authenticated = (s->auth_state == DASH_SEC_AUTHENTICATED);
	k_mutex_unlock(&dash_sec_mutex);
	return authenticated;
}

bool dash_sec_keys_ready(struct dash_sec_session *s)
{
	k_mutex_lock(&dash_sec_mutex, K_FOREVER);
	bool ready = s->keys_ready;
	k_mutex_unlock(&dash_sec_mutex);
	return ready;
}

static void build_gcm_nonce(uint8_t nonce[GCM_NONCE_LEN], uint64_t counter)
{
	memset(nonce, 0, 4);
	for (int i = 0; i < 8; i++) {
		nonce[4 + i] = (uint8_t)(counter >> (8 * (7 - i)));
	}
}

/* AAD is the readable prefix plus a newline: "\t<id>\tENC\t\n" */
static int build_aad(char *aad, size_t aad_size, const char *device_id, size_t device_id_len)
{
	int len = snprintf(aad, aad_size, "\t%.*s\tENC\t\n", (int)device_id_len, device_id);

	if (len < 0 || (size_t)len >= aad_size) {
		return -ENOMEM;
	}
	return len;
}

int dash_sec_encrypt_message_buf(struct dash_sec_session *s, const char *message,
				 size_t message_len, char *out, size_t out_size, uint8_t *work,
				 size_t work_size)
{
	/* Split "\t<id>\t<rest>\n" */
	if (!message || message_len < 2 || message[0] != '\t' || work_size < GCM_TAG_LEN) {
		return -EINVAL;
	}
	const char *id = message + 1;
	const char *id_end = memchr(id, '\t', message_len - 1);
	if (!id_end) {
		return -EINVAL;
	}
	size_t id_len = id_end - id;
	const char *rest = id_end + 1;
	size_t rest_len = message_len - (rest - message);
	if (rest_len > 0 && rest[rest_len - 1] == '\n') {
		rest_len--;
	}
	if (rest_len > work_size - GCM_TAG_LEN) {
		return -EMSGSIZE;
	}

	char aad[96];
	int aad_len = build_aad(aad, sizeof(aad), id, id_len);
	if (aad_len < 0) {
		return aad_len;
	}

	uint8_t *ct_and_tag = work;
	uint8_t nonce[GCM_NONCE_LEN];
	psa_key_id_t key_id = PSA_KEY_ID_NULL;
	size_t ct_len = 0;
	int ret;

	k_mutex_lock(&dash_sec_mutex, K_FOREVER);

	if (!s->keys_ready) {
		k_mutex_unlock(&dash_sec_mutex);
		return -ENOTCONN;
	}

	uint64_t counter = s->tx_counter;

	build_gcm_nonce(nonce, counter);
	ret = import_key(PSA_KEY_TYPE_AES, PSA_ALG_GCM, PSA_KEY_USAGE_ENCRYPT, s->tx_key, &key_id);
	if (ret == 0) {
		psa_status_t status =
			psa_aead_encrypt(key_id, PSA_ALG_GCM, nonce, sizeof(nonce),
					 (const uint8_t *)aad, aad_len, (const uint8_t *)rest,
					 rest_len, ct_and_tag, rest_len + GCM_TAG_LEN, &ct_len);
		psa_destroy_key(key_id);
		if (status != PSA_SUCCESS || ct_len != rest_len + GCM_TAG_LEN) {
			LOG_ERR("GCM encrypt failed: %d", status);
			ret = -EIO;
		}
	}
	if (ret == 0) {
		s->tx_counter++;
	}

	k_mutex_unlock(&dash_sec_mutex);

	if (ret != 0) {
		return ret;
	}

	/* "\t<id>\tENC\t" + counter + "\t" + tag + "\t" + cipher + "\n" */
	int len = snprintf(out, out_size, "\t%.*s\tENC\t%llu\t", (int)id_len, id,
			   (unsigned long long)counter);
	if (len < 0 || (size_t)len >= out_size) {
		ret = -ENOMEM;
		goto done;
	}
	size_t pos = len;
	size_t olen = 0;

	if (b64_encode_str(out + pos, out_size - pos, ct_and_tag + rest_len, GCM_TAG_LEN, &olen)) {
		ret = -ENOMEM;
		goto done;
	}
	pos += olen;
	if (pos + 1 >= out_size) {
		ret = -ENOMEM;
		goto done;
	}
	out[pos++] = '\t';
	if (rest_len > 0) {
		if (b64_encode_str(out + pos, out_size - pos, ct_and_tag, rest_len, &olen)) {
			ret = -ENOMEM;
			goto done;
		}
		pos += olen;
	}
	if (pos + 2 > out_size) {
		ret = -ENOMEM;
		goto done;
	}
	out[pos++] = '\n';
	out[pos] = '\0';
	ret = (int)pos;
done:
	secure_zero(ct_and_tag, rest_len + GCM_TAG_LEN);
	return ret;
}

int dash_sec_encrypt_message(struct dash_sec_session *s, const char *message, size_t message_len,
			     char *out, size_t out_size)
{
	uint8_t work[DASH_SEC_WORK_SIZE(DASH_SEC_MAX_PLAINTEXT_LEN)];

	return dash_sec_encrypt_message_buf(s, message, message_len, out, out_size, work,
					    sizeof(work));
}

static int parse_counter(const char *str, uint64_t *counter)
{
	size_t len = str ? strlen(str) : 0;

	if (len == 0 || len > MAX_COUNTER_DIGITS) {
		return -EINVAL;
	}
	uint64_t value = 0;
	for (size_t i = 0; i < len; i++) {
		if (str[i] < '0' || str[i] > '9') {
			return -EINVAL;
		}
		uint64_t digit = (uint64_t)(str[i] - '0');
		if (value > (UINT64_MAX - digit) / 10) {
			return -EINVAL;
		}
		value = value * 10 + digit;
	}
	*counter = value;
	return 0;
}

int dash_sec_decrypt_message_buf(struct dash_sec_session *s, const char *device_id,
				 const char *counter_str, const char *gcm_tag_b64,
				 const char *cipher_b64, char *out, size_t out_size, uint8_t *work,
				 size_t work_size)
{
	uint64_t counter;
	uint8_t *ct_and_tag = work;
	size_t cipher_len = 0;
	size_t plain_len = 0;
	char aad[96];

	if (!device_id || !gcm_tag_b64 || !cipher_b64 || work_size < GCM_TAG_LEN ||
	    parse_counter(counter_str, &counter) != 0) {
		return -EINVAL;
	}
	if (strlen(gcm_tag_b64) != DASH_SEC_GCM_TAG_B64_LEN) {
		return -EINVAL;
	}

	size_t cipher_b64_len = strlen(cipher_b64);
	if (cipher_b64_len > 0 && base64_decode(ct_and_tag, work_size - GCM_TAG_LEN, &cipher_len,
						(const uint8_t *)cipher_b64, cipher_b64_len) != 0) {
		return -EINVAL;
	}
	if (b64_decode_exact(ct_and_tag + cipher_len, GCM_TAG_LEN, gcm_tag_b64,
			     DASH_SEC_GCM_TAG_B64_LEN) != 0) {
		return -EINVAL;
	}

	/* The plaintext goes straight into out, after "\t<id>\t", with room for the "\n" */
	size_t id_len = strlen(device_id);
	size_t header_len = 1 + id_len + 1;
	if (header_len + cipher_len + 2 > out_size) {
		return -ENOMEM;
	}
	int aad_len = build_aad(aad, sizeof(aad), device_id, id_len);
	if (aad_len < 0) {
		return aad_len;
	}

	uint8_t nonce[GCM_NONCE_LEN];
	psa_key_id_t key_id = PSA_KEY_ID_NULL;
	uint8_t *plain = (uint8_t *)out + header_len;
	int ret;

	k_mutex_lock(&dash_sec_mutex, K_FOREVER);

	if (!s->keys_ready) {
		ret = -ENOTCONN;
	} else if (counter < s->rx_counter) {
		LOG_WRN("ENC replay rejected: counter %llu < %llu", (unsigned long long)counter,
			(unsigned long long)s->rx_counter);
		ret = -EALREADY;
	} else {
		build_gcm_nonce(nonce, counter);
		ret = import_key(PSA_KEY_TYPE_AES, PSA_ALG_GCM, PSA_KEY_USAGE_DECRYPT, s->rx_key,
				 &key_id);
		if (ret == 0) {
			psa_status_t status = psa_aead_decrypt(
				key_id, PSA_ALG_GCM, nonce, sizeof(nonce), (const uint8_t *)aad,
				aad_len, ct_and_tag, cipher_len + GCM_TAG_LEN, plain,
				out_size - header_len - 2, &plain_len);
			psa_destroy_key(key_id);
			ret = (status == PSA_SUCCESS) ? 0 : -EBADMSG;
		}
		if (ret == 0) {
			s->rx_counter = counter + 1;
		}
	}

	k_mutex_unlock(&dash_sec_mutex);

	if (ret == 0) {
		/* "\t<id>\t" + plaintext + "\n" */
		out[0] = '\t';
		memcpy(out + 1, device_id, id_len);
		out[1 + id_len] = '\t';
		out[header_len + plain_len] = '\n';
		out[header_len + plain_len + 1] = '\0';
		ret = (int)(header_len + plain_len + 1);
	} else {
		secure_zero(plain, out_size - header_len);
	}
	secure_zero(ct_and_tag, cipher_len + GCM_TAG_LEN);
	return ret;
}

int dash_sec_decrypt_message(struct dash_sec_session *s, const char *device_id,
			     const char *counter_str, const char *gcm_tag_b64,
			     const char *cipher_b64, char *out, size_t out_size)
{
	uint8_t work[DASH_SEC_WORK_SIZE(DASH_SEC_MAX_PLAINTEXT_LEN)];

	return dash_sec_decrypt_message_buf(s, device_id, counter_str, gcm_tag_b64, cipher_b64, out,
					    out_size, work, sizeof(work));
}
