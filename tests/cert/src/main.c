/*
 * The certificate module (src/cert/dashio_cert.c) against real PSA storage and Mbed TLS: the test
 * is its own CA, issuing certificates for the requests the module makes.
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#define MBEDTLS_ALLOW_PRIVATE_ACCESS

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/base64.h>
#include <zephyr/ztest.h>

#include <psa/crypto.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/x509_csr.h>

#include <dashio_cert.h>
#include <dashio_server_ca.h>

#define DEVICE_ID "0a1b2c3d6790"
#define CN        "d-" DEVICE_ID
#define KEY_SLOT0 0x0da50000 // The module's key IDs
#define KEY_SLOT1 0x0da50001

static psa_key_id_t ca_key;
static uint8_t csr[600];
static uint8_t crt[1024];

/* A P-256 key pair in RAM, for the test CA and for certificates for keys that aren't the device's */
static psa_key_id_t make_volatile_key(void)
{
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t id;

	psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&attr, 256);
	psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_SIGN_MESSAGE);
	psa_set_key_algorithm(&attr, MBEDTLS_PK_ALG_ECDSA(PSA_ALG_ANY_HASH));
	zassert_equal(psa_generate_key(&attr, &id), PSA_SUCCESS);
	return id;
}

/* A certificate signed by the test CA for @subject_key, naming @cn; returns its length */
static size_t issue(mbedtls_pk_context *subject_key, const char *cn, const uint8_t *serial,
		    size_t serial_len, uint8_t *out, size_t size)
{
	mbedtls_x509write_cert w;
	mbedtls_pk_context issuer;
	char subject[64];
	int ret;

	snprintk(subject, sizeof(subject), "CN=%s", cn);
	mbedtls_pk_init(&issuer);
	zassert_ok(mbedtls_pk_wrap_psa(&issuer, ca_key));
	mbedtls_x509write_crt_init(&w);
	mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
	zassert_ok(mbedtls_x509write_crt_set_serial_raw(&w, (unsigned char *)serial, serial_len));
	zassert_ok(mbedtls_x509write_crt_set_validity(&w, "20261105000000", "20311105000000"));
	zassert_ok(mbedtls_x509write_crt_set_issuer_name(&w, "CN=Test Device CA"));
	zassert_ok(mbedtls_x509write_crt_set_subject_name(&w, subject));
	mbedtls_x509write_crt_set_subject_key(&w, subject_key);
	mbedtls_x509write_crt_set_issuer_key(&w, &issuer);
	mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
	ret = mbedtls_x509write_crt_der(&w, out, size);
	zassert_true(ret > 0, "x509write_crt_der: -0x%04x", -ret);
	memmove(out, out + size - ret, ret);
	mbedtls_x509write_crt_free(&w);
	mbedtls_pk_free(&issuer);
	return ret;
}

/* Parse a request, check its subject and signature, and issue a certificate for its key */
static size_t sign_request(const uint8_t *der, size_t len, const char *cn, uint8_t *out,
			   size_t size)
{
	static const uint8_t serial[] = {0x00, 0x5f, 0x1c, 0x0a, 0x9e, 0x27, 0xb4, 0xd3};
	mbedtls_x509_csr req;
	uint8_t hash[32];
	size_t hash_len;
	size_t crt_len;

	mbedtls_x509_csr_init(&req);
	zassert_ok(mbedtls_x509_csr_parse_der(&req, der, len), "request doesn't parse");
	zassert_ok(MBEDTLS_OID_CMP(MBEDTLS_OID_AT_CN, &req.subject.oid));
	zassert_mem_equal(req.subject.val.p, CN, strlen(CN));
	zassert_equal(req.subject.val.len, strlen(CN));
	zassert_is_null(req.subject.next, "only a CN");
	zassert_equal(req.sig_md, MBEDTLS_MD_SHA256);
	zassert_equal(psa_hash_compute(PSA_ALG_SHA_256, req.cri.p, req.cri.len, hash, sizeof(hash),
				       &hash_len),
		      PSA_SUCCESS);
	zassert_ok(mbedtls_pk_verify(&req.pk, MBEDTLS_MD_SHA256, hash, hash_len, req.sig.p,
				     req.sig.len),
		   "request's signature doesn't verify");

	crt_len = issue(&req.pk, cn, serial, sizeof(serial), out, size);
	mbedtls_x509_csr_free(&req);
	return crt_len;
}

