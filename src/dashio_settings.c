
#include <zephyr/logging/log.h>
#include <dashio_internals.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <string.h>
#include <stdlib.h>
#include <dashio_internals.h>
#include <stdio.h>

LOG_MODULE_REGISTER(dashio_settings, CONFIG_DASHIO_LOG_LEVEL);

#define MAX_CONFIG_SIZE (64 * CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH)  // Adjust as needed


// Structure to hold config info
struct config_info {
    uint32_t config_id;
    uint64_t stored_hash;
    size_t stored_size;
    bool has_stored_data;
};

static struct config_info config_infos[3] = {0};

// Settings keys for configs
#define CONFIG1_HASH_KEY "dashio_cfg/config1/hash"
#define CONFIG1_SIZE_KEY "dashio_cfg/config1/size"
#define CONFIG1_CHUNK_KEY "dashio_cfg/config1/chunk"

#define CONFIG2_HASH_KEY "dashio_cfg/config2/hash"
#define CONFIG2_SIZE_KEY "dashio_cfg/config2/size"
#define CONFIG2_CHUNK_KEY "dashio_cfg/config2/chunk"

#define CONFIG3_HASH_KEY "dashio_cfg/config3/hash"
#define CONFIG3_SIZE_KEY "dashio_cfg/config3/size"
#define CONFIG3_CHUNK_KEY "dashio_cfg/config3/chunk"

#define USERNAME_KEY "dashio_cfg/dash_username"
#define PASSWORD_KEY "dashio_cfg/dash_password"
#define DEVICE_NAME_KEY "dashio_cfg/device_name"
#define DEVICE_TYPE_KEY "dashio_cfg/device_type"

int dashio_save_username(const char *new_addr, const size_t new_addr_len) {
    const char key[] = USERNAME_KEY;
    int ret = settings_save_one(key, new_addr, new_addr_len);

    if (ret != 0) {
        LOG_ERR("Failed to store dash username %s, error: %d", new_addr, ret);
    }

    return ret;
}

ssize_t dashio_load_username(char *addr, size_t addr_len) {
    const char key[] = USERNAME_KEY;
    ssize_t len = settings_load_one(key, addr, addr_len - 1); // Reserve space for null terminator

    if (len < 0) {
        LOG_ERR("Failed to load settings for key: %s", key);
        return -ENOENT;
    }

    addr[len] = '\0';

    return len;
}

int dashio_save_password(const char *new_addr, const size_t new_addr_len) {
    const char key[] = PASSWORD_KEY;
    int ret = settings_save_one(key, new_addr, new_addr_len);

    if (ret != 0) {
        LOG_ERR("Failed to store dash password %s, error: %d", new_addr, ret);
    }

    return ret;
}

ssize_t dashio_load_password(char *addr, size_t addr_len) {
    const char key[] = PASSWORD_KEY;
    ssize_t len = settings_load_one(key, addr, addr_len - 1); // Reserve space for null terminator

    if (len < 0) {
        LOG_ERR("Failed to load settings for key: %s", key);
        return -ENOENT;
    }

    addr[len] = '\0';

    return len;
}

int dashio_save_device_name(const char *new_name, const size_t new_name_len) {
    const char key[] = DEVICE_NAME_KEY;
    int ret = settings_save_one(key, new_name, new_name_len);

    if (ret != 0) {
        LOG_ERR("Failed to store device name %s, error: %d", new_name, ret);
    }

    return ret;
}

ssize_t dashio_load_device_name(char *name, size_t name_len) {
    const char key[] = DEVICE_NAME_KEY;
    ssize_t len = settings_load_one(key, name, name_len - 1); // Reserve space for null terminator

    if (len <= 0) {
        LOG_ERR("Failed to load settings for key: %s", key);
        return -ENOENT;
    }

    // Null-terminate the string
    name[len] = '\0';

    return len;
}

int dashio_save_device_type(const char *new_device_type, const size_t new_device_type_len) {
    const char key[] = DEVICE_TYPE_KEY;
    int ret = settings_save_one(key, new_device_type, new_device_type_len);

    if (ret != 0) {
        LOG_ERR("Failed to store device type %s, error: %d", new_device_type, ret);
    }
    return ret;
}

