/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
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
#include <stdlib.h>
#include <stdio.h>

LOG_MODULE_REGISTER(dashio_settings, CONFIG_DASHIO_LOG_LEVEL);

#define MAX_CONFIG_SIZE (64 * CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH) // Adjust as needed


static config_info_t config_infos[3] = {0};

// Settings keys for configs
#define CONFIG1_HASH_KEY  "dashio_cfg/config1/hash"
#define CONFIG1_SIZE_KEY  "dashio_cfg/config1/size"
#define CONFIG1_CHUNK_KEY "dashio_cfg/config1/chunk"

#define CONFIG2_HASH_KEY  "dashio_cfg/config2/hash"
#define CONFIG2_SIZE_KEY  "dashio_cfg/config2/size"
#define CONFIG2_CHUNK_KEY "dashio_cfg/config2/chunk"

#define CONFIG3_HASH_KEY  "dashio_cfg/config3/hash"
#define CONFIG3_SIZE_KEY  "dashio_cfg/config3/size"
#define CONFIG3_CHUNK_KEY "dashio_cfg/config3/chunk"

#define USERNAME_KEY    "dashio_cfg/dash_username"
#define PASSWORD_KEY    "dashio_cfg/dash_password"
#define DEVICE_NAME_KEY "dashio_cfg/device_name"
#define DEVICE_TYPE_KEY "dashio_cfg/device_type"

int dashio_save_username(const char *new_addr, const size_t new_addr_len)
{
	const char key[] = USERNAME_KEY;
	int ret = settings_save_one(key, new_addr, new_addr_len);

	if (ret != 0) {
		LOG_ERR("Failed to store dash username %s, error: %d", new_addr, ret);
	}

	return ret;
}

ssize_t dashio_load_username(char *addr, size_t addr_len)
{
	const char key[] = USERNAME_KEY;
	ssize_t len =
		settings_load_one(key, addr, addr_len - 1); // Reserve space for null terminator

	if (len < 0) {
		LOG_ERR("Failed to load settings for key: %s", key);
		return -ENOENT;
	}

	addr[len] = '\0';

	return len;
}

int dashio_save_password(const char *new_addr, const size_t new_addr_len)
{
	const char key[] = PASSWORD_KEY;
	int ret = settings_save_one(key, new_addr, new_addr_len);

	if (ret != 0) {
		LOG_ERR("Failed to store dash password %s, error: %d", new_addr, ret);
	}

	return ret;
}

ssize_t dashio_load_password(char *addr, size_t addr_len)
{
	const char key[] = PASSWORD_KEY;
	ssize_t len =
		settings_load_one(key, addr, addr_len - 1); // Reserve space for null terminator

	if (len < 0) {
		LOG_ERR("Failed to load settings for key: %s", key);
		return -ENOENT;
	}

	addr[len] = '\0';

	return len;
}

/*
 * The stored name and type, picked up by the handler during config_settings_init()'s
 * settings_load(): with NVS each settings_load_one() reads every stored name again (#139).
 */
static char stored_name[DASHIO_MAX_DEVICE_NAME_LEN];
static char stored_type[DASHIO_MAX_DEVICE_TYPE_LEN];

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
		char name[16];
		config_info_t *info = &config_infos[i];

		snprintk(name, sizeof(name), "config%d/size", (int)i + 1);
		if (settings_name_steq(key, name, &next) && next == NULL) {
			return dashio_settings_read_value(len, read_cb, cb_arg, &info->stored_size,
							  sizeof(info->stored_size));
		}
		snprintk(name, sizeof(name), "config%d/hash", (int)i + 1);
		if (settings_name_steq(key, name, &next) && next == NULL) {
			return dashio_settings_read_value(len, read_cb, cb_arg, &info->stored_hash,
							  sizeof(info->stored_hash));
		}
	}
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(dashio_cfg, "dashio_cfg", NULL, dashio_cfg_set, NULL, NULL);

// Check if config needs to be updated
static bool config_needs_update(uint32_t config_id, const char *data, size_t len)
{
	if (config_id < 1 || config_id > 3) {
		return false;
	}

	config_info_t *info = &config_infos[config_id - 1];

	if (!info->has_stored_data) {
		LOG_DBG("No stored config%d found, update needed", config_id);
		return true;
	}

	// Check if size changed
	if (info->stored_size != len) {
		LOG_DBG("Config%d size changed: %d -> %d", config_id, info->stored_size, len);
		return true;
	}

	// Calculate hash of new data
	uint64_t new_hash = fnv1a_hash(data, len);

	// Compare with stored hash
	if (info->stored_hash != new_hash) {
		LOG_DBG("Config%d hash changed: 0x%016llx -> 0x%016llx", config_id,
			info->stored_hash, new_hash);
		return true;
	}

	LOG_DBG("Config%d unchanged, no update needed", config_id);
	return false;
}

