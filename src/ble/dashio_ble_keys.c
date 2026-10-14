/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file dashio_ble_keys.c
 * @brief S2 per-device BLE keys, rotated through the Dash server.
 */
#include <dashio_ble_keys.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <psa/crypto.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/base64.h>
#include <zephyr/sys/clock.h>
#include <dashio_internals.h>

LOG_MODULE_REGISTER(dashio_ble_keys, CONFIG_DASHIO_BLE_LOG_LEVEL);

#define KEYSTORE_SETTINGS_KEY "dashio/sec_keys"
#define KEYSTORE_VERSION      1
#define KEY_RANDOM_BYTES      32
#define ROTATION_SECONDS      ((int64_t)CONFIG_DASHIO_BLE_SECURITY_KEY_ROTATION_DAYS * 24 * 60 * 60)
#define MIN_VALID_TIME        1700000000 /* Before this the clock hasn't been set */

/* Persisted as a single settings item so updates are atomic */
struct keystore {
	uint32_t version;
	char current[DASH_SEC_KEY_STR_LEN + 1];
	char previous[DASH_SEC_KEY_STR_LEN + 1];
	char pending[DASH_SEC_KEY_STR_LEN + 1];
	int64_t current_since; /* 0 if confirmed while the clock wasn't set */
};

static K_MUTEX_DEFINE(keys_mutex);
static struct keystore keystore;
static bool keystore_loaded;

static time_t get_time_time_t(void)
{
	struct timespec ts;

	return (sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) == 0) ? ts.tv_sec : 0;
}

static void secure_zero(void *buf, size_t len)
{
	volatile uint8_t *p = buf;

	while (len--) {
		*p++ = 0;
	}
}

static void keystore_load(void)
{
	if (keystore_loaded) {
		return;
	}
	keystore_loaded = true;

	struct keystore loaded;
	ssize_t len = settings_load_one(KEYSTORE_SETTINGS_KEY, &loaded, sizeof(loaded));

	if (len == sizeof(loaded) && loaded.version == KEYSTORE_VERSION) {
		/* Make sure every string is terminated, whatever was in flash */
		loaded.current[DASH_SEC_KEY_STR_LEN] = '\0';
		loaded.previous[DASH_SEC_KEY_STR_LEN] = '\0';
		loaded.pending[DASH_SEC_KEY_STR_LEN] = '\0';
		keystore = loaded;
	} else {
		memset(&keystore, 0, sizeof(keystore));
		keystore.version = KEYSTORE_VERSION;
		if (len > 0) {
			LOG_WRN("Discarding unrecognised key store (len %d)", (int)len);
		}
	}
	secure_zero(&loaded, sizeof(loaded));
}

static int keystore_save(void)
{
	int err = settings_save_one(KEYSTORE_SETTINGS_KEY, &keystore, sizeof(keystore));

	if (err) {
		LOG_ERR("Failed to save key store: %d", err);
	}
	return err;
}

static int generate_key(char out[DASH_SEC_KEY_STR_LEN + 1])
{
	uint8_t raw[KEY_RANDOM_BYTES];
	size_t olen = 0;
	int err = 0;

	if (psa_crypto_init() != PSA_SUCCESS ||
	    psa_generate_random(raw, sizeof(raw)) != PSA_SUCCESS) {
		err = -EIO;
	} else if (base64_encode((uint8_t *)out, DASH_SEC_KEY_STR_LEN + 1, &olen, raw,
				 sizeof(raw)) != 0 ||
		   olen != DASH_SEC_KEY_STR_LEN) {
		err = -ENOMEM;
	}
	secure_zero(raw, sizeof(raw));
	return err;
}

bool dash_sec_keys_s2_active(void)
{
	k_mutex_lock(&keys_mutex, K_FOREVER);
	keystore_load();
	bool active = (keystore.current[0] != '\0');
	k_mutex_unlock(&keys_mutex);
	return active;
}