ssize_t dashio_load_device_type(char *device_type, size_t device_type_len) {
    const char key[] = DEVICE_TYPE_KEY;
    ssize_t len = settings_load_one(key, device_type, device_type_len - 1); // Reserve space for null terminator

    if (len <= 0) {
        LOG_ERR("Failed to load settings for key: %s", key);
        return -ENOENT;
    }

    // Null-terminate the string
    device_type[len] = '\0';

    return len;
}

// Settings load callback
static int config_settings_set(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg)
{
    const char *next;
    int rc;

    LOG_DBG("Loading setting: %s", key);

    // Parse config1 settings
    if (settings_name_steq(key, "config1", &next) && next) {
        if (settings_name_steq(next, "hash", NULL)) {
            if (len == sizeof(uint64_t)) {
                rc = read_cb(cb_arg, &config_infos[0].stored_hash, len);
                if (rc >= 0) {
                    config_infos[0].has_stored_data = true;
                    LOG_DBG("Loaded config1 hash: 0x%016llx", config_infos[0].stored_hash);
                }
                return rc;
            }
        } else if (settings_name_steq(next, "size", NULL)) {
            if (len == sizeof(size_t)) {
                rc = read_cb(cb_arg, &config_infos[0].stored_size, len);
                LOG_DBG("Loaded config1 size: %d", config_infos[0].stored_size);
                return rc;
            }
        }
        // chunk data is loaded on-demand, not during init
    }

    // Parse config2 settings
    if (settings_name_steq(key, "config2", &next) && next) {
        if (settings_name_steq(next, "hash", NULL)) {
            if (len == sizeof(uint64_t)) {
                rc = read_cb(cb_arg, &config_infos[1].stored_hash, len);
                if (rc >= 0) {
                    config_infos[1].has_stored_data = true;
                    LOG_DBG("Loaded config2 hash: 0x%016llx", config_infos[1].stored_hash);
                }
                return rc;
            }
        } else if (settings_name_steq(next, "size", NULL)) {
            if (len == sizeof(size_t)) {
                rc = read_cb(cb_arg, &config_infos[1].stored_size, len);
                LOG_DBG("Loaded config2 size: %d", config_infos[1].stored_size);
                return rc;
            }
        }
    }

    // Parse config3 settings
    if (settings_name_steq(key, "config3", &next) && next) {
        if (settings_name_steq(next, "hash", NULL)) {
            if (len == sizeof(uint64_t)) {
                rc = read_cb(cb_arg, &config_infos[2].stored_hash, len);
                if (rc >= 0) {
                    config_infos[2].has_stored_data = true;
                    LOG_DBG("Loaded config3 hash: 0x%016llx", config_infos[2].stored_hash);
                }
                return rc;
            }
        } else if (settings_name_steq(next, "size", NULL)) {
            if (len == sizeof(size_t)) {
                rc = read_cb(cb_arg, &config_infos[2].stored_size, len);
                LOG_DBG("Loaded config3 size: %d", config_infos[2].stored_size);
                return rc;
            }
        }
    }

    return 0;
}

// Settings handler
SETTINGS_STATIC_HANDLER_DEFINE(dashio_cfg, "dashio_cfg", NULL, config_settings_set, NULL, NULL);

// Check if config needs to be updated
static bool config_needs_update(uint32_t config_id, const char *data, size_t len)
{
    if (config_id < 1 || config_id > 3) {
        return false;
    }

    struct config_info *info = &config_infos[config_id - 1];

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
        LOG_DBG("Config%d hash changed: 0x%016llx -> 0x%016llx",
                config_id, info->stored_hash, new_hash);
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
        size_t chunk_size = MIN(remaining, CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH);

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
    struct config_info *info = &config_infos[config_id - 1];
    info->stored_hash = hash;
    info->stored_size = len;
    info->has_stored_data = true;

    LOG_INF("Config%d saved to settings: %d bytes in %d chunks", config_id, len, chunk_num);
    return 0;
}

// Main function to save config if needed
// int save_config_if_changed(uint32_t config_id, const char *data, size_t len)
// {
//     if (!data || len == 0) {
//         LOG_WRN("Invalid config data for ID %d", config_id);
//         return -EINVAL;
//     }

