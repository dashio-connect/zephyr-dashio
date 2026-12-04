/*
 * dashio_cert.c
 *
 * The device's own certificate for the Dash server (CONFIG_DASHIO_CERT). The key pairs are
 * persistent PSA keys in two slots, so a new key made for a request sits beside the one in use
 * until its certificate arrives. The certificate, an installed CA and the state are in settings:
 * they're public. A renewal keeps the certificate it replaces, and its key, until the new one has
 * logged in (dashio_cert_confirm()), so a new certificate the broker refuses can be rolled back.
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/timeutil.h>

#include <psa/crypto.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/x509_csr.h>

#include <dashio_cert.h>
#include <dashio_defines.h>
#include <dashio_internals.h>
#include <dashio_server_ca.h>

LOG_MODULE_REGISTER(dashio_cert, CONFIG_DASHIO_CERT_LOG_LEVEL);

#define STATE_KEY "dashio_cfg/cert/state"
#define CRT_KEY   "dashio_cfg/cert/crt"
#define CA_KEY    "dashio_cfg/cert/ca"
#define PREV_KEY  "dashio_cfg/cert/prev" // A renewed certificate's predecessor, until it has worked

/* The two key slots' persistent PSA key IDs, in the user range (PSA_KEY_ID_USER_MAX 0x3fffffff) */
#define KEY_ID_BASE 0x0da50000
#define NO_SLOT     0xff

/*
 * The key is used for nothing but signing, inside PSA, where the TLS stack can sign with a PSA key
 * (Zephyr's TLS_CREDENTIAL_PRIVATE_KEY_PSA, DASHIO_TLS_PSA_KEY from CMake). It can be exported
 * where the TLS stack has to be given it: older Zephyr, an LTE modem, and a board with a modem
 * (CONFIG_DASHIO_CERT_KEY_EXPORTABLE), as a key's usage can't change once it's made, and a later
 * firmware might use the modem (#34).
 */
#if defined(DASHIO_TLS_PSA_KEY) && !defined(CONFIG_DASHIO_LTE) &&                                  \
	!defined(CONFIG_DASHIO_CERT_KEY_EXPORTABLE)
#define KEY_USAGE (PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_SIGN_MESSAGE)
#else
#define KEY_EXPORTABLE
#define KEY_USAGE (PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_EXPORT)
#endif

/* An uncompressed P-256 public key */
#define PUBLIC_KEY_LEN PSA_KEY_EXPORT_ECC_PUBLIC_KEY_MAX_SIZE(256)

/* What's saved under STATE_KEY */
struct cert_store {
	uint8_t state;     // enum dashio_cert_state
	uint8_t key_slot;  // The key the certificate is for, NO_SLOT for none
	uint8_t new_slot;  // A key made for a request, not yet certified, NO_SLOT for none
	uint8_t prev_slot; // A renewal's predecessor's key (with PREV_KEY), NO_SLOT for none
	uint16_t last_error;
};

/* A device that has never had a certificate */
#define CERT_STORE_EMPTY                                                                           \
	{                                                                                          \
		.state = DASHIO_CERT_STATE_PASSWORD,                                               \
		.key_slot = NO_SLOT,                                                               \
		.new_slot = NO_SLOT,                                                               \
		.prev_slot = NO_SLOT,                                                              \
	}

static K_MUTEX_DEFINE(cert_lock);
static struct cert_store store = CERT_STORE_EMPTY;
static char common_name[sizeof("d-") + DASHIO_MAX_DEVICE_ID_LEN];

static uint8_t DASHIO_PSRAM_BSS crt_der[CONFIG_DASHIO_CERT_MAX_SIZE];
static size_t crt_len;
static uint8_t DASHIO_PSRAM_BSS ca_der[CONFIG_DASHIO_CERT_MAX_SIZE];
static size_t ca_len; // 0: the built-in CA
static char crt_serial[DASHIO_CERT_SERIAL_LEN];
static int64_t crt_not_after;

static psa_key_id_t slot_key_id(uint8_t slot)
{
	return KEY_ID_BASE + slot;
}

/* Destroy a slot's key unless the certificate, a request or a renewal's predecessor uses it */
static void destroy_unused_key(uint8_t slot)
{
	if (slot != NO_SLOT && slot != store.key_slot && slot != store.new_slot &&
	    slot != store.prev_slot) {
		(void)psa_destroy_key(slot_key_id(slot));
	}
}