static int request(bool new_key)
{
	int len = dashio_cert_make_request(new_key, csr, sizeof(csr));

	zassert_true(len > 0, "make_request: %d", len);
	return len;
}

static void public_key_of(psa_key_id_t id, uint8_t *out)
{
	size_t len;

	zassert_equal(psa_export_public_key(id, out, 65, &len), PSA_SUCCESS);
	zassert_equal(len, 65);
}

static void reset_storage(void)
{
	(void)psa_destroy_key(KEY_SLOT0);
	(void)psa_destroy_key(KEY_SLOT1);
	(void)settings_delete("dashio_cfg/cert/state");
	(void)settings_delete("dashio_cfg/cert/crt");
	(void)settings_delete("dashio_cfg/cert/ca");
	(void)settings_delete("dashio_cfg/cert/prev");
}

static void *suite_setup(void)
{
	zassert_ok(settings_subsys_init());
	zassert_equal(psa_crypto_init(), PSA_SUCCESS);
	ca_key = make_volatile_key();
	return NULL;
}

static void before(void *f)
{
	ARG_UNUSED(f);
	reset_storage();
	zassert_ok(dashio_cert_init(DEVICE_ID));
}

ZTEST(dashio_cert, test_starts_with_the_password)
{
	struct dashio_cert_info info;
	size_t len;

	dashio_cert_get_info(&info);
	zassert_equal(info.state, DASHIO_CERT_STATE_PASSWORD);
	zassert_false(info.has_key);
	zassert_false(info.has_cert);
	zassert_is_null(dashio_cert_crt(&len));
	zassert_equal(dashio_cert_key_id(), PSA_KEY_ID_NULL);
	zassert_mem_equal(dashio_cert_ca(&len), dashio_server_ca_der, dashio_server_ca_der_len);
	zassert_equal(len, dashio_server_ca_der_len);
}

ZTEST(dashio_cert, test_request_and_install)
{
	struct dashio_cert_info info;
	const uint8_t *installed;
	size_t len = request(false);
	size_t crt_len = sign_request(csr, len, CN, crt, sizeof(crt));

	dashio_cert_get_info(&info);
	zassert_true(info.has_key);
	zassert_false(info.has_cert);

	zassert_ok(dashio_cert_install(crt, crt_len, NULL, 0));
	dashio_cert_get_info(&info);
	zassert_equal(info.state, DASHIO_CERT_STATE_PENDING);
	zassert_true(info.has_cert);
	zassert_str_equal(info.serial, "5f1c0a9e27b4d3"); // The leading zero byte dropped
	zassert_equal(info.not_after, 1951603200);         // 2031-11-05T00:00:00Z
	zassert_equal(info.last_error, 0);
	installed = dashio_cert_crt(&len);
	zassert_equal(len, crt_len);
	zassert_mem_equal(installed, crt, crt_len);
	zassert_not_equal(dashio_cert_key_id(), PSA_KEY_ID_NULL);
}

ZTEST(dashio_cert, test_the_same_key_until_a_new_one_is_asked_for)
{
	uint8_t first[sizeof(csr)];
	size_t first_len = request(false);
	mbedtls_x509_csr a, b;

	memcpy(first, csr, first_len);
	size_t len = request(false);

	mbedtls_x509_csr_init(&a);
	mbedtls_x509_csr_init(&b);
	zassert_ok(mbedtls_x509_csr_parse_der(&a, first, first_len));
	zassert_ok(mbedtls_x509_csr_parse_der(&b, csr, len));
	uint8_t ka[65], kb[65];
	size_t la, lb;

	zassert_ok(mbedtls_pk_write_pubkey_psa(&a.pk, ka, sizeof(ka), &la));
	zassert_ok(mbedtls_pk_write_pubkey_psa(&b.pk, kb, sizeof(kb), &lb));
	zassert_equal(la, lb);
	zassert_mem_equal(ka, kb, la, "a second request, the same key");
	mbedtls_x509_csr_free(&a);
	mbedtls_x509_csr_free(&b);
}