// Save config to settings in chunks
static int save_config_to_settings(uint32_t config_id, const char *data, size_t len)
{
	if (config_id < 1 || config_id > 3) {
		LOG_ERR("Invalid config ID: %d", config_id);
		return -EINVAL;
	}

	if (len > MAX_CONFIG_SIZE) {
		LOG_ERR("Config %d too large: %d bytes (max %d)", config_id, len, MAX_CONFIG_SIZE);
		return -EINVAL;
	}

	// Calculate hash
	uint64_t hash = fnv1a_hash(data, len);

	// Determine key prefixes based on config ID
	const char *hash_key, *size_key, *chunk_key;
	switch (config_id) {
	case 1:
		hash_key = CONFIG1_HASH_KEY;
		size_key = CONFIG1_SIZE_KEY;
		chunk_key = CONFIG1_CHUNK_KEY;
		break;
	case 2:
		hash_key = CONFIG2_HASH_KEY;
		size_key = CONFIG2_SIZE_KEY;
		chunk_key = CONFIG2_CHUNK_KEY;
		break;
	case 3:
		hash_key = CONFIG3_HASH_KEY;
		size_key = CONFIG3_SIZE_KEY;
		chunk_key = CONFIG3_CHUNK_KEY;
		break;
	default:
		return -EINVAL;
	}

	// Save hash
	int rc = settings_save_one(hash_key, &hash, sizeof(hash));
	if (rc) {
		LOG_ERR("Failed to save config%d hash: %d", config_id, rc);
		return rc;
	}

	// Save size
	rc = settings_save_one(size_key, &len, sizeof(len));
	if (rc) {
		LOG_ERR("Failed to save config%d size: %d", config_id, rc);
		return rc;
	}

	// Save data in chunks
	size_t remaining = len;
	const char *src = data;
	int chunk_num = 0;
	char chunk_key_buf[64];

	while (remaining > 0) {
		size_t chunk_size = MIN(remaining, CONFIG_DASHIO_TX_CHUNK_SIZE);

		// Create chunk key: "mylib/config1/chunk/0", "mylib/config1/chunk/1", etc.
		snprintf(chunk_key_buf, sizeof(chunk_key_buf), "%s/%d", chunk_key, chunk_num);

		LOG_DBG("Saving chunk %d: key=%s, size=%d", chunk_num, chunk_key_buf, chunk_size);

		rc = settings_save_one(chunk_key_buf, src, chunk_size);
		if (rc) {
			LOG_ERR("Failed to save config%d chunk %d: %d", config_id, chunk_num, rc);
			return rc;
		}

		src += chunk_size;
		remaining -= chunk_size;
		chunk_num++;
	}

	// Update our cached info
	config_info_t *info = &config_infos[config_id - 1];
	info->stored_hash = hash;
	info->stored_size = len;
	info->has_stored_data = true;

	LOG_INF("Config%d saved to settings: %d bytes in %d chunks", config_id, len, chunk_num);
	return 0;
}

int cleanup_corrupted_nvs(void)
{
	LOG_WRN("Cleaning up potentially corrupted NVS...");

	// Delete all config settings to start fresh
	int rc = settings_delete("dashio_cfg");
	if (rc && rc != -ENOENT) {
		LOG_ERR("Failed to delete dashio_cfg settings: %d", rc);
		return rc;
	}

	// Commit the changes
	rc = settings_commit();
	if (rc) {
		LOG_ERR("Failed to commit settings cleanup: %d", rc);
		return rc;
	}

	LOG_INF("NVS cleanup completed");
	return 0;
}

// manually populate config_infos
int config_settings_init(void)
{
	LOG_INF("Initializing config system...");

	/* The handler fills these in during settings_load() */
	memset(config_infos, 0, sizeof(config_infos));
	stored_name[0] = '\0';
	stored_type[0] = '\0';

	// Initialize settings subsystem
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
			LOG_INF("Config%d loaded: size=%d, hash=0x%016llx", (int)i + 1,
				info->stored_size, info->stored_hash);
		} else {
			info->stored_size = 0;
			info->stored_hash = 0;
		}
	}

	LOG_INF("Config system initialized successfully");
	return 0;
}

