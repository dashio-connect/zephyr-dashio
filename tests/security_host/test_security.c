/*
 * Host test for src/security/dashio_security.c against the test vectors in
 * the DashIO BLE security protocol's spec (section 9). Run with ./run.sh.
 *
 * The device (responder) side is driven with the spec's fixed private key
 * and nonce, and the app (initiator) messages come straight from the spec.
 */
#include <dashio_security.h>
#include <mbedtls/base64.h>
#include <psa/crypto.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } else { printf("ok   %s\n", #c); } } while (0)

static void hex(const char *h, uint8_t *out, size_t n) { for (size_t i = 0; i < n; i++) sscanf(h + 2 * i, "%2hhx", &out[i]); }

/* What the app sends as SEC TAG: HMAC-SHA256(k_confirm, pubI || pubR || nonceI || nonceR), base64 */
static void app_tag_b64(const struct dash_sec_session *s, char out[45])
{
	uint8_t transcript[96], mac[32];
	size_t mac_len = 0, olen = 0;
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t key;
	memcpy(transcript, s->initiator_pub, 32);
	memcpy(transcript + 32, s->responder_pub, 32);
	memcpy(transcript + 64, s->initiator_nonce, 16);
	memcpy(transcript + 80, s->responder_nonce, 16);
	psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
	psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
	psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));
	psa_import_key(&attr, s->confirm_key, 32, &key);
	psa_mac_compute(key, PSA_ALG_HMAC(PSA_ALG_SHA_256), transcript, sizeof transcript, mac, sizeof mac, &mac_len);
	psa_destroy_key(key);
	mbedtls_base64_encode((unsigned char *)out, 45, &olen, mac, sizeof mac);
}