ZTEST(dashio_cert, test_refuses_another_device)
{
	size_t len = request(false);
	size_t crt_len = sign_request(csr, len, "d-0a1b2c3d0000", crt, sizeof(crt));
	struct dashio_cert_info info;

	zassert_equal(dashio_cert_install(crt, crt_len, NULL, 0), -DASHIO_CRT_INVALID);
	crt_len = sign_request(csr, len, DEVICE_ID, crt, sizeof(crt)); // Without the d-
	zassert_equal(dashio_cert_install(crt, crt_len, NULL, 0), -DASHIO_CRT_INVALID);
	dashio_cert_get_info(&info);
	zassert_equal(info.state, DASHIO_CERT_STATE_PASSWORD);
	zassert_false(info.has_cert);
}

ZTEST(dashio_cert, test_refuses_another_key)
{
	static const uint8_t serial[] = {0x01};
	psa_key_id_t other = make_volatile_key();
	mbedtls_pk_context pk;
	size_t crt_len;

	(void)request(false);
	mbedtls_pk_init(&pk);
	zassert_ok(mbedtls_pk_wrap_psa(&pk, other));
	crt_len = issue(&pk, CN, serial, sizeof(serial), crt, sizeof(crt));
	mbedtls_pk_free(&pk);
	(void)psa_destroy_key(other);

	zassert_equal(dashio_cert_install(crt, crt_len, NULL, 0), -DASHIO_CRT_INVALID);
}

ZTEST(dashio_cert, test_refuses_garbage)
{
	static const uint8_t junk[] = {0x30, 0x03, 0x02, 0x01, 0x00};

	(void)request(false);
	zassert_equal(dashio_cert_install(junk, sizeof(junk), NULL, 0), -DASHIO_CRT_INVALID);
	zassert_equal(dashio_cert_install(crt, sizeof(crt) + 1, NULL, 0), -DASHIO_CRT_INVALID);
}

ZTEST(dashio_cert, test_a_new_key_waits_for_its_certificate)
{
	uint8_t old_public[65], new_public[65];
	struct dashio_cert_info info;
	psa_key_id_t old_key;
	size_t len = request(false);
	size_t crt_len = sign_request(csr, len, CN, crt, sizeof(crt));

	zassert_ok(dashio_cert_install(crt, crt_len, NULL, 0));
	zassert_ok(dashio_cert_set_state(DASHIO_CERT_STATE_CERT));
	old_key = dashio_cert_key_id();
	public_key_of(old_key, old_public);

	/* A new key: the old one and its certificate stay in use */
	len = request(true);
	zassert_equal(dashio_cert_key_id(), old_key);
	dashio_cert_get_info(&info);
	zassert_equal(info.state, DASHIO_CERT_STATE_CERT);

	/* Its certificate switches to it; the old key goes once it has worked */
	crt_len = sign_request(csr, len, CN, crt, sizeof(crt));
	zassert_ok(dashio_cert_install(crt, crt_len, NULL, 0));
	zassert_not_equal(dashio_cert_key_id(), old_key);
	public_key_of(dashio_cert_key_id(), new_public);
	zassert_true(memcmp(old_public, new_public, sizeof(old_public)) != 0);
	zassert_true(dashio_cert_confirm());
	zassert_not_equal(psa_export_public_key(old_key, old_public, 65, &len), PSA_SUCCESS,
			  "the old key is destroyed");
	dashio_cert_get_info(&info);
	zassert_equal(info.state, DASHIO_CERT_STATE_CERT, "a renewal stays in CERT");
}

ZTEST(dashio_cert, test_the_old_certificate_still_installs_while_a_new_key_waits)
{
	/* A resent or late certificate for the key in use, after a request with a new key */
	size_t len = request(false);
	size_t crt_len = sign_request(csr, len, CN, crt, sizeof(crt));
	psa_key_id_t key;

	zassert_ok(dashio_cert_install(crt, crt_len, NULL, 0));
	key = dashio_cert_key_id();
	(void)request(true);
	zassert_ok(dashio_cert_install(crt, crt_len, NULL, 0));
	zassert_equal(dashio_cert_key_id(), key);
}

