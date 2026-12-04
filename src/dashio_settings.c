/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The library's settings: the device's name and type, the layouts (kept so the Dash server can
 * fetch them in chunks, DATA CFG GET), and the WiFi and Dash logins, which go in PSA protected
 * storage rather than settings, as they hold passwords.
 */

#include <zephyr/logging/log.h>
#include <dashio_internals.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#if defined(CONFIG_DASHIO_APP_SET_WIFI) || defined(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
/* Its stubs for psa_ps_create() and psa_ps_set_extended() leave their parameters unused */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include <psa/protected_storage.h>
#pragma GCC diagnostic pop
#endif
#include <stdint.h>
#include <string.h>
#include <stdio.h>

LOG_MODULE_REGISTER(dashio_settings, CONFIG_DASHIO_LOG_LEVEL);

#define MAX_CONFIG_SIZE (64 * CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH)

#define DEVICE_NAME_KEY "dashio_cfg/device_name"
#define DEVICE_TYPE_KEY "dashio_cfg/device_type"

/*
 * The stored name and type, picked up by the handler during config_settings_init()'s
 * settings_load(): with NVS each settings_load_one() reads every stored name again (#139).
 */
static char stored_name[DASHIO_MAX_DEVICE_NAME_LEN];
static char stored_type[DASHIO_MAX_DEVICE_TYPE_LEN];

/* The layouts kept in settings, indexed by their number of columns less one */
static config_info_t config_infos[3];

/* Copy a cached string out, as settings_load_one() would have */
static ssize_t copy_stored(const char *stored, const char *key, char *out, size_t out_len)
{
	size_t len = strlen(stored);

	if (len == 0) {
		LOG_DBG("No %s stored", key);
		return -ENOENT;
	}
	len = MIN(len, out_len - 1);
	memcpy(out, stored, len);
	out[len] = '\0';
	return len;
}

/* Save a string setting, and keep it in its cache */
static int save_stored(char *stored, size_t stored_size, const char *key, const char *value,
		       size_t len)
{
	int ret = settings_save_one(key, value, len);

	if (ret != 0) {
		LOG_ERR("Failed to store %s %.*s, error: %d", key, (int)len, value, ret);
		return ret;
	}
	len = MIN(len, stored_size - 1);
	memcpy(stored, value, len);
	stored[len] = '\0';
	return 0;
}

int dashio_save_device_name(const char *new_name, const size_t new_name_len)
{
	return save_stored(stored_name, sizeof(stored_name), DEVICE_NAME_KEY, new_name,
			   new_name_len);
}

ssize_t dashio_load_device_name(char *name, size_t name_len)
{
	return copy_stored(stored_name, DEVICE_NAME_KEY, name, name_len);
}

/* Forget the name the app set, so dashio_init()'s is used */
int dashio_delete_device_name(void)
{
	int ret = settings_delete(DEVICE_NAME_KEY);

	if (ret != 0) {
		LOG_ERR("Failed to delete device name, error: %d", ret);
		return ret;
	}
	stored_name[0] = '\0';
	return 0;
}

int dashio_save_device_type(const char *new_device_type, const size_t new_device_type_len)
{
	return save_stored(stored_type, sizeof(stored_type), DEVICE_TYPE_KEY, new_device_type,
			   new_device_type_len);
}

ssize_t dashio_load_device_type(char *device_type, size_t device_type_len)
{
	return copy_stored(stored_type, DEVICE_TYPE_KEY, device_type, device_type_len);
}

int dashio_settings_read_value(size_t len, settings_read_cb read_cb, void *cb_arg, void *value,
			       size_t size)
{
	if (len != size) {
		LOG_WRN("A stored setting is %u bytes, not %u: ignored", (unsigned)len,
			(unsigned)size);
		return 0;
	}
	ssize_t rc = read_cb(cb_arg, value, size);

	return (rc < 0) ? (int)rc : 0;
}

