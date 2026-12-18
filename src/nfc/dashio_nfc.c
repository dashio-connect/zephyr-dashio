/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The device's NFC tag (CONFIG_DASHIO_NFC): a URL that a phone reads when it's held to the
 * device, with the device ID, so the Dash app can open it, and with CONFIG_DASHIO_NFC_TAP_KEY a
 * tap key that the app can use in the BLE or TCP handshake at S1 in place of the built-in key.
 * The tag is nRF Connect SDK's Type 2 Tag library, which calls back on a thread.
 *
 * A tap key isn't accepted until a phone has read it. Then it is, until
 * CONFIG_DASHIO_NFC_TAP_KEY_TIMEOUT seconds pass without a handshake using it, and when the phone
 * leaves the field a new key goes on the tag for the next one.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/base64.h>

#include <nfc_t2t_lib.h>
#include <nfc/ndef/uri_msg.h>

#if IS_ENABLED(CONFIG_DASHIO_NFC_TAP_KEY)
#include <psa/crypto.h>
#endif

#include <dashio_internals.h>
#include <dashio_nfc.h>

LOG_MODULE_REGISTER(dashio_nfc, CONFIG_DASHIO_NFC_LOG_LEVEL);

#define TAP_KEY_RANDOM_BYTES 32
#define TAP_KEY_B64_LEN      (4 * DIV_ROUND_UP(TAP_KEY_RANDOM_BYTES, 3)) /* With its padding */
BUILD_ASSERT(TAP_KEY_B64_LEN == DASHIO_NFC_TAP_KEY_LEN + 1);

/* The URL: the configured one, "?id=", the 12-digit device ID, and "&k=" with the key */
#define URL_SIZE                                                                                   \
	(sizeof(CONFIG_DASHIO_NFC_URL) + 4 + DASHIO_MAX_DEVICE_ID_LEN + 3 + DASHIO_NFC_TAP_KEY_LEN)
/* The NDEF message: a short URI record's 4-byte header and its prefix code around the URL */
#define NDEF_SIZE (URL_SIZE + 8)
BUILD_ASSERT(NDEF_SIZE <= NFC_T2T_MAX_PAYLOAD_SIZE);

/* Two, so the library's (it keeps the pointer) isn't the one being written */
static uint8_t ndef[2][NDEF_SIZE];
static uint8_t ndef_next;

static void read_handler(struct k_work *work);
static K_WORK_DEFINE(read_work, read_handler);

#if IS_ENABLED(CONFIG_DASHIO_NFC_TAP_KEY)
struct tap_key {
	char key[DASHIO_NFC_TAP_KEY_LEN + 1];
	int64_t until; /* Uptime, ms; accepted before it */
	bool used;     /* A handshake used it: an app holds it */
};

static struct k_spinlock lock;
static char tag_key[DASHIO_NFC_TAP_KEY_LEN + 1]; /* On the tag, not yet read */
static struct tap_key live[DASHIO_NFC_TAP_KEYS]; /* Read, and not lapsed */
static bool tag_read;                            /* tag_key was read: put a new one on */

static void rotate_handler(struct k_work *work);
static K_WORK_DEFINE(rotate_work, rotate_handler);

#define TIMEOUT_MS ((int64_t)CONFIG_DASHIO_NFC_TAP_KEY_TIMEOUT * MSEC_PER_SEC)

static void secure_zero(void *buf, size_t len)
{
	volatile uint8_t *p = buf;

	while (len--) {
		*p++ = 0;
	}
}