ZTEST(dashio_cert, test_kept_across_a_restart)
{
	struct dashio_cert_info before_restart, after;
	size_t len = request(false);
	size_t crt_len = sign_request(csr, len, CN, crt, sizeof(crt));
	psa_key_id_t key;

	zassert_ok(dashio_cert_install(crt, crt_len, NULL, 0));
	zassert_ok(dashio_cert_set_state(DASHIO_CERT_STATE_CERT));
	dashio_cert_set_last_error(DASHIO_CRT_HANDSHAKE_REFUSED);
	key = dashio_cert_key_id();
	dashio_cert_get_info(&before_restart);

	zassert_ok(dashio_cert_init(DEVICE_ID));
	dashio_cert_get_info(&after);
	zassert_equal(after.state, DASHIO_CERT_STATE_CERT);
	zassert_str_equal(after.serial, before_restart.serial);
	zassert_equal(after.not_after, before_restart.not_after);
	zassert_equal(after.last_error, DASHIO_CRT_HANDSHAKE_REFUSED);
	zassert_equal(dashio_cert_key_id(), key);
	zassert_mem_equal(dashio_cert_crt(&len), crt, crt_len);
}

ZTEST(dashio_cert, test_installs_a_ca)
{
	static const uint8_t serial[] = {0x02};
	size_t len = request(false);
	size_t crt_len = sign_request(csr, len, CN, crt, sizeof(crt));
	uint8_t ca[600];
	size_t ca_len;
	mbedtls_pk_context pk;

	mbedtls_pk_init(&pk);
	zassert_ok(mbedtls_pk_wrap_psa(&pk, ca_key));
	ca_len = issue(&pk, "Test Server CA", serial, sizeof(serial), ca, sizeof(ca));
	mbedtls_pk_free(&pk);

	zassert_ok(dashio_cert_install(crt, crt_len, ca, ca_len));
	zassert_mem_equal(dashio_cert_ca(&len), ca, ca_len);
	zassert_equal(len, ca_len);
	zassert_ok(dashio_cert_init(DEVICE_ID));
	zassert_mem_equal(dashio_cert_ca(&len), ca, ca_len, "kept across a restart");

	/* The built-in CA again: the installed one goes */
	zassert_ok(dashio_cert_install(crt, crt_len, dashio_server_ca_der,
				       dashio_server_ca_der_len));
	zassert_mem_equal(dashio_cert_ca(&len), dashio_server_ca_der, dashio_server_ca_der_len);
	zassert_equal(len, dashio_server_ca_der_len);
}

/* A request as the CRT messages carry it, for checking with openssl (tests/cert/README.md) */
ZTEST(dashio_cert, test_print_a_request)
{
	static char b64[800];
	size_t len = request(false);
	size_t b64_len;

	zassert_ok(base64_encode(b64, sizeof(b64), &b64_len, csr, len));
	printk("CSR %s\n", b64);
}

/* A device in CERT with a certificate; returns its key */
static psa_key_id_t certified(void)
{
	size_t len = request(false);
	size_t crt_len = sign_request(csr, len, CN, crt, sizeof(crt));

	zassert_ok(dashio_cert_install(crt, crt_len, NULL, 0));
	zassert_ok(dashio_cert_set_state(DASHIO_CERT_STATE_CERT));
	zassert_ok(dashio_cert_init(DEVICE_ID)); // As from a restart
	return dashio_cert_key_id();
}

/* A renewal for a new key: returns the new certificate's serial */
static void renew(char *serial)
{
	static uint8_t renewed[1024];
	struct dashio_cert_info info;
	size_t len = request(true);
	size_t crt_len = sign_request(csr, len, CN, renewed, sizeof(renewed));

	zassert_ok(dashio_cert_install(renewed, crt_len, NULL, 0));
	dashio_cert_get_info(&info);
	strcpy(serial, info.serial);
}

ZTEST(dashio_cert, test_a_renewal_keeps_its_predecessor_until_it_works)
{
	uint8_t pub[65];
	char serial[DASHIO_CERT_SERIAL_LEN];
	size_t len;
	psa_key_id_t old_key = certified();
	psa_key_id_t new_key;

	zassert_false(dashio_cert_renewal_untried());
	renew(serial);
	new_key = dashio_cert_key_id();
	zassert_not_equal(new_key, old_key);
	zassert_true(dashio_cert_renewal_untried());
	public_key_of(old_key, pub); // Still there

	zassert_true(dashio_cert_confirm());
	zassert_false(dashio_cert_renewal_untried());
	zassert_false(dashio_cert_confirm(), "only once");
	zassert_not_equal(psa_export_public_key(old_key, pub, sizeof(pub), &len), PSA_SUCCESS,
			  "the old key goes once the new certificate works");
	zassert_equal(dashio_cert_key_id(), new_key);
	zassert_equal(dashio_cert_rollback(), -ENOENT);
}