/* Forget a renewal's predecessor, and its key */
static void drop_prev(void)
{
	uint8_t slot = store.prev_slot;

	if (slot == NO_SLOT) {
		return;
	}
	store.prev_slot = NO_SLOT;
	destroy_unused_key(slot);
	(void)settings_delete(PREV_KEY);
}

static int save_store(void)
{
	int err = settings_save_one(STATE_KEY, &store, sizeof(store));

	if (err) {
		LOG_ERR("Can't save the certificate state: %d", err);
	}
	return err;
}

/* The serial number, without leading zeros, as the server writes it */
static void format_serial(const mbedtls_x509_buf *serial, char *out)
{
	const uint8_t *p = serial->p;
	size_t n = serial->len;
	size_t at = 0;

	while (n > 1 && *p == 0) {
		p++;
		n--;
	}
	if (n > (DASHIO_CERT_SERIAL_LEN - 1) / 2) {
		n = (DASHIO_CERT_SERIAL_LEN - 1) / 2;
	}
	for (size_t i = 0; i < n; i++) {
		at += snprintf(&out[at], DASHIO_CERT_SERIAL_LEN - at, i == 0 ? "%x" : "%02x", p[i]);
	}
	out[at] = '\0';
}

static int64_t x509_time_to_epoch(const mbedtls_x509_time *t)
{
	struct tm tm = {
		.tm_year = t->year - 1900,
		.tm_mon = t->mon - 1,
		.tm_mday = t->day,
		.tm_hour = t->hour,
		.tm_min = t->min,
		.tm_sec = t->sec,
	};

	return timeutil_timegm64(&tm);
}

static bool names_this_device(const mbedtls_x509_crt *crt)
{
	for (const mbedtls_x509_name *name = &crt->subject; name != NULL; name = name->next) {
		if (MBEDTLS_OID_CMP(MBEDTLS_OID_AT_CN, &name->oid) == 0) {
			return name->val.len == strlen(common_name) &&
			       memcmp(name->val.p, common_name, name->val.len) == 0;
		}
	}
	return false;
}

/* The slot whose key the certificate carries, or NO_SLOT */
static uint8_t slot_for(const mbedtls_x509_crt *crt)
{
	uint8_t crt_key[PUBLIC_KEY_LEN];
	uint8_t key[PUBLIC_KEY_LEN];
	size_t crt_key_len;
	size_t key_len;
	const uint8_t slots[] = {store.new_slot, store.key_slot};

	if (mbedtls_pk_write_pubkey_psa(&crt->pk, crt_key, sizeof(crt_key), &crt_key_len) != 0) {
		return NO_SLOT;
	}
	for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
		if (slots[i] == NO_SLOT) {
			continue;
		}
		if (psa_export_public_key(slot_key_id(slots[i]), key, sizeof(key), &key_len) ==
			    PSA_SUCCESS &&
		    key_len == crt_key_len && memcmp(key, crt_key, key_len) == 0) {
			return slots[i];
		}
	}
	return NO_SLOT;
}

/* Parse a certificate and check it names this device; the caller frees @crt */
static int parse_crt(mbedtls_x509_crt *crt, const uint8_t *der, size_t len)
{
	int ret = mbedtls_x509_crt_parse_der(crt, der, len);

	if (ret != 0) {
		LOG_WRN("Certificate doesn't parse: -0x%04x", -ret);
		return -DASHIO_CRT_INVALID;
	}
	if (!names_this_device(crt)) {
		LOG_WRN("Certificate isn't for %s", common_name);
		return -DASHIO_CRT_INVALID;
	}
	return 0;
}

static void load_crt(void)
{
	mbedtls_x509_crt crt;
	ssize_t len = settings_load_one(CRT_KEY, crt_der, sizeof(crt_der));

	crt_len = 0;
	if (len <= 0) {
		return;
	}
	mbedtls_x509_crt_init(&crt);
	if (parse_crt(&crt, crt_der, len) == 0) {
		crt_len = len;
		format_serial(&crt.serial, crt_serial);
		crt_not_after = x509_time_to_epoch(&crt.valid_to);
	}
	mbedtls_x509_crt_free(&crt);
}