/* 32 random bytes, base64url without padding, so the key goes in a URL as it is */
static int new_tap_key(char out[DASHIO_NFC_TAP_KEY_LEN + 1])
{
	uint8_t raw[TAP_KEY_RANDOM_BYTES];
	char b64[TAP_KEY_B64_LEN + 1];
	size_t olen = 0;
	int err = 0;

	if (psa_crypto_init() != PSA_SUCCESS ||
	    psa_generate_random(raw, sizeof(raw)) != PSA_SUCCESS) {
		err = -EIO;
	} else if (base64_encode((uint8_t *)b64, sizeof(b64), &olen, raw, sizeof(raw)) != 0 ||
		   olen < DASHIO_NFC_TAP_KEY_LEN) {
		err = -ENOMEM;
	} else {
		for (size_t i = 0; i < DASHIO_NFC_TAP_KEY_LEN; i++) {
			out[i] = (b64[i] == '+') ? '-' : (b64[i] == '/') ? '_' : b64[i];
		}
		out[DASHIO_NFC_TAP_KEY_LEN] = '\0';
	}
	secure_zero(raw, sizeof(raw));
	secure_zero(b64, sizeof(b64));
	return err;
}

size_t dashio_nfc_tap_keys(char keys[DASHIO_NFC_TAP_KEYS][DASHIO_NFC_TAP_KEY_LEN + 1])
{
	int64_t now = k_uptime_get();
	size_t n = 0;

	K_SPINLOCK(&lock) {
		for (size_t i = 0; i < DASHIO_NFC_TAP_KEYS; i++) {
			if (live[i].key[0] != '\0' && now >= live[i].until) {
				secure_zero(&live[i], sizeof(live[i])); /* Expired */
			}
			if (live[i].key[0] != '\0') {
				memcpy(keys[n++], live[i].key, sizeof(live[i].key));
			}
		}
	}
	return n;
}

void dashio_nfc_tap_key_used(const char *key)
{
	int64_t now = k_uptime_get();

	K_SPINLOCK(&lock) {
		for (size_t i = 0; i < DASHIO_NFC_TAP_KEYS; i++) {
			if (live[i].key[0] != '\0' && strcmp(live[i].key, key) == 0) {
				live[i].until = now + TIMEOUT_MS;
				live[i].used = true;
			}
		}
	}
	LOG_INF("Tap key used");
}

/*
 * Where a key just read goes: an empty or lapsed slot, else the unused key that lapses first, and
 * only when every key is in use, the one that lapses first. A phone left on the device reads the
 * tag again and again (iOS reads it in the background whenever the screen wakes), and those reads
 * mustn't push out the key an app is using.
 */
static size_t slot_for_read(int64_t now)
{
	size_t slot = 0;
	bool slot_used = true;

	for (size_t i = 0; i < DASHIO_NFC_TAP_KEYS; i++) {
		if (live[i].key[0] == '\0' || now >= live[i].until) {
			return i;
		}
		if ((slot_used && !live[i].used) ||
		    (slot_used == live[i].used && live[i].until < live[slot].until)) {
			slot = i;
			slot_used = live[i].used;
		}
	}
	return slot;
}

/* A phone read the tag: its key is accepted from now, alongside the others still accepted */
static void tap_key_read(void)
{
	K_SPINLOCK(&lock) {
		if (!tag_read && tag_key[0] != '\0') {
			int64_t now = k_uptime_get();
			struct tap_key *slot = &live[slot_for_read(now)];

			secure_zero(slot, sizeof(*slot));
			memcpy(slot->key, tag_key, sizeof(tag_key));
			slot->until = now + TIMEOUT_MS;
			tag_read = true;
		}
	}
}
#endif /* CONFIG_DASHIO_NFC_TAP_KEY */