ZTEST(dashio_cert, test_a_refused_renewal_rolls_back)
{
	struct dashio_cert_info info;
	char serial[DASHIO_CERT_SERIAL_LEN];
	static uint8_t old_crt[1024];
	size_t old_len;
	size_t len;
	uint8_t pub[65];
	psa_key_id_t old_key = certified();
	psa_key_id_t new_key;

	const uint8_t *installed = dashio_cert_crt(&old_len);

	memcpy(old_crt, installed, old_len);
	renew(serial);
	new_key = dashio_cert_key_id();

	zassert_ok(dashio_cert_rollback());
	zassert_equal(dashio_cert_key_id(), old_key);
	zassert_mem_equal(dashio_cert_crt(&len), old_crt, old_len);
	zassert_equal(len, old_len);
	zassert_false(dashio_cert_renewal_untried());
	zassert_not_equal(psa_export_public_key(new_key, pub, sizeof(pub), &len), PSA_SUCCESS,
			  "the refused certificate's key goes");
	dashio_cert_get_info(&info);
	zassert_equal(info.state, DASHIO_CERT_STATE_CERT);

	zassert_ok(dashio_cert_init(DEVICE_ID)); // Kept across a restart
	zassert_equal(dashio_cert_key_id(), old_key);
	zassert_mem_equal(dashio_cert_crt(&len), old_crt, old_len);
}

ZTEST(dashio_cert, test_an_untried_renewal_survives_a_restart)
{
	char serial[DASHIO_CERT_SERIAL_LEN];
	psa_key_id_t old_key = certified();

	renew(serial);
	zassert_ok(dashio_cert_init(DEVICE_ID));
	zassert_true(dashio_cert_renewal_untried());
	zassert_ok(dashio_cert_rollback());
	zassert_equal(dashio_cert_key_id(), old_key);
}

ZTEST(dashio_cert, test_a_renewal_for_the_same_key)
{
	static const uint8_t serial[] = {0x07};
	size_t len = request(false);
	size_t crt_len = sign_request(csr, len, CN, crt, sizeof(crt));
	static uint8_t again[1024];
	size_t again_len;
	mbedtls_x509_csr req;
	psa_key_id_t key;

	zassert_ok(dashio_cert_install(crt, crt_len, NULL, 0));
	zassert_ok(dashio_cert_set_state(DASHIO_CERT_STATE_CERT));
	key = dashio_cert_key_id();

	/* The same request again: a certificate with another serial, for the same key */
	len = request(false);
	mbedtls_x509_csr_init(&req);
	zassert_ok(mbedtls_x509_csr_parse_der(&req, csr, len));
	again_len = issue(&req.pk, CN, serial, sizeof(serial), again, sizeof(again));
	mbedtls_x509_csr_free(&req);
	zassert_ok(dashio_cert_install(again, again_len, NULL, 0));
	zassert_equal(dashio_cert_key_id(), key);
	zassert_true(dashio_cert_renewal_untried());
	zassert_ok(dashio_cert_rollback());
	zassert_equal(dashio_cert_key_id(), key, "the key is both certificates'");
	public_key_of(key, (uint8_t[65]){0});
}

ZTEST(dashio_cert, test_a_second_renewal_replaces_an_untried_one)
{
	char first[DASHIO_CERT_SERIAL_LEN], second[DASHIO_CERT_SERIAL_LEN];
	psa_key_id_t old_key = certified();

	renew(first);
	renew(second); // Its new key goes in the old key's slot: that predecessor is dropped
	zassert_true(dashio_cert_renewal_untried());
	zassert_ok(dashio_cert_rollback());
	zassert_not_equal(dashio_cert_key_id(), old_key);
	zassert_not_equal(dashio_cert_key_id(), PSA_KEY_ID_NULL);
	public_key_of(dashio_cert_key_id(), (uint8_t[65]){0});
}

ZTEST(dashio_cert, test_cert_needs_a_certificate)
{
	zassert_equal(dashio_cert_set_state(DASHIO_CERT_STATE_CERT), -ENOENT);
}

ZTEST_SUITE(dashio_cert, NULL, suite_setup, before, NULL, NULL);
