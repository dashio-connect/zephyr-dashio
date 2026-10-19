/*
 * Host test for src/dashio_ble_security.c against the test vectors in
 * the DashIO BLE security protocol's spec (section 9). Run with ./run.sh.
 *
 * The device (responder) side is driven with the spec's fixed private key
 * and nonce, and the app (initiator) messages come straight from the spec.
 */
#include <dashio_ble_security.h>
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
		CHECK(!dash_sec_verify_tag_b64_alt(&s, tag, alts, 1)); /* previous only: no match */
		r = dash_sec_responder_connect_fixed(&s, nI, pI, (const uint8_t *)"current-key", 11, dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
		CHECK(dash_sec_verify_tag_b64_alt(&s, tag, alts, 2));
		CHECK(dash_sec_is_authenticated(&s));
		CHECK(memcmp(s.tx_key, want.tx_key, 32) == 0 && memcmp(s.rx_key, want.rx_key, 32) == 0);
		static const uint8_t zero[32];
		CHECK(memcmp(s.shared, zero, 32) == 0); /* shared secret wiped after verification */

		/* The primary password still wins when the tag was made with it */
		r = dash_sec_responder_connect_fixed(&s, nI, pI, (const uint8_t *)pend, strlen(pend), dev_priv, dev_nonce, n64, sizeof n64, p64, sizeof p64);
		CHECK(r == 0 && dash_sec_verify_tag_b64_alt(&s, tag, alts, 1));
	}

	printf("%s: %d failure(s)\n", fails ? "FAILED" : "PASSED", fails);
	return fails != 0;
}