int save_config_if_changed(uint32_t config_id, const char *data, size_t len)
{
	if (!data || len == 0) {
		LOG_WRN("Invalid config data for ID %d", config_id);
		return -EINVAL;
	}

	// Avoid logging large data that could cause stack overflow
	LOG_INF("Checking config%d for updates (%d bytes)...", config_id, len);

	// Check if update is needed (don't log the data contents)
	if (!config_needs_update(config_id, data, len)) {
		LOG_DBG("Config%d is up to date", config_id);
		return 0;
	}

	LOG_INF("Updating config%d in settings", config_id);

	// Save to settings
	int rc = save_config_to_settings(config_id, data, len);
	if (rc < 0) {
		LOG_ERR("Failed to save config%d: error %d", config_id, rc);

		// If save fails, try cleanup and retry once
		if (rc == -EINTR || rc == -EIO) {
			LOG_WRN("Attempting NVS cleanup and retry...");
			cleanup_corrupted_nvs();

			// Retry the save
			rc = save_config_to_settings(config_id, data, len);
			if (rc < 0) {
				LOG_ERR("Config%d save failed after cleanup: %d", config_id, rc);
				return rc;
			}
		} else {
			return rc;
		}
	}

	LOG_INF("Config%d successfully saved", config_id);
	return 1;
}

// Convenience functions for your three configs
int save_config1_if_changed(const char *config1_data)
{
	return save_config_if_changed(1, config1_data, strlen(config1_data));
}

int save_config2_if_changed(const char *config2_data)
{
	return save_config_if_changed(2, config2_data, strlen(config2_data));
}

int save_config3_if_changed(const char *config3_data)
{
	return save_config_if_changed(3, config3_data, strlen(config3_data));
}

// Function to load config from settings
int load_config_from_settings(uint32_t config_id, char *buffer, size_t buffer_size)
{
	if (config_id < 1 || config_id > 3) {
		return -EINVAL;
	}

	config_info_t *info = &config_infos[config_id - 1];
	if (!info->has_stored_data) {
		return -ENOENT;
	}

	if (info->stored_size > buffer_size) {
		return -ENOMEM;
	}

	// Determine chunk key prefix
	const char *chunk_key;
	switch (config_id) {
	case 1:
		chunk_key = CONFIG1_CHUNK_KEY;
		break;
	case 2:
		chunk_key = CONFIG2_CHUNK_KEY;
		break;
	case 3:
		chunk_key = CONFIG3_CHUNK_KEY;
		break;
	default:
		return -EINVAL;
	}

	// Load chunks
	size_t loaded = 0;
	int chunk_num = 0;
	char chunk_key_buf[64];

	while (loaded < info->stored_size) {
		size_t chunk_size =
			MIN(info->stored_size - loaded, CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH);

		snprintf(chunk_key_buf, sizeof(chunk_key_buf), "%s/%d", chunk_key, chunk_num);

		int rc = settings_load_one(chunk_key_buf, buffer + loaded, chunk_size);
		if (rc <= 0) {
			LOG_ERR("Failed to load config%d chunk %d", config_id, chunk_num);
			return -EIO;
		}

		loaded += rc;
		chunk_num++;
	}

	return loaded;
}

int get_config_info_from_settings(uint8_t config_id, config_info_t *info)
{
	if (config_id < 1 || config_id > 3) {
		LOG_ERR("Invalid config ID: %d", config_id);
		return -EINVAL;
	}
	*info = config_infos[config_id - 1];
	return 0;
}

int get_config_from_settings(uint32_t config_id, uint16_t chunk_num, char *buffer)
{
	if (config_id < 1 || config_id > 3) {
		LOG_ERR("Invalid config ID: %d", config_id);
		return -EINVAL;
	}
	config_info_t *info = &config_infos[config_id - 1];
	if (!info->has_stored_data) {
		LOG_ERR("Config%d has no stored data", config_id);
		return -ENOENT;
	}
	LOG_INF("Getting config%d from settings: %d bytes", config_id, info->stored_size);

	// Determine chunk key prefix
	const char *chunk_key;
	switch (config_id) {
	case 1:
		chunk_key = CONFIG1_CHUNK_KEY;
		break;
	case 2:
		chunk_key = CONFIG2_CHUNK_KEY;
		break;
	case 3:
		chunk_key = CONFIG3_CHUNK_KEY;
		break;
	default:
		return -EINVAL;
	}
	char chunk_key_buf[64];
	/* Chunks are numbered from 0, and only the last one can be short */
	size_t remaining = info->stored_size % CONFIG_DASHIO_TX_CHUNK_SIZE;
	uint16_t last_chunk = info->stored_size / CONFIG_DASHIO_TX_CHUNK_SIZE;
	if (remaining == 0 && last_chunk > 0) {
		last_chunk--;
	}
	LOG_INF("Remaining: %d, last_chunk: %d, chunk_number: %d", remaining, last_chunk, chunk_num);

	size_t chunk_size = CONFIG_DASHIO_TX_CHUNK_SIZE;
	if (chunk_num == last_chunk && remaining != 0) {
		chunk_size = remaining;
	}

	snprintf(chunk_key_buf, sizeof(chunk_key_buf), "%s/%d", chunk_key, chunk_num);

	LOG_INF("Loading chunk %d: key='%s', expected_size=%d", chunk_num, chunk_key_buf,
			chunk_size);

	// Load chunk data
	int rc = settings_load_one(chunk_key_buf, buffer, chunk_size);
	if (rc <= 0) {
		LOG_ERR("Failed to load config%d chunk %d from key '%s': rc=%d", config_id,
			chunk_num, chunk_key_buf, rc);
		return -EIO;
	}
	// Append null terminator
    buffer[rc] = '\0';
	// Verify we got the expected amount
	if (rc != (int)chunk_size) {
		LOG_WRN("Config%d chunk %d: expected %d bytes, got %d bytes", config_id,
			chunk_num, chunk_size, rc);
	}
	return rc;
}