//     // Check if update is needed
//     if (!config_needs_update(config_id, data, len)) {
//         LOG_DBG("Config%d is up to date", config_id);
//         return 0;  // No update needed
//     }

//     LOG_INF("Updating config%d in settings (%d bytes)", config_id, len);

//     // Save to settings
//     int rc = save_config_to_settings(config_id, data, len);
//     if (rc < 0) {
//         LOG_ERR("Failed to save config%d to settings: %d", config_id, rc);
//         return rc;
//     }

//     LOG_INF("Config%d successfully saved to settings", config_id);
//     return 1;  // Updated
// }


int cleanup_corrupted_nvs(void){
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

// 1. Debug version of config_needs_update to see what it finds
static bool config_needs_update_debug(uint32_t config_id, const char *data, size_t len)
{
    if (config_id < 1 || config_id > 3) {
        LOG_ERR("Invalid config_id: %d", config_id);
        return false;
    }

    struct config_info *info = &config_infos[config_id - 1];

    LOG_INF("=== Config%d Update Check ===", config_id);
    LOG_INF("has_stored_data: %s", info->has_stored_data ? "true" : "false");
    LOG_INF("stored_size: %d, new_size: %d", info->stored_size, len);
    LOG_INF("stored_hash: 0x%016llx", info->stored_hash);

    if (!info->has_stored_data) {
        LOG_INF("No stored config%d found, update needed", config_id);
        return true;
    }

    // Check if size changed
    if (info->stored_size != len) {
        LOG_INF("Config%d size changed: %d -> %d", config_id, info->stored_size, len);
        return true;
    }

    // Calculate hash of new data
    uint64_t new_hash = fnv1a_hash(data, len);
    LOG_INF("new_hash: 0x%016llx", new_hash);

    // Compare with stored hash
    if (info->stored_hash != new_hash) {
        LOG_INF("Config%d hash changed: 0x%016llx -> 0x%016llx",
                config_id, info->stored_hash, new_hash);
        return true;
    }

    LOG_INF("Config%d unchanged, no update needed", config_id);
    return false;
}

// 2. Settings handler to see what gets loaded
static int config_settings_handler(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg)
{
    LOG_INF("Settings handler called: key='%s', len=%d", key ? key : "NULL", len);

    if (!key) {
        return -ENOENT;
    }

    // Parse config1, config2, config3
    uint32_t config_id = 0;
    const char *suffix = NULL;

    if (strncmp(key, "config1/", 8) == 0) {
        config_id = 1;
        suffix = key + 8;
    } else if (strncmp(key, "config2/", 8) == 0) {
        config_id = 2;
        suffix = key + 8;
    } else if (strncmp(key, "config3/", 8) == 0) {
        config_id = 3;
        suffix = key + 8;
    } else {
        LOG_WRN("Unknown settings key: %s", key);
        return 0; // Ignore unknown keys
    }

    struct config_info *info = &config_infos[config_id - 1];

    if (strcmp(suffix, "size") == 0) {
        if (len != sizeof(size_t)) {
            LOG_ERR("Config%d size entry has wrong length: %d", config_id, len);
            return -EINVAL;
        }

        size_t size;
        int rc = read_cb(cb_arg, &size, sizeof(size));
        if (rc < 0) {
            LOG_ERR("Failed to read config%d size: %d", config_id, rc);
            return rc;
        }

        info->stored_size = size;
        LOG_INF("Loaded config%d size: %d", config_id, size);

    } else if (strcmp(suffix, "hash") == 0) {
        if (len != sizeof(uint64_t)) {
            LOG_ERR("Config%d hash entry has wrong length: %d", config_id, len);
            return -EINVAL;
        }

        uint64_t hash;
        int rc = read_cb(cb_arg, &hash, sizeof(hash));
        if (rc < 0) {
            LOG_ERR("Failed to read config%d hash: %d", config_id, rc);
            return rc;
        }

        info->stored_hash = hash;
        info->has_stored_data = true; // Mark as having data
        LOG_INF("Loaded config%d hash: 0x%016llx", config_id, hash);

    } else if (strncmp(suffix, "chunk/", 6) == 0) {
        // Just log that we found chunk data, don't need to load it here
        LOG_DBG("Found config%d chunk data: %s", config_id, suffix);
    }

    return 0;
}

static struct settings_handler config_settings_handler_struct = {
    .name = "dashio_cfg",
    .h_set = config_settings_handler
};


int init_config_system_debug(void)
{
    LOG_INF("Initializing config system with debug...");

    // Clear all config_info first
    for (int i = 0; i < 3; i++) {
        config_infos[i].has_stored_data = false;
        config_infos[i].stored_size = 0;
        config_infos[i].stored_hash = 0;
    }

    // Initialize settings subsystem
    int rc = settings_subsys_init();
    if (rc) {
        LOG_ERR("Settings subsystem init failed: %d", rc);
        return rc;
    }

    // Register our handler
    rc = settings_register(&config_settings_handler_struct);
    if (rc) {
        LOG_ERR("Settings register failed: %d", rc);
        return rc;
    }

    LOG_INF("Loading settings...");
    rc = settings_load();
    if (rc) {
        LOG_WRN("Settings load returned: %d", rc);
    } else {
        LOG_INF("Settings load completed successfully");
    }

    // Print what we loaded
    for (int i = 0; i < 3; i++) {
        struct config_info *info = &config_infos[i];
        LOG_INF("Config%d loaded: has_data=%s, size=%d, hash=0x%016llx",
                i+1, info->has_stored_data ? "true" : "false",
                info->stored_size, info->stored_hash);
    }

    LOG_INF("Config system initialized");
    return 0;
}

// Simple working version - manually populate config_infos
int config_settings_init(void)
{
    LOG_INF("Initializing config system...");

    // Clear all config_info first
    for (int i = 0; i < 3; i++) {
        config_infos[i].has_stored_data = false;
        config_infos[i].stored_size = 0;
        config_infos[i].stored_hash = 0;
    }

    // Initialize settings subsystem
    int rc = settings_subsys_init();
    if (rc) {
        LOG_ERR("Settings subsystem init failed: %d", rc);
        return rc;
    }

    // Load settings (ignore errors - they're from corrupted entries)
    rc = settings_load();
    LOG_DBG("Settings load returned: %d (ignoring errors)", rc);

    // Manually populate config_infos by loading each config
    const char* size_keys[] = {"dashio_cfg/config1/size", "dashio_cfg/config2/size", "dashio_cfg/config3/size"};
    const char* hash_keys[] = {"dashio_cfg/config1/hash", "dashio_cfg/config2/hash", "dashio_cfg/config3/hash"};

    for (int i = 0; i < 3; i++) {
        size_t size_val = 0;
        uint64_t hash_val = 0;

        int size_rc = settings_load_one(size_keys[i], &size_val, sizeof(size_val));
        int hash_rc = settings_load_one(hash_keys[i], &hash_val, sizeof(hash_val));

        // If both size and hash load successfully, we have stored data
        if (size_rc > 0 && hash_rc > 0) {
            config_infos[i].stored_size = size_val;
            config_infos[i].stored_hash = hash_val;
            config_infos[i].has_stored_data = true;
            LOG_INF("Config%d loaded: size=%d, hash=0x%016llx", i+1, size_val, hash_val);
        } else {
            LOG_DBG("Config%d not found in settings (size_rc=%d, hash_rc=%d)", i+1, size_rc, hash_rc);
        }
    }

    LOG_INF("Config system initialized successfully");
    return 0;
}

int save_config_if_changed(uint32_t config_id, const char *data, size_t len){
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
    return config_needs_update_debug(1, config1_data, strlen(config1_data));
}

int save_config2_if_changed(const char *config2_data)
{
    return save_config_if_changed(2, config2_data, strlen(config2_data));
}

int save_config3_if_changed(const char *config3_data)
{
    return save_config_if_changed(3, config3_data, strlen(config3_data));
}

// // Initialize settings subsystem and load existing data
// int config_settings_init(void) {
//     LOG_INF("Initializing config system...");
//     int rc = settings_subsys_init();
//     if (rc) {
//         LOG_ERR("Settings subsystem init failed: %d", rc);
//         return rc;
//     }

//     // Load existing settings
//     rc = settings_load();
//     if (rc) {
//          LOG_WRN("Settings load failed: %d, attempting cleanup", rc);

//         // Try to clean up and retry
//         rc = cleanup_corrupted_nvs();
//         if (rc) {
//             return rc;
//         }

//         // Retry settings load
//         rc = settings_load();
//         if (rc) {
//             LOG_ERR("Settings load failed after cleanup: %d", rc);
//             return rc;
//         }
//     }

//     LOG_INF("Config settings initialized");
//     return 0;
// }

// int config_settings_init(void)
// {
//     LOG_INF("Initializing config system...");

//     // Clear all config_info first
//     for (int i = 0; i < 3; i++) {
//         config_infos[i].has_stored_data = false;
//         config_infos[i].stored_size = 0;
//         config_infos[i].stored_hash = 0;
//     }

//     // Initialize settings subsystem
//     int rc = settings_subsys_init();
//     if (rc) {
//         LOG_ERR("Settings subsystem init failed: %d", rc);
//         return rc;
//     }

//     LOG_INF("Loading settings (ignoring errors)...");
//     rc = settings_load();
//     LOG_INF("Settings load returned: %d", rc);

//     // Try to manually load some settings to see what's there
//     size_t size_val = 0;
//     uint64_t hash_val = 0;

//     // Test loading config1 size
//     rc = settings_load_one("dashio_cfg/config1/size", &size_val, sizeof(size_val));
//     LOG_INF("Manual load config1 size: rc=%d, value=%d", rc, size_val);

//     // Test loading config1 hash
//     rc = settings_load_one("dashio_cfg/config1/hash", &hash_val, sizeof(hash_val));
//     LOG_INF("Manual load config1 hash: rc=%d, value=0x%016llx", rc, hash_val);

//     LOG_INF("Config system initialized (manual test mode)");
//     return 0;
// }

// Function to load config from settings
int load_config_from_settings(uint32_t config_id, char *buffer, size_t buffer_size)
{
    if (config_id < 1 || config_id > 3) {
        return -EINVAL;
    }

    struct config_info *info = &config_infos[config_id - 1];
    if (!info->has_stored_data) {
        return -ENOENT;
    }

    if (info->stored_size > buffer_size) {
        return -ENOMEM;
    }

    // Determine chunk key prefix
    const char *chunk_key;
    switch (config_id) {
        case 1: chunk_key = CONFIG1_CHUNK_KEY; break;
        case 2: chunk_key = CONFIG2_CHUNK_KEY; break;
        case 3: chunk_key = CONFIG3_CHUNK_KEY; break;
        default: return -EINVAL;
    }

    // Load chunks
    size_t loaded = 0;
    int chunk_num = 0;
    char chunk_key_buf[64];

    while (loaded < info->stored_size) {
        size_t chunk_size = MIN(info->stored_size - loaded, CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH);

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

// Function to send config from settings
int send_config_from_settings(uint32_t config_id, dashio_tx_message_t *tx_message)
{
    if (config_id < 1 || config_id > 3) {
        return -EINVAL;
    }

    struct config_info *info = &config_infos[config_id - 1];
    if (!info->has_stored_data) {
        return -ENOENT;
    }

    // Determine chunk key prefix
    const char *chunk_key;
    switch (config_id) {
        case 1: chunk_key = CONFIG1_CHUNK_KEY; break;
        case 2: chunk_key = CONFIG2_CHUNK_KEY; break;
        case 3: chunk_key = CONFIG3_CHUNK_KEY; break;
        default: return -EINVAL;
    }

    // Load chunks
    size_t loaded = 0;
    int chunk_num = 0;
    char chunk_key_buf[64];

    while (loaded < info->stored_size) {
        size_t chunk_size = MIN(info->stored_size - loaded, CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH);

        snprintf(chunk_key_buf, sizeof(chunk_key_buf), "%s/%d", chunk_key, chunk_num);

        int rc = settings_load_one(chunk_key_buf, tx_message->message, chunk_size);
        if (rc <= 0) {
            LOG_ERR("Failed to load config%d chunk %d", config_id, chunk_num);
            return -EIO;
        }
        tx_message->message_length = chunk_size;

        send_message_internal(tx_message);
        loaded += rc;
        chunk_num++;
    }

    return loaded;
}