/* The URL in an NDEF URI record, with its scheme as the record's prefix code */
static int encode(uint8_t *buf, uint32_t *len)
{
	static const struct {
		const char *scheme;
		enum nfc_ndef_uri_rec_id code;
	} schemes[] = {
		{"https://www.", NFC_URI_HTTPS_WWW},
		{"http://www.", NFC_URI_HTTP_WWW},
		{"https://", NFC_URI_HTTPS},
		{"http://", NFC_URI_HTTP},
	};
	const char *rest = CONFIG_DASHIO_NFC_URL;
	enum nfc_ndef_uri_rec_id code = NFC_URI_NONE;
	char url[URL_SIZE];
	int err;
	int n;

	for (size_t i = 0; i < ARRAY_SIZE(schemes); i++) {
		size_t s = strlen(schemes[i].scheme);

		if (strncmp(rest, schemes[i].scheme, s) == 0) {
			code = schemes[i].code;
			rest += s;
			break;
		}
	}
#if IS_ENABLED(CONFIG_DASHIO_NFC_TAP_KEY)
	char key[DASHIO_NFC_TAP_KEY_LEN + 1];

	err = new_tap_key(key);
	if (err) {
		return err;
	}
	K_SPINLOCK(&lock) {
		memcpy(tag_key, key, sizeof(key));
		tag_read = false;
	}
	n = snprintk(url, sizeof(url), "%s?id=%s&k=%s", rest, dashio_device.device_id, key);
	secure_zero(key, sizeof(key));
#else
	n = snprintk(url, sizeof(url), "%s?id=%s", rest, dashio_device.device_id);
#endif
	if (n < 0 || (size_t)n >= sizeof(url)) {
		return -ENOMEM;
	}
	err = nfc_ndef_uri_msg_encode(code, (const uint8_t *)url, (uint16_t)n, buf, len);
	secure_zero(url, sizeof(url));
	return err;
}

/* A new URL (and key) for the next read */
static int set_payload(void)
{
	uint8_t *buf = ndef[ndef_next];
	uint32_t len = sizeof(ndef[0]);
	int err = encode(buf, &len);

	if (err) {
		LOG_ERR("NDEF message not made: %d", err);
		return err;
	}
	err = nfc_t2t_payload_set(buf, len);
	if (err) {
		LOG_ERR("Tag payload not set: %d", err);
		return err;
	}
	ndef_next ^= 1;
	return 0;
}

/* On the NFC library's thread */
static void nfc_callback(void *context, nfc_t2t_event_t event, const uint8_t *data,
			 size_t data_length)
{
	ARG_UNUSED(context);
	ARG_UNUSED(data);
	ARG_UNUSED(data_length);

	switch (event) {
	case NFC_T2T_EVENT_FIELD_ON:
		LOG_DBG("Field on");
		break;
	case NFC_T2T_EVENT_DATA_READ:
#if IS_ENABLED(CONFIG_DASHIO_NFC_TAP_KEY)
		tap_key_read();
#endif
		(void)dashio_work_submit(&read_work);
		break;
	case NFC_T2T_EVENT_FIELD_OFF:
		LOG_DBG("Field off");
#if IS_ENABLED(CONFIG_DASHIO_NFC_TAP_KEY)
		(void)dashio_work_submit(&rotate_work);
#endif
		break;
	default:
		break;
	}
}

static void read_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	LOG_INF("Tag read");
	dashio_app_event(DASHIO_APP_EVT_NFC_READ, NULL, 0);
}

#if IS_ENABLED(CONFIG_DASHIO_NFC_TAP_KEY)
/* After a read, a new key: the tag is stopped while it changes */
static void rotate_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	bool read;

	K_SPINLOCK(&lock) {
		read = tag_read;
	}
	if (!read) {
		return;
	}
	int err = nfc_t2t_emulation_stop();

	if (err) {
		LOG_WRN("Tag not stopped: %d", err);
	}
	(void)set_payload(); /* On failure the tag keeps the old URL, whose key was used */
	err = nfc_t2t_emulation_start();
	if (err) {
		LOG_ERR("Tag not restarted: %d", err);
	}
}
#endif

int dashio_nfc_init(void)
{
	int err = nfc_t2t_setup(nfc_callback, NULL);

	if (err) {
		LOG_ERR("NFC not set up: %d", err);
		return err;
	}
	err = set_payload();
	if (err) {
		return err;
	}
	err = nfc_t2t_emulation_start();
	if (err) {
		LOG_ERR("Tag not started: %d", err);
		return err;
	}
	LOG_INF("NFC tag: " CONFIG_DASHIO_NFC_URL "?id=%s", dashio_device.device_id);
	return 0;
}