int dashio_cert_init(const char *device_id)
{
	ssize_t len;
	uint8_t probe;

	if (psa_crypto_init() != PSA_SUCCESS) {
		return -EIO;
	}
	snprintf(common_name, sizeof(common_name), "d-%s", device_id);

	k_mutex_lock(&cert_lock, K_FOREVER);
	if (settings_load_one(STATE_KEY, &store, sizeof(store)) != sizeof(store)) {
		store = (struct cert_store)CERT_STORE_EMPTY;
	}
	if (store.prev_slot != NO_SLOT && settings_load_one(PREV_KEY, &probe, sizeof(probe)) <= 0) {
		store.prev_slot = NO_SLOT; // Saved before this field was used, or the save didn't finish
	}
	load_crt();
	len = settings_load_one(CA_KEY, ca_der, sizeof(ca_der));
	ca_len = len > 0 ? len : 0;

	if (store.state != DASHIO_CERT_STATE_PASSWORD && crt_len == 0) {
		LOG_ERR("The stored certificate is missing: back to the password");
		store.state = DASHIO_CERT_STATE_PASSWORD;
		store.key_slot = NO_SLOT;
	}
	LOG_INF("Certificate state %d%s%s", store.state, crt_len ? ", serial " : "",
		crt_len ? crt_serial : "");
	k_mutex_unlock(&cert_lock);
	return 0;
}

void dashio_cert_get_info(struct dashio_cert_info *info)
{
	k_mutex_lock(&cert_lock, K_FOREVER);
	*info = (struct dashio_cert_info){
		.state = store.state,
		.has_key = store.key_slot != NO_SLOT || store.new_slot != NO_SLOT,
		.has_cert = crt_len > 0,
		.not_after = crt_len > 0 ? crt_not_after : 0,
		.last_error = store.last_error,
	};
	if (crt_len > 0) {
		strcpy(info->serial, crt_serial);
	}
	k_mutex_unlock(&cert_lock);
}

static int generate_key(uint8_t slot)
{
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t id;
	psa_status_t status;

	(void)psa_destroy_key(slot_key_id(slot)); // Left from a request never answered

	psa_set_key_id(&attr, slot_key_id(slot)); // Persistent
	psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
	psa_set_key_bits(&attr, 256);
	psa_set_key_usage_flags(&attr, KEY_USAGE);
	psa_set_key_algorithm(&attr, MBEDTLS_PK_ALG_ECDSA(PSA_ALG_ANY_HASH));

	status = psa_generate_key(&attr, &id);
	psa_reset_key_attributes(&attr);
	if (status != PSA_SUCCESS) {
		LOG_ERR("Can't make a key pair: %d", status);
		return -DASHIO_CRT_KEYGEN_ERR;
	}
	return 0;
}

static int write_request(psa_key_id_t key_id, uint8_t *der, size_t size)
{
	mbedtls_pk_context pk;
	mbedtls_x509write_csr csr;
	char subject[sizeof("CN=") + sizeof(common_name)];
	int ret;

	snprintf(subject, sizeof(subject), "CN=%s", common_name);
	mbedtls_pk_init(&pk);
	mbedtls_x509write_csr_init(&csr);

	ret = mbedtls_pk_wrap_psa(&pk, key_id);
	if (ret == 0) {
		ret = mbedtls_x509write_csr_set_subject_name(&csr, subject);
	}
	if (ret == 0) {
		mbedtls_x509write_csr_set_md_alg(&csr, MBEDTLS_MD_SHA256);
		mbedtls_x509write_csr_set_key(&csr, &pk);
		ret = mbedtls_x509write_csr_der(&csr, der, size); // At the end of the buffer
	}
	mbedtls_x509write_csr_free(&csr);
	mbedtls_pk_free(&pk);

	if (ret <= 0) {
		LOG_ERR("Can't make the request: -0x%04x", -ret);
		return -DASHIO_CRT_CSR_ERR;
	}
	memmove(der, der + size - ret, ret);
	return ret;
}

int dashio_cert_make_request(bool new_key, uint8_t *der, size_t size)
{
	int ret = 0;

	k_mutex_lock(&cert_lock, K_FOREVER);
	if (new_key || (store.key_slot == NO_SLOT && store.new_slot == NO_SLOT)) {
		uint8_t slot = store.key_slot == 0 ? 1 : 0;

		if (slot == store.prev_slot) {
			drop_prev(); // Only two slots: an untried renewal's predecessor goes
		}
		ret = generate_key(slot);
		if (ret == 0) {
			store.new_slot = slot;
			if (save_store() != 0) {
				ret = -DASHIO_CRT_KEYGEN_ERR;
			}
		}
	}
	if (ret == 0) {
		/* An earlier request's key until its certificate arrives, else the one in use */
		uint8_t slot = store.new_slot != NO_SLOT ? store.new_slot : store.key_slot;

		ret = write_request(slot_key_id(slot), der, size);
	}
	k_mutex_unlock(&cert_lock);
	return ret;
}