#if defined(CONFIG_DASHIO_APP_SET_WIFI)
// WiFi credential functions
int dashio_store_wifi_credentials(const char *ssid, const char *password)
{
	psa_status_t status;

	status = psa_ps_set(WIFI_SSID_UID, strlen(ssid), ssid, PSA_STORAGE_FLAG_NONE);
	if (status != PSA_SUCCESS) {
		return -1;
	}

	status = psa_ps_set(WIFI_PASSWORD_UID, strlen(password), password, PSA_STORAGE_FLAG_NONE);
	return (status == PSA_SUCCESS) ? 0 : -1;
}

bool dashio_wifi_credentials_stored(void)
{
	struct psa_storage_info_t info;

	return psa_ps_get_info(WIFI_SSID_UID, &info) == PSA_SUCCESS &&
	       psa_ps_get_info(WIFI_PASSWORD_UID, &info) == PSA_SUCCESS;
}

int dashio_load_wifi_credentials(char *ssid_buf, size_t ssid_size, char *pwd_buf, size_t pwd_size)
{
	psa_status_t status;
	size_t actual_len;

	status = psa_ps_get(WIFI_SSID_UID, 0, ssid_size - 1, ssid_buf, &actual_len);
	if (status != PSA_SUCCESS) {
		return -1;
	}
	ssid_buf[actual_len] = '\0';

	status = psa_ps_get(WIFI_PASSWORD_UID, 0, pwd_size - 1, pwd_buf, &actual_len);
	if (status != PSA_SUCCESS) {
		return -1;
	}
	pwd_buf[actual_len] = '\0';

	return 0;
}
#endif

#if defined(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
// Dash credential functions
int dashio_store_dash_credentials(const char *username, const char *password)
{
	psa_status_t status;

	status = psa_ps_set(DASH_USERNAME_UID, strlen(username), username, PSA_STORAGE_FLAG_NONE);
	if (status != PSA_SUCCESS) {
		return -1;
	}

	status = psa_ps_set(DASH_PASSWORD_UID, strlen(password), password, PSA_STORAGE_FLAG_NONE);
	return (status == PSA_SUCCESS) ? 0 : -1;
}

int dashio_load_dash_credentials(char *user_buf, size_t user_size, char *pwd_buf, size_t pwd_size)
{
	psa_status_t status;
	size_t actual_len;

	status = psa_ps_get(DASH_USERNAME_UID, 0, user_size - 1, user_buf, &actual_len);
	if (status != PSA_SUCCESS) {
		return -1;
	}
	user_buf[actual_len] = '\0';

	/* None once a certificate login has worked (CONFIG_DASHIO_CERT) */
	status = psa_ps_get(DASH_PASSWORD_UID, 0, pwd_size - 1, pwd_buf, &actual_len);
	if (status == PSA_ERROR_DOES_NOT_EXIST) {
		actual_len = 0;
	} else if (status != PSA_SUCCESS) {
		return -1;
	}
	pwd_buf[actual_len] = '\0';
	return 0;
}

int dashio_erase_dash_password(void)
{
	psa_status_t status = psa_ps_remove(DASH_PASSWORD_UID);

	return (status == PSA_SUCCESS || status == PSA_ERROR_DOES_NOT_EXIST) ? 0 : -EIO;
}

/* The Dash username the app set, without its password */
int dashio_load_dash_username(char *user_buf, size_t user_size)
{
	size_t actual_len;
	psa_status_t status = psa_ps_get(DASH_USERNAME_UID, 0, user_size - 1, user_buf, &actual_len);

	if (status != PSA_SUCCESS) {
		return -ENOENT;
	}
	user_buf[actual_len] = '\0';
	return 0;
}
#endif