int dash_sec_keys_get(struct dash_sec_key_set *keys)
{
	int ret = -ENOENT;

	memset(keys, 0, sizeof(*keys));

	k_mutex_lock(&keys_mutex, K_FOREVER);
	keystore_load();
	if (keystore.current[0] != '\0') {
		strcpy(keys->primary, keystore.current);
		if (keystore.previous[0] != '\0') {
			strcpy(keys->alts[keys->num_alts++], keystore.previous);
		}
		/* The server may already have the pending key (and the app may have
		 * fetched it) before its confirmation reaches us */
		if (keystore.pending[0] != '\0') {
			strcpy(keys->alts[keys->num_alts++], keystore.pending);
		}
		ret = 0;
	}
	k_mutex_unlock(&keys_mutex);
	return ret;
}

void dash_sec_keys_on_mqtt_connected(void)
{
	char message[DASH_SEC_KEY_STR_LEN + 64];
	bool send = false;

	k_mutex_lock(&keys_mutex, K_FOREVER);
	keystore_load();

	time_t now = get_time_time_t();
	bool time_valid = (now >= MIN_VALID_TIME);

	if (keystore.current[0] != '\0' && keystore.current_since == 0 && time_valid) {
		/* Confirmed before the clock was set: start the rotation interval now */
		keystore.current_since = now;
		keystore_save();
	}

	if (keystore.pending[0] == '\0') {
		bool due = (keystore.current[0] == '\0') ||
			   (time_valid && keystore.current_since != 0 &&
			    (int64_t)now - keystore.current_since >= ROTATION_SECONDS);

		if (due) {
			if (generate_key(keystore.pending) == 0 && keystore_save() == 0) {
				LOG_INF("New BLE key generated, waiting for server confirmation");
			} else {
				/* Never announce a key we couldn't persist */
				secure_zero(keystore.pending, sizeof(keystore.pending));
			}
		}
	}

	if (keystore.pending[0] != '\0') {
		int len = snprintf(message, sizeof(message), "\t%s\tSEC\tKEY\t%s\n",
				   dashio_device.device_id, keystore.pending);
		send = (len > 0 && (size_t)len < sizeof(message));
	}

	k_mutex_unlock(&keys_mutex);

	if (send) {
		int err = dashio_send_announce(message);
		if (err < 0) {
			LOG_WRN("Failed to queue SEC KEY: %d", err);
		}
	}
	secure_zero(message, sizeof(message));
}

void dash_sec_keys_on_server_key(const char *key)
{
	bool confirmed = false;

	if (!key) {
		return;
	}

	k_mutex_lock(&keys_mutex, K_FOREVER);
	keystore_load();

	if (keystore.pending[0] != '\0' && strcmp(key, keystore.pending) == 0) {
		time_t now = get_time_time_t();

		strcpy(keystore.previous, keystore.current);
		strcpy(keystore.current, keystore.pending);
		secure_zero(keystore.pending, sizeof(keystore.pending));
		keystore.current_since = (now >= MIN_VALID_TIME) ? now : 0;

		if (keystore_save() == 0) {
			LOG_INF("BLE key confirmed by server, now at S2");
			confirmed = true;
		} else {
			/* Undo, so the key is announced again on the next connection */
			keystore_loaded = false;
			keystore_load();
		}
	} else if (strcmp(key, keystore.current) != 0) {
		LOG_WRN("Ignoring SEC KEY that doesn't match the pending key");
	}

	k_mutex_unlock(&keys_mutex);
	if (confirmed) {
		dashio_app_event(DASHIO_APP_EVT_BLE_KEY_CONFIRMED, NULL, 0);
	}
}

int dash_sec_keys_clear(void)
{
	k_mutex_lock(&keys_mutex, K_FOREVER);
	secure_zero(&keystore, sizeof(keystore));
	keystore.version = KEYSTORE_VERSION;
	keystore_loaded = true;
	int err = settings_delete(KEYSTORE_SETTINGS_KEY);
	k_mutex_unlock(&keys_mutex);
	return err;
}