int dashio_cert_install(const uint8_t *crt, size_t crt_len_in, const uint8_t *ca, size_t ca_len_in)
{
	mbedtls_x509_crt parsed;
	struct cert_store was;
	uint8_t slot = NO_SLOT;
	int ret;

	if (crt_len_in > sizeof(crt_der) || (ca != NULL && ca_len_in > sizeof(ca_der))) {
		LOG_WRN("Certificate or CA longer than CONFIG_DASHIO_CERT_MAX_SIZE");
		return -DASHIO_CRT_INVALID;
	}

	k_mutex_lock(&cert_lock, K_FOREVER);
	mbedtls_x509_crt_init(&parsed);
	ret = parse_crt(&parsed, crt, crt_len_in);
	if (ret == 0) {
		slot = slot_for(&parsed);
		if (slot == NO_SLOT) {
			LOG_WRN("Certificate isn't for this device's key");
			ret = -DASHIO_CRT_INVALID;
		}
	}
	if (ret == 0 && ca != NULL) {
		mbedtls_x509_crt ca_parsed;

		mbedtls_x509_crt_init(&ca_parsed);
		if (mbedtls_x509_crt_parse_der(&ca_parsed, ca, ca_len_in) != 0) {
			LOG_WRN("CA doesn't parse");
			ret = -DASHIO_CRT_INVALID;
		}
		mbedtls_x509_crt_free(&ca_parsed);
	}
	if (ret != 0) {
		mbedtls_x509_crt_free(&parsed);
		k_mutex_unlock(&cert_lock);
		return ret;
	}

	/* The CA only if it isn't the built-in one */
	if (ca != NULL && !(ca_len_in == dashio_server_ca_der_len &&
			    memcmp(ca, dashio_server_ca_der, ca_len_in) == 0)) {
		if (settings_save_one(CA_KEY, ca, ca_len_in) != 0) {
			ret = -DASHIO_CRT_STORE_ERR;
		} else {
			memcpy(ca_der, ca, ca_len_in);
			ca_len = ca_len_in;
		}
	} else if (ca != NULL && ca_len > 0) {
		(void)settings_delete(CA_KEY);
		ca_len = 0;
	}

	was = store;
	/* A renewal: keep the certificate in use until the new one has worked */
	bool renewal = store.state == DASHIO_CERT_STATE_CERT && crt_len > 0 &&
		       !(crt_len == crt_len_in && memcmp(crt_der, crt, crt_len) == 0);

	if (ret == 0 && renewal) {
		drop_prev(); // An earlier renewal's, never tried
		was.prev_slot = NO_SLOT;
		if (settings_save_one(PREV_KEY, crt_der, crt_len) != 0) {
			ret = -DASHIO_CRT_STORE_ERR;
		}
	}
	if (ret == 0 && settings_save_one(CRT_KEY, crt, crt_len_in) != 0) {
		ret = -DASHIO_CRT_STORE_ERR;
	}
	if (ret == 0) {
		if (renewal) {
			store.prev_slot = was.key_slot;
		}
		store.key_slot = slot;
		if (slot == store.new_slot) {
			store.new_slot = NO_SLOT;
		}
		if (store.state == DASHIO_CERT_STATE_PASSWORD) {
			store.state = DASHIO_CERT_STATE_PENDING;
		}
		store.last_error = 0;
		if (save_store() != 0) {
			store = was;
			ret = -DASHIO_CRT_STORE_ERR;
		}
	}
	if (ret == 0) {
		memcpy(crt_der, crt, crt_len_in);
		crt_len = crt_len_in;
		format_serial(&parsed.serial, crt_serial);
		crt_not_after = x509_time_to_epoch(&parsed.valid_to);
		/* The key the old certificate was for, unless a renewal keeps it */
		destroy_unused_key(was.key_slot);
		LOG_INF("Certificate %s installed, until %lld", crt_serial, crt_not_after);
	} else {
		/* The stored certificate may be the new one now: read back whichever it is */
		load_crt();
		LOG_ERR("Can't store the certificate");
	}
	mbedtls_x509_crt_free(&parsed);
	k_mutex_unlock(&cert_lock);
	return ret;
}