int main(void)
{
	const uint8_t pw[] = DASH_SEC_DEFAULT_KEY;
	uint8_t dev_priv[32], dev_nonce[16], k_i2r[32], k_r2i[32], k_conf[32];
	hex("8182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0", dev_priv, 32);
	hex("505152535455565758595a5b5c5d5e5f", dev_nonce, 16);
	hex("4fcbbdd9c81c20cd0098113c015b3b5ef71dc3a9127571aed6c9ba8ff37adafe", k_i2r, 32);
	hex("b71e3a743f69b1728328a0d7e47cc012a18d2083c2f3474b7288c253ad41d07e", k_r2i, 32);
	hex("19d0ab15525e6c223d06ea71178a7d8c649336ed209b122319ec8325b53ed88a", k_conf, 32);

	struct dash_sec_session s;
	char n64[25], p64[45], out[512];
	dash_sec_reset(&s);

	/* Bad CONNECT lengths */
	CHECK(dash_sec_responder_connect(&s, "short", "QEFC", pw, DASH_SEC_DEFAULT_KEY_LEN, n64, sizeof n64, p64, sizeof p64) == -EINVAL);
	CHECK(dash_sec_responder_connect(&s, "!!!!!!!!!!!!!!!!!!!!!!!!", "B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=", pw, 11, n64, sizeof n64, p64, sizeof p64) == -EINVAL);

	/* Handshake with spec vectors */
	int r = dash_sec_responder_connect_fixed(&s, "QEFCQ0RFRkdISUpLTE1OTw==", "B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=", pw, DASH_SEC_DEFAULT_KEY_LEN,
						 dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
	CHECK(r == 0);
	CHECK(strcmp(n64, "UFFSU1RVVldYWVpbXF1eXw==") == 0);
	CHECK(strcmp(p64, "iDGGuAC0HVzwQpaV2ps8xPMo680YSm5IL6V4wQPwbHc=") == 0);
	CHECK(memcmp(s.rx_key, k_i2r, 32) == 0);
	CHECK(memcmp(s.tx_key, k_r2i, 32) == 0);
	CHECK(memcmp(s.confirm_key, k_conf, 32) == 0);
	CHECK(dash_sec_keys_ready(&s) && !dash_sec_is_authenticated(&s));

	CHECK(dash_sec_verify_tag_b64(&s, "D7F64eNhS6fbpipod9Ku0UtkQ6NRHHRSpoyL8uvteG4="));
	CHECK(dash_sec_is_authenticated(&s));

	/* app -> dev ENC */
	r = dash_sec_decrypt_message(&s, "AA:BB:CC:DD:EE:FF", "0", "WZt/TqRSzY/PQp8Qt1Yn5g==", "dMQILxpYQyRoUqYHOvh56S+BmXMGJw==", out, sizeof out);
	CHECK(r > 0 && strcmp(out, "\tAA:BB:CC:DD:EE:FF\tWIFI\tMySSID\tMyPassword\n") == 0);
	CHECK(dash_sec_decrypt_message(&s, "AA:BB:CC:DD:EE:FF", "0", "WZt/TqRSzY/PQp8Qt1Yn5g==", "dMQILxpYQyRoUqYHOvh56S+BmXMGJw==", out, sizeof out) == -EALREADY);

	/* dev -> app ENC */
	const char *m = "\tAA:BB:CC:DD:EE:FF\tWIFI\n";
	r = dash_sec_encrypt_message(&s, m, strlen(m), out, sizeof out);
	CHECK(r > 0 && strcmp(out, "\tAA:BB:CC:DD:EE:FF\tENC\t0\tJNAuplNPKbs5WVFBXjhXaQ==\trtJu/A==\n") == 0);
	CHECK(s.tx_counter == 1);

	/* Round trip through a mirrored (initiator) session, at the 200 byte limit */
	struct dash_sec_session app = s;
	memcpy(app.tx_key, s.rx_key, 32); memcpy(app.rx_key, s.tx_key, 32);
	app.rx_counter = s.tx_counter; app.tx_counter = 5; /* gap allowed */
	char big[260] = "\tDEV1\t"; memset(big + 6, 'x', 200); strcpy(big + 206, "\n");
	char enc[512], f[6][300]; 
	r = dash_sec_encrypt_message(&app, big, strlen(big), enc, sizeof enc);
	CHECK(r > 0);
	CHECK(sscanf(enc, "\t%299[^\t]\t%299[^\t]\t%299[^\t]\t%299[^\t]\t%299[^\n]", f[0], f[1], f[2], f[3], f[4]) == 5);
	CHECK(strcmp(f[2], "5") == 0);
	r = dash_sec_decrypt_message(&s, f[0], f[2], f[3], f[4], out, sizeof out);
	CHECK(r == (int)strlen(big) && strcmp(out, big) == 0);
	CHECK(s.rx_counter == 6);
	big[206] = 'x'; strcpy(big + 207, "\n");
	CHECK(dash_sec_encrypt_message(&app, big, strlen(big), enc, sizeof enc) == -EMSGSIZE);

	/* Tamper: flip a ciphertext char, wrong device ID (AAD) */
	strcpy(big + 206, "\n");
	r = dash_sec_encrypt_message(&app, big, strlen(big), enc, sizeof enc);
	sscanf(enc, "\t%299[^\t]\t%299[^\t]\t%299[^\t]\t%299[^\t]\t%299[^\n]", f[0], f[1], f[2], f[3], f[4]);
	CHECK(dash_sec_decrypt_message(&s, "DEV2", f[2], f[3], f[4], out, sizeof out) == -EBADMSG);
	f[4][10] = (f[4][10] == 'A') ? 'B' : 'A';
	CHECK(dash_sec_decrypt_message(&s, f[0], f[2], f[3], f[4], out, sizeof out) == -EBADMSG);
	CHECK(dash_sec_decrypt_message(&s, f[0], "12x", f[3], f[4], out, sizeof out) == -EINVAL);
	CHECK(dash_sec_decrypt_message(&s, f[0], "99999999999999999999", f[3], f[4], out, sizeof out) == -EINVAL);

	/* Wrong tag: resets and fails */
	r = dash_sec_responder_connect_fixed(&s, "QEFCQ0RFRkdISUpLTE1OTw==", "B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=", pw, 11, dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
	CHECK(r == 0);
	CHECK(!dash_sec_verify_tag_b64(&s, "E7F64eNhS6fbpipod9Ku0UtkQ6NRHHRSpoyL8uvteG4="));
	CHECK(s.auth_state == DASH_SEC_AUTH_FAIL && !s.keys_ready);
	CHECK(dash_sec_encrypt_message(&s, m, strlen(m), out, sizeof out) == -ENOTCONN);

	/* Wrong password: tag doesn't verify */
	r = dash_sec_responder_connect_fixed(&s, "QEFCQ0RFRkdISUpLTE1OTw==", "B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=", (const uint8_t *)"WRONG", 5, dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
	CHECK(r == 0 && !dash_sec_verify_tag_b64(&s, "D7F64eNhS6fbpipod9Ku0UtkQ6NRHHRSpoyL8uvteG4="));

	/* Random key path works and differs */
	r = dash_sec_responder_connect(&s, "QEFCQ0RFRkdISUpLTE1OTw==", "B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=", pw, 11, n64, sizeof n64, p64, sizeof p64);
	CHECK(r == 0 && strlen(n64) == 24 && strlen(p64) == 44 && strcmp(p64, "iDGGuAC0HVzwQpaV2ps8xPMo680YSm5IL6V4wQPwbHc=") != 0);


	/* S2: tag made with an alternative password is accepted and the keys switch to it */
	{
		const char *nI = "QEFCQ0RFRkdISUpLTE1OTw==", *pI = "B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=";
		const char *prev = "cHJldmlvdXMta2V5LXByZXZpb3VzLWtleS1wcmV2aW91cw==";
		const char *pend = "cGVuZGluZy1rZXktcGVuZGluZy1rZXktcGVuZGluZy1rZQ==";
		struct dash_sec_session want;
		char tag[45];
		r = dash_sec_responder_connect_fixed(&want, nI, pI, (const uint8_t *)pend, strlen(pend), dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
		CHECK(r == 0);
		app_tag_b64(&want, tag);

		struct dash_sec_password alts[] = {{(const uint8_t *)prev, strlen(prev)}, {(const uint8_t *)pend, strlen(pend)}};
		r = dash_sec_responder_connect_fixed(&s, nI, pI, (const uint8_t *)"current-key", 11, dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
		CHECK(r == 0 && memcmp(s.tx_key, want.tx_key, 32) != 0);
		CHECK(!dash_sec_verify_tag_b64_alt(&s, tag, alts, 1, NULL)); /* previous only: no match */
		r = dash_sec_responder_connect_fixed(&s, nI, pI, (const uint8_t *)"current-key", 11, dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
		int matched = 99;
		CHECK(dash_sec_verify_tag_b64_alt(&s, tag, alts, 2, &matched));
		CHECK(matched == 1); /* the pending key, an NFC tap's key the same way */
		CHECK(dash_sec_is_authenticated(&s));
		CHECK(memcmp(s.tx_key, want.tx_key, 32) == 0 && memcmp(s.rx_key, want.rx_key, 32) == 0);
		/* A repeated tag still verifies, and leaves the keys and counters */
		s.tx_counter = 3;
		CHECK(dash_sec_verify_tag_b64_alt(&s, tag, alts, 2, NULL));
		CHECK(s.tx_counter == 3 && memcmp(s.tx_key, want.tx_key, 32) == 0);
		static const uint8_t zero[32];
		CHECK(memcmp(s.shared, zero, 32) == 0); /* shared secret wiped after verification */

		/* The primary password still wins when the tag was made with it */
		r = dash_sec_responder_connect_fixed(&s, nI, pI, (const uint8_t *)pend, strlen(pend), dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
		matched = 99;
		CHECK(r == 0 && dash_sec_verify_tag_b64_alt(&s, tag, alts, 1, &matched));
		CHECK(matched == -1);
	}

	/* TCP's rekey: an authenticated session keeps its keys until the new handshake's tag */
	{
		const char *nI = "QEFCQ0RFRkdISUpLTE1OTw==", *pI = "B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=";
		uint8_t nonce2[16];
		struct dash_sec_session want;
		char tag[45];

		memset(nonce2, 0x77, sizeof nonce2);
		/* Unauthenticated: as a CONNECT, the keys in use at once */
		dash_sec_reset(&s);
		r = dash_sec_responder_rekey_fixed(&s, nI, pI, pw, 11, dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
		CHECK(r == 0 && s.keys_ready && !s.rekeying && !dash_sec_is_authenticated(&s));
		CHECK(dash_sec_verify_tag_b64(&s, "D7F64eNhS6fbpipod9Ku0UtkQ6NRHHRSpoyL8uvteG4="));
		CHECK(dash_sec_encrypt_message(&s, m, strlen(m), out, sizeof out) > 0 && s.tx_counter == 1);

		uint8_t old_tx[32], old_rx[32];
		memcpy(old_tx, s.tx_key, 32); memcpy(old_rx, s.rx_key, 32);
		r = dash_sec_responder_connect_fixed(&want, nI, pI, pw, 11, dev_priv, nonce2, n64, sizeof n64, p64, sizeof p64);
		CHECK(r == 0);
		app_tag_b64(&want, tag);

		/* Authenticated: old keys and counters stay through the handshake */
		r = dash_sec_responder_rekey_fixed(&s, nI, pI, pw, 11, dev_priv, nonce2, n64, sizeof n64, p64, sizeof p64);
		CHECK(r == 0 && s.rekeying && dash_sec_is_authenticated(&s));
		CHECK(memcmp(s.tx_key, old_tx, 32) == 0 && memcmp(s.rx_key, old_rx, 32) == 0);
		CHECK(dash_sec_encrypt_message(&s, m, strlen(m), out, sizeof out) > 0 && s.tx_counter == 2);
		CHECK(dash_sec_verify_tag_b64(&s, tag));
		CHECK(dash_sec_is_authenticated(&s) && !s.rekeying && s.tx_counter == 0 && s.rx_counter == 0);
		CHECK(memcmp(s.tx_key, want.tx_key, 32) == 0 && memcmp(s.rx_key, want.rx_key, 32) == 0);

		/* A wrong tag on a rekey ends the session */
		r = dash_sec_responder_rekey_fixed(&s, nI, pI, pw, 11, dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
		CHECK(r == 0 && !dash_sec_verify_tag_b64(&s, tag));
		CHECK(s.auth_state == DASH_SEC_AUTH_FAIL && !s.keys_ready);

		/* So does a bad CONNECT */
		r = dash_sec_responder_rekey_fixed(&s, nI, pI, pw, 11, dev_priv, nonce2, n64, sizeof n64, p64, sizeof p64);
		CHECK(r == 0 && dash_sec_verify_tag_b64(&s, tag));
		CHECK(dash_sec_responder_rekey(&s, "short", pI, pw, 11, n64, sizeof n64, p64, sizeof p64) == -EINVAL);
		CHECK(!dash_sec_is_authenticated(&s) && !s.keys_ready);
	}

	/* Longer messages with the caller's work space, as TCP sends */
	{
		enum { LEN = 3000 };
		static char long_msg[LEN + 16], long_enc[DASH_SEC_ENC_MSG_SIZE(LEN)], long_out[LEN + 32];
		static uint8_t work[DASH_SEC_WORK_SIZE(LEN)];
		static char fl[5][DASH_SEC_ENC_MSG_SIZE(LEN)];

		r = dash_sec_responder_connect_fixed(&s, "QEFCQ0RFRkdISUpLTE1OTw==", "B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=", pw, 11, dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
		CHECK(r == 0 && dash_sec_verify_tag_b64(&s, "D7F64eNhS6fbpipod9Ku0UtkQ6NRHHRSpoyL8uvteG4="));
		struct dash_sec_session peer = s;
		memcpy(peer.tx_key, s.rx_key, 32); memcpy(peer.rx_key, s.tx_key, 32);

		strcpy(long_msg, "\tDEV1\t");
		for (int i = 0; i < LEN; i++) long_msg[6 + i] = 'a' + i % 26;
		strcpy(long_msg + 6 + LEN, "\n");
		r = dash_sec_encrypt_message_buf(&peer, long_msg, strlen(long_msg), long_enc, sizeof long_enc, work, sizeof work);
		CHECK(r > 0 && r < (int)sizeof long_enc);
		CHECK(sscanf(long_enc, "\t%[^\t]\t%[^\t]\t%[^\t]\t%[^\t]\t%[^\n]", fl[0], fl[1], fl[2], fl[3], fl[4]) == 5);
		r = dash_sec_decrypt_message_buf(&s, fl[0], fl[2], fl[3], fl[4], long_out, sizeof long_out, work, sizeof work);
		CHECK(r == (int)strlen(long_msg) && strcmp(long_out, long_msg) == 0);

		/* Too long for the work space, or for out */
		CHECK(dash_sec_encrypt_message_buf(&peer, long_msg, strlen(long_msg), long_enc, sizeof long_enc, work, sizeof work - 1) == -EMSGSIZE);
		CHECK(dash_sec_encrypt_message_buf(&peer, long_msg, strlen(long_msg), long_enc, 100, work, sizeof work) == -ENOMEM);
		r = dash_sec_encrypt_message_buf(&peer, long_msg, strlen(long_msg), long_enc, sizeof long_enc, work, sizeof work);
		sscanf(long_enc, "\t%[^\t]\t%[^\t]\t%[^\t]\t%[^\t]\t%[^\n]", fl[0], fl[1], fl[2], fl[3], fl[4]);
		CHECK(dash_sec_decrypt_message_buf(&s, fl[0], fl[2], fl[3], fl[4], long_out, LEN, work, sizeof work) == -ENOMEM);
		CHECK(dash_sec_decrypt_message_buf(&s, fl[0], fl[2], fl[3], fl[4], long_out, sizeof long_out, work, LEN) == -EINVAL);
		CHECK(dash_sec_decrypt_message_buf(&s, fl[0], fl[2], fl[3], fl[4], long_out, sizeof long_out, work, sizeof work) > 0);
	}

	/* The initiator, against the same vectors from the app's side */
	{
		uint8_t app_priv[32], app_nonce[16], nonce_i[16], pub_i[32], want_pub[32];
		uint8_t tag[32], want_tag[32];
		size_t olen;
		struct dash_sec_session app, dev;

		hex("0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20", app_priv,
		    32);
		hex("404142434445464748494a4b4c4d4e4f", app_nonce, 16);
		mbedtls_base64_decode(
			want_pub, 32, &olen,
			(const unsigned char *)"B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=", 44);
		mbedtls_base64_decode(
			want_tag, 32, &olen,
			(const unsigned char *)"D7F64eNhS6fbpipod9Ku0UtkQ6NRHHRSpoyL8uvteG4=", 44);

		dash_sec_reset(&app);
		CHECK(dash_sec_initiator_finish(&app, dev_nonce, want_pub, pw, 11, tag) ==
		      -EINVAL); /* no start */
		r = dash_sec_initiator_start_fixed(&app, app_priv, app_nonce, nonce_i, pub_i);
		CHECK(r == 0 && memcmp(nonce_i, app_nonce, 16) == 0 &&
		      memcmp(pub_i, want_pub, 32) == 0);
		CHECK(!dash_sec_keys_ready(&app));
		/* The device's reply, from the spec: its nonce, and its public key from its private
		 * key */
		r = dash_sec_responder_connect_fixed(
			&dev, "QEFCQ0RFRkdISUpLTE1OTw==",
			"B6N8vBQgk8i3VdwbEOhstCY3StFqqFPtC9/AsrhtHHw=", pw, 11, dev_priv, dev_nonce,
			n64, sizeof n64, p64, sizeof p64);
		CHECK(r == 0);
		r = dash_sec_initiator_finish(&app, dev.responder_nonce, dev.responder_pub, pw,
					      DASH_SEC_DEFAULT_KEY_LEN, tag);
		CHECK(r == 0 && memcmp(tag, want_tag, 32) == 0);
		CHECK(memcmp(app.tx_key, k_i2r, 32) == 0 && memcmp(app.rx_key, k_r2i, 32) == 0);
		static const uint8_t zero[32];
		CHECK(memcmp(app.initiator_private, zero, 32) == 0 &&
		      memcmp(app.shared, zero, 32) == 0);
		CHECK(dash_sec_keys_ready(&app) && !dash_sec_is_authenticated(&app));
		CHECK(!dash_sec_verify_tag_alt(&app, tag, NULL, 0,
					       NULL)); /* an initiator checks no tag */
		CHECK(dash_sec_keys_ready(&app));      /* and keeps its keys */

		/* app -> dev ENC, as the spec's vector, in text and in bytes */
		const char *wifi = "\tAA:BB:CC:DD:EE:FF\tWIFI\tMySSID\tMyPassword\n";
		struct dash_sec_session app2 = app;
		r = dash_sec_encrypt_message(&app, wifi, strlen(wifi), out, sizeof out);
		CHECK(r > 0 &&
		      strcmp(out, "\tAA:BB:CC:DD:EE:FF\tENC\t0\tWZt/TqRSzY/"
				  "PQp8Qt1Yn5g==\tdMQILxpYQyRoUqYHOvh56S+BmXMGJw==\n") == 0);

		uint8_t aad[64], cipher[64], gcm[16], want_c[32], want_g[16], plain[64];
		uint64_t ctr = 99;
		int aad_len = dash_sec_aad("AA:BB:CC:DD:EE:FF", aad, sizeof aad);
		CHECK(aad_len == 24 && memcmp(aad, "\tAA:BB:CC:DD:EE:FF\tENC\t\n", 24) == 0);
		uint8_t small[10];
		CHECK(dash_sec_aad("AA:BB:CC:DD:EE:FF", small, sizeof small) == -ENOMEM);
		const char *wifi_plain = "WIFI\tMySSID\tMyPassword";
		CHECK(dash_sec_encrypt_bytes(&app2, aad, aad_len, (const uint8_t *)wifi_plain,
					     strlen(wifi_plain), cipher, gcm, &ctr) == 0);
		mbedtls_base64_decode(
			want_c, sizeof want_c, &olen,
			(const unsigned char *)"dMQILxpYQyRoUqYHOvh56S+BmXMGJw==", 32);
		mbedtls_base64_decode(want_g, 16, &olen,
				      (const unsigned char *)"WZt/TqRSzY/PQp8Qt1Yn5g==", 24);
		CHECK(ctr == 0 && memcmp(cipher, want_c, strlen(wifi_plain)) == 0 &&
		      memcmp(gcm, want_g, 16) == 0);

		/* dev -> app ENC: the spec's vector decrypts, which authenticates the initiator */
		r = dash_sec_decrypt_message(&app, "AA:BB:CC:DD:EE:FF", "0",
					     "JNAuplNPKbs5WVFBXjhXaQ==", "rtJu/A==", out,
					     sizeof out);
		CHECK(r > 0 && strcmp(out, "\tAA:BB:CC:DD:EE:FF\tWIFI\n") == 0);
		CHECK(dash_sec_is_authenticated(&app));
		uint8_t c4[4], g4[16];
		mbedtls_base64_decode(c4, 4, &olen, (const unsigned char *)"rtJu/A==", 8);
		mbedtls_base64_decode(g4, 16, &olen,
				      (const unsigned char *)"JNAuplNPKbs5WVFBXjhXaQ==", 24);
		CHECK(!dash_sec_is_authenticated(&app2));
		CHECK(dash_sec_decrypt_bytes(&app2, aad, aad_len, 0, g4, c4, 4, plain) == 4 &&
		      memcmp(plain, "WIFI", 4) == 0);
		CHECK(dash_sec_is_authenticated(&app2));
		CHECK(dash_sec_decrypt_bytes(&app2, aad, aad_len, 0, g4, c4, 4, plain) ==
		      -EALREADY);
	}

	/* A handshake in bytes between two devices: random keys, the right and a wrong password */
	{
		struct dash_sec_session ini, resp;
		uint8_t nonce_i[16], pub_i[32], nonce_r[16], pub_r[32], tag[32];
		const uint8_t code[] = "INSTALL-CODE-1234";
		uint8_t aad[64], plain[40], cipher[40], gcm[16], back[40];
		uint64_t ctr;
		int aad_len = dash_sec_aad("NEWDEV", aad, sizeof aad);

		CHECK(dash_sec_initiator_start(&ini, nonce_i, pub_i) == 0);
		CHECK(dash_sec_responder_connect_bin(&resp, nonce_i, pub_i, code, sizeof code - 1,
						     nonce_r, pub_r) == 0);
		CHECK(dash_sec_initiator_finish(&ini, nonce_r, pub_r, code, sizeof code - 1, tag) ==
		      0);
		CHECK(dash_sec_verify_tag_alt(&resp, tag, NULL, 0, NULL) &&
		      dash_sec_is_authenticated(&resp));

		/* The bus key, initiator to responder, and the reply */
		for (int i = 0; i < 33; i++) {
			plain[i] = (uint8_t)(i * 7);
		}
		CHECK(dash_sec_encrypt_bytes(&ini, aad, aad_len, plain, 33, cipher, gcm, &ctr) ==
			      0 &&
		      ctr == 0);
		CHECK(memcmp(cipher, plain, 33) != 0);
		CHECK(dash_sec_decrypt_bytes(&resp, aad, aad_len, ctr, gcm, cipher, 33, back) ==
			      33 &&
		      memcmp(back, plain, 33) == 0);
		CHECK(dash_sec_decrypt_bytes(&resp, aad, aad_len, ctr, gcm, cipher, 33, back) ==
		      -EALREADY); /* replay */
		CHECK(!dash_sec_is_authenticated(&ini));
		CHECK(dash_sec_encrypt_bytes(&resp, aad, aad_len, plain, 1, cipher, gcm, &ctr) ==
			      0 &&
		      ctr == 0);
		/* Tampered, wrong additional data, wrong counter: nothing of it comes out */
		cipher[0] ^= 1;
		memset(back, 0x55, sizeof back);
		CHECK(dash_sec_decrypt_bytes(&ini, aad, aad_len, ctr, gcm, cipher, 1, back) ==
			      -EBADMSG &&
		      back[0] == 0);
		cipher[0] ^= 1;
		CHECK(dash_sec_decrypt_bytes(&ini, aad, aad_len - 1, ctr, gcm, cipher, 1, back) ==
		      -EBADMSG);
		CHECK(dash_sec_decrypt_bytes(&ini, aad, aad_len, ctr + 1, gcm, cipher, 1, back) ==
		      -EBADMSG);
		CHECK(!dash_sec_is_authenticated(&ini));
		CHECK(dash_sec_decrypt_bytes(&ini, aad, aad_len, ctr, gcm, cipher, 1, back) == 1 &&
		      back[0] == plain[0]);
		CHECK(dash_sec_is_authenticated(&ini));
		/* No plaintext at all: the tag still covers the additional data */
		CHECK(dash_sec_encrypt_bytes(&ini, aad, aad_len, NULL, 0, NULL, gcm, &ctr) == 0 &&
		      ctr == 1);
		CHECK(dash_sec_decrypt_bytes(&resp, aad, aad_len, ctr, gcm, NULL, 0, NULL) == 0);
		CHECK(dash_sec_encrypt_bytes(&ini, NULL, 0, plain, 4, NULL, gcm, &ctr) == -EINVAL);

		/* A wrong password: the tag fails, and the responder has no session */
		CHECK(dash_sec_initiator_start(&ini, nonce_i, pub_i) == 0);
		CHECK(dash_sec_responder_connect_bin(&resp, nonce_i, pub_i, code, sizeof code - 1,
						     nonce_r, pub_r) == 0);
		CHECK(dash_sec_initiator_finish(&ini, nonce_r, pub_r, (const uint8_t *)"GUESS", 5,
						tag) == 0);
		CHECK(!dash_sec_verify_tag_alt(&resp, tag, NULL, 0, NULL));
		CHECK(resp.auth_state == DASH_SEC_AUTH_FAIL && !dash_sec_keys_ready(&resp));
		CHECK(!dash_sec_verify_tag_alt(&resp, NULL, NULL, 0, NULL));
		/* And the initiator's keys don't open what a responder with the right ones would
		 * send */
		struct dash_sec_session right;
		uint8_t n2[16], p2[32];
		CHECK(dash_sec_initiator_start(&ini, nonce_i, pub_i) == 0);
		CHECK(dash_sec_responder_connect_bin(&right, nonce_i, pub_i, code, sizeof code - 1,
						     n2, p2) == 0);
		CHECK(dash_sec_initiator_finish(&ini, n2, p2, (const uint8_t *)"GUESS", 5, tag) ==
		      0);
		CHECK(dash_sec_encrypt_bytes(&right, aad, aad_len, plain, 8, cipher, gcm, &ctr) ==
		      0);
		CHECK(dash_sec_decrypt_bytes(&ini, aad, aad_len, ctr, gcm, cipher, 8, back) ==
		      -EBADMSG);
		CHECK(!dash_sec_is_authenticated(&ini));
	}

	printf("%s: %d failure(s)\n", fails ? "FAILED" : "PASSED", fails);
	return fails != 0;
}