int dashio_settings_read_string(size_t len, settings_read_cb read_cb, void *cb_arg, char *value,
				size_t size)
{
	ssize_t rc = read_cb(cb_arg, value, MIN(len, size - 1));

	value[(rc > 0) ? rc : 0] = '\0';
	return (rc < 0) ? (int)rc : 0;
}

/* Layouts: dashio_cfg/config<N>/hash, .../size, and the text in .../chunk/<0, 1...> */

/* A layout's cached info, or NULL for a number of columns there's no layout for */
static config_info_t *config_info(uint32_t config_id)
{
	if (config_id < 1 || config_id > ARRAY_SIZE(config_infos)) {
		LOG_ERR("Invalid config ID: %u", config_id);
		return NULL;
	}
	return &config_infos[config_id - 1];
}

/* The key of a layout's setting: "dashio_cfg/config<N>/<leaf>" */
static void config_key(char *key, size_t size, uint32_t config_id, const char *leaf)
{
	snprintk(key, size, "dashio_cfg/config%u/%s", config_id, leaf);
}

static void config_chunk_key(char *key, size_t size, uint32_t config_id, unsigned int chunk)
{
	snprintk(key, size, "dashio_cfg/config%u/chunk/%u", config_id, chunk);
}

/* Keys under dashio_cfg that are read at startup; the rest are read when they're needed */
static int dashio_cfg_set(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	const char *next;

	if (settings_name_steq(key, "device_name", &next) && next == NULL) {
		return dashio_settings_read_string(len, read_cb, cb_arg, stored_name,
						   sizeof(stored_name));
	}
	if (settings_name_steq(key, "device_type", &next) && next == NULL) {
		return dashio_settings_read_string(len, read_cb, cb_arg, stored_type,
						   sizeof(stored_type));
	}
	/* config<N>/size and config<N>/hash */
	for (size_t i = 0; i < ARRAY_SIZE(config_infos); i++) {
		config_info_t *info = &config_infos[i];
		char name[16];

		snprintk(name, sizeof(name), "config%u/size", (unsigned int)i + 1);
		if (settings_name_steq(key, name, &next) && next == NULL) {
			return dashio_settings_read_value(len, read_cb, cb_arg, &info->stored_size,
							  sizeof(info->stored_size));
		}
		snprintk(name, sizeof(name), "config%u/hash", (unsigned int)i + 1);
		if (settings_name_steq(key, name, &next) && next == NULL) {
			return dashio_settings_read_value(len, read_cb, cb_arg, &info->stored_hash,
							  sizeof(info->stored_hash));
		}
	}
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(dashio_cfg, "dashio_cfg", NULL, dashio_cfg_set, NULL, NULL);

/* Whether a layout differs from the one stored */
static bool config_needs_update(const config_info_t *info, const char *data, size_t len)
{
	return !info->has_stored_data || info->stored_size != len ||
	       info->stored_hash != fnv1a_hash(data, len);
}

/* Save a layout to settings: its hash and size, then its text in chunks */
static int save_config_to_settings(uint32_t config_id, const char *data, size_t len)
{
	config_info_t *info = config_info(config_id);
	uint64_t hash = fnv1a_hash(data, len);
	char key[48];
	unsigned int chunk = 0;
	int rc;

	if (len > MAX_CONFIG_SIZE) {
		LOG_ERR("Config %u too large: %zu bytes (max %d)", config_id, len, MAX_CONFIG_SIZE);
		return -EINVAL;
	}
	config_key(key, sizeof(key), config_id, "hash");
	rc = settings_save_one(key, &hash, sizeof(hash));
	if (rc == 0) {
		config_key(key, sizeof(key), config_id, "size");
		rc = settings_save_one(key, &len, sizeof(len));
	}
	for (size_t offset = 0; rc == 0 && offset < len; offset += CONFIG_DASHIO_TX_CHUNK_SIZE) {
		config_chunk_key(key, sizeof(key), config_id, chunk++);
		rc = settings_save_one(key, data + offset,
				       MIN(len - offset, CONFIG_DASHIO_TX_CHUNK_SIZE));
	}
	if (rc != 0) {
		LOG_ERR("Failed to save %s: %d", key, rc);
		return rc;
	}
	info->stored_hash = hash;
	info->stored_size = len;
	info->has_stored_data = true;
	LOG_INF("Config%u saved to settings: %zu bytes in %u chunks", config_id, len, chunk);
	return 0;
}

/* Start the library's settings again, after a write failed */
static int cleanup_corrupted_nvs(void)
{
	LOG_WRN("Cleaning up potentially corrupted NVS...");

	int rc = settings_delete("dashio_cfg");

	if (rc && rc != -ENOENT) {
		LOG_ERR("Failed to delete dashio_cfg settings: %d", rc);
		return rc;
	}
	rc = settings_commit();
	if (rc) {
		LOG_ERR("Failed to commit settings cleanup: %d", rc);
		return rc;
	}
	LOG_INF("NVS cleanup completed");
	return 0;
}

int config_settings_init(void)
{
	LOG_INF("Initializing config system...");

	/* The handler fills these in during settings_load() */
	memset(config_infos, 0, sizeof(config_infos));
	stored_name[0] = '\0';
	stored_type[0] = '\0';

	int rc = settings_subsys_init();

	if (rc) {
		LOG_ERR("Settings subsystem init failed: %d", rc);
		return rc;
	}

	/*
	 * Everything stored, once: the library's handlers keep what it needs at startup (and the
	 * application's its own). Errors are from corrupted entries, which are skipped.
	 */
	rc = settings_load();
	LOG_DBG("Settings load returned: %d (ignoring errors)", rc);

	for (size_t i = 0; i < ARRAY_SIZE(config_infos); i++) {
		config_info_t *info = &config_infos[i];

		/* Both size and hash stored. A layout is never empty, nor its hash 0. */
		info->has_stored_data = info->stored_size > 0 && info->stored_hash != 0;
		if (info->has_stored_data) {
			LOG_INF("Config%d loaded: size=%zu, hash=0x%016llx", (int)i + 1,
				info->stored_size, info->stored_hash);
		} else {
			info->stored_size = 0;
			info->stored_hash = 0;
		}
	}
	return 0;
}

int save_config_if_changed(uint32_t config_id, const char *data, size_t len)
{
	const config_info_t *info = config_info(config_id);

	if (info == NULL || data == NULL || len == 0) {
		LOG_WRN("Invalid config data for ID %u", config_id);
		return -EINVAL;
	}
	if (!config_needs_update(info, data, len)) {
		LOG_DBG("Config%u is up to date", config_id);
		return 0;
	}
	LOG_INF("Updating config%u in settings (%zu bytes)", config_id, len);

	int rc = save_config_to_settings(config_id, data, len);

	/* A write that failed this way may be a corrupted store: start again, once */
	if (rc == -EINTR || rc == -EIO) {
		(void)cleanup_corrupted_nvs();
		rc = save_config_to_settings(config_id, data, len);
	}
	return (rc < 0) ? rc : 1;
}

int get_config_info_from_settings(uint8_t config_id, config_info_t *info)
{
	const config_info_t *stored = config_info(config_id);

	if (stored == NULL) {
		return -EINVAL;
	}
	*info = *stored;
	return 0;
}

int get_config_from_settings(uint32_t config_id, uint16_t chunk_num, char *buffer)
{
	const config_info_t *info = config_info(config_id);
	char key[48];

	if (info == NULL) {
		return -EINVAL;
	}
	if (!info->has_stored_data) {
		LOG_ERR("Config%u has no stored data", config_id);
		return -ENOENT;
	}

	/* Chunks are numbered from 0, and only the last one can be short */
	size_t offset = (size_t)chunk_num * CONFIG_DASHIO_TX_CHUNK_SIZE;
	size_t chunk_size = (offset < info->stored_size)
				    ? MIN(info->stored_size - offset, CONFIG_DASHIO_TX_CHUNK_SIZE)
				    : CONFIG_DASHIO_TX_CHUNK_SIZE;

	config_chunk_key(key, sizeof(key), config_id, chunk_num);

	int rc = settings_load_one(key, buffer, chunk_size);

	if (rc <= 0) {
		LOG_ERR("Failed to load %s: %d", key, rc);
		return -EIO;
	}
	buffer[rc] = '\0';
	if (rc != (int)chunk_size) {
		LOG_WRN("%s: expected %zu bytes, got %d", key, chunk_size, rc);
	}
	return rc;
}

/* The logins, in PSA protected storage */

#if defined(CONFIG_DASHIO_APP_SET_WIFI) || defined(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
/* Store a pair of strings (a login): 0, or -1 if either couldn't be stored */
static int ps_set_pair(psa_storage_uid_t uid1, const char *value1, psa_storage_uid_t uid2,
		       const char *value2)
{
	if (psa_ps_set(uid1, strlen(value1), value1, PSA_STORAGE_FLAG_NONE) != PSA_SUCCESS ||
	    psa_ps_set(uid2, strlen(value2), value2, PSA_STORAGE_FLAG_NONE) != PSA_SUCCESS) {
		return -1;
	}
	return 0;
}

/* Read a stored string into buf, NUL-terminated, cut to size - 1 bytes */
static psa_status_t ps_get_string(psa_storage_uid_t uid, char *buf, size_t size)
{
	size_t len = 0;
	psa_status_t status = psa_ps_get(uid, 0, size - 1, buf, &len);

	buf[(status == PSA_SUCCESS) ? len : 0] = '\0';
	return status;
}
#endif

#if defined(CONFIG_DASHIO_APP_SET_WIFI)
int dashio_store_wifi_credentials(const char *ssid, const char *password)
{
	return ps_set_pair(WIFI_SSID_UID, ssid, WIFI_PASSWORD_UID, password);
}

bool dashio_wifi_credentials_stored(void)
{
	struct psa_storage_info_t info;

	return psa_ps_get_info(WIFI_SSID_UID, &info) == PSA_SUCCESS &&
	       psa_ps_get_info(WIFI_PASSWORD_UID, &info) == PSA_SUCCESS;
}

int dashio_load_wifi_credentials(char *ssid_buf, size_t ssid_size, char *pwd_buf, size_t pwd_size)
{
	if (ps_get_string(WIFI_SSID_UID, ssid_buf, ssid_size) != PSA_SUCCESS ||
	    ps_get_string(WIFI_PASSWORD_UID, pwd_buf, pwd_size) != PSA_SUCCESS) {
		return -1;
	}
	return 0;
}
#endif

#if defined(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
int dashio_store_dash_credentials(const char *username, const char *password)
{
	return ps_set_pair(DASH_USERNAME_UID, username, DASH_PASSWORD_UID, password);
}

int dashio_load_dash_credentials(char *user_buf, size_t user_size, char *pwd_buf, size_t pwd_size)
{
	if (ps_get_string(DASH_USERNAME_UID, user_buf, user_size) != PSA_SUCCESS) {
		return -1;
	}
	/* None once a certificate login has worked (CONFIG_DASHIO_CERT) */
	psa_status_t status = ps_get_string(DASH_PASSWORD_UID, pwd_buf, pwd_size);

	return (status == PSA_SUCCESS || status == PSA_ERROR_DOES_NOT_EXIST) ? 0 : -1;
}

int dashio_erase_dash_password(void)
{
	psa_status_t status = psa_ps_remove(DASH_PASSWORD_UID);

	return (status == PSA_SUCCESS || status == PSA_ERROR_DOES_NOT_EXIST) ? 0 : -EIO;
}

/* The Dash username the app set, without its password */
int dashio_load_dash_username(char *user_buf, size_t user_size)
{
	return (ps_get_string(DASH_USERNAME_UID, user_buf, user_size) == PSA_SUCCESS) ? 0 : -ENOENT;
}
#endif