int dashio_cert_set_state(enum dashio_cert_state state)
{
	int err;

	k_mutex_lock(&cert_lock, K_FOREVER);
	if (state != DASHIO_CERT_STATE_PASSWORD && crt_len == 0) {
		k_mutex_unlock(&cert_lock);
		return -ENOENT;
	}
	store.state = state;
	err = save_store();
	k_mutex_unlock(&cert_lock);
	return err;
}

void dashio_cert_set_last_error(uint16_t code)
{
	k_mutex_lock(&cert_lock, K_FOREVER);
	if (store.last_error != code) {
		store.last_error = code;
		(void)save_store();
	}
	k_mutex_unlock(&cert_lock);
}

const uint8_t *dashio_cert_crt(size_t *len)
{
	*len = store.state == DASHIO_CERT_STATE_PASSWORD ? 0 : crt_len;
	return *len > 0 ? crt_der : NULL;
}

const uint8_t *dashio_cert_ca(size_t *len)
{
	if (ca_len > 0) {
		*len = ca_len;
		return ca_der;
	}
	*len = dashio_server_ca_der_len;
	return dashio_server_ca_der;
}

psa_key_id_t dashio_cert_key_id(void)
{
	if (store.state == DASHIO_CERT_STATE_PASSWORD || store.key_slot == NO_SLOT) {
		return PSA_KEY_ID_NULL;
	}
	return slot_key_id(store.key_slot);
}

int dashio_cert_export_key(uint8_t *der, size_t size)
{
#if defined(KEY_EXPORTABLE)
	mbedtls_pk_context pk;
	psa_key_id_t key = dashio_cert_key_id();
	int ret;

	if (key == PSA_KEY_ID_NULL) {
		return -ENOENT;
	}
	psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;

	if (psa_get_key_attributes(key, &attr) == PSA_SUCCESS &&
	    !(psa_get_key_usage_flags(&attr) & PSA_KEY_USAGE_EXPORT)) {
		/* Made by a build without CONFIG_DASHIO_CERT_KEY_EXPORTABLE, before #34 */
		LOG_ERR("The key was made by a build that can't export it: give the device a Dash "
			"login from the app, which makes a new key");
		psa_reset_key_attributes(&attr);
		return -EPERM;
	}
	psa_reset_key_attributes(&attr);
	mbedtls_pk_init(&pk);
	ret = mbedtls_pk_copy_from_psa(key, &pk);
	if (ret == 0) {
		ret = mbedtls_pk_write_key_der(&pk, der, size); // At the end of the buffer
	}
	mbedtls_pk_free(&pk);
	if (ret <= 0) {
		LOG_ERR("Can't export the key: -0x%04x", -ret);
		return -EIO;
	}
	memmove(der, der + size - ret, ret);
	return ret;
#else
	ARG_UNUSED(der);
	ARG_UNUSED(size);
	return -ENOTSUP;
#endif
}

bool dashio_cert_confirm(void)
{
	bool had_prev;

	k_mutex_lock(&cert_lock, K_FOREVER);
	had_prev = store.prev_slot != NO_SLOT;
	if (had_prev) {
		drop_prev();
		(void)save_store();
		LOG_INF("Renewed certificate %s works", crt_serial);
	}
	k_mutex_unlock(&cert_lock);
	return had_prev;
}

int dashio_cert_rollback(void)
{
	static uint8_t DASHIO_PSRAM_BSS prev_der[CONFIG_DASHIO_CERT_MAX_SIZE];
	uint8_t refused_slot;
	ssize_t len;

	k_mutex_lock(&cert_lock, K_FOREVER);
	if (store.prev_slot == NO_SLOT) {
		k_mutex_unlock(&cert_lock);
		return -ENOENT;
	}
	len = settings_load_one(PREV_KEY, prev_der, sizeof(prev_der));
	if (len <= 0 || settings_save_one(CRT_KEY, prev_der, len) != 0) {
		k_mutex_unlock(&cert_lock);
		return -EIO;
	}
	refused_slot = store.key_slot;
	store.key_slot = store.prev_slot;
	store.prev_slot = NO_SLOT;
	(void)save_store();
	(void)settings_delete(PREV_KEY);
	destroy_unused_key(refused_slot);
	load_crt();
	LOG_WRN("Renewed certificate refused: back to %s", crt_serial);
	k_mutex_unlock(&cert_lock);
	return 0;
}

bool dashio_cert_renewal_untried(void)
{
	return store.prev_slot != NO_SLOT;
}
