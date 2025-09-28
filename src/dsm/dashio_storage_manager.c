/**
 * @file dashio_storage_manager.c
 * @brief Implementation of circular time series storage using CBOR and NVS.
 *        Implementation of a settings store for DashIO settings, Timegraph line data, Map tracks, and EventLog data.
 *
 */
#include <zephyr/sys/reboot.h>
#include <zephyr/logging/log.h>
#include <dashio_storage_manager.h>
#include <dashio_internals.h>
#include <rtc_utils.h>
#include <dashio_internals.h>

LOG_MODULE_REGISTER(dashio_storage_manager, CONFIG_DASHIO_DSM_LOG_LEVEL);

/* NVS IDs for storage items */
#define NVS_ID_METADATA      0

static k_tid_t dsm_task_tid = 0;

K_THREAD_STACK_DEFINE(dsm_task_stack_area, CONFIG_DASHIO_DSM_STACK_SIZE);
struct k_thread dsm_task_thread_data;


/* Queue stores pointers to dsm_entry structs */
K_MSGQ_DEFINE(dsm_save_queue, sizeof(struct dsm_entry*), QUEUE_SIZE, 4);

/* Queue stores pointers to dsm_retrieval structs */
K_MSGQ_DEFINE(dsm_retrieve_queue, sizeof(struct dsm_retrieval*), QUEUE_SIZE, 4);

/* Time series storage instance */
static struct dsm_storage dsm_store;

static const uint16_t DSM_ENTRY_BASE_ID = NVS_ID_METADATA + 1;

// #define MAX_NXS_ID 10  // Test value
#define MAX_NXS_ID 0xFFFF

#define MAX_ENTRIES (MAX_NXS_ID - DSM_ENTRY_BASE_ID + 1)

static int dsm_clear_all(struct dsm_storage *storage);

static sys_slist_t track_line_map_list;  // Head of the global line map list

#define MAX_OUT_BUFFER_SIZE 1024

static char *out_buf = NULL;
static size_t offset = 0;

/*****************--Queue Management->********************************************/

/* Simple statistics */
static uint32_t alloc_count = 0;
static uint32_t save_queue_full_count = 0;
static uint32_t retrieve_queue_full_count = 0;

void (*dashio_dsm_send_cb)(const char *message, const dashio_connection_t *dashio_connection) = NULL;

/**
 * @brief Allocate and initialize a dsm_entry
 */
struct dsm_entry* dsm_entry_alloc(time_t timestamp, uint64_t data_id, dashio_dsm_control_type ct,
                                const uint8_t* cbor_data, uint16_t cbor_len)
{
    size_t total_size = sizeof(struct dsm_entry) + cbor_len;
    struct dsm_entry* entry = k_malloc(total_size);

    if (!entry) {
        return NULL;
    }
    entry->timestamp = timestamp;
    entry->data_id = data_id;
    entry->cbor_data_len = cbor_len;
    entry->control_type = ct;
    memcpy(entry->cbor_data, cbor_data, cbor_len);

    alloc_count++;
    return entry;
}

/**
 * @brief Allocate and initialize a dsm_retrieve
 */
struct dsm_retrieval* dsm_retrieve_alloc(
    time_t timestamp,
    const char *app_id,
    const char *device_id,
    const dashio_dsm_control_type control_type,
    const char *control_id,
    const dashio_connection_t *dashio_connection)
{
    struct dsm_retrieval *ptr = k_malloc(sizeof(struct dsm_retrieval));
    if (!ptr) {
        return NULL;  // Return NULL if allocation fails
    }

    // Fill in the timestamp
    ptr->timestamp = timestamp;

    // Copy strings safely using strncpy to prevent buffer overflow
    strncpy(ptr->device_id, device_id ? device_id : "", sizeof(ptr->device_id) - 1);
    ptr->device_id[sizeof(ptr->device_id) - 1] = '\0';  // Ensure null termination

    strncpy(ptr->control_id, control_id ? control_id : "", sizeof(ptr->control_id) - 1);
    ptr->control_id[sizeof(ptr->control_id) - 1] = '\0';  // Ensure null termination

    strncpy(ptr->app_id, app_id ? app_id : "", sizeof(ptr->app_id) - 1);
    ptr->app_id[sizeof(ptr->app_id) - 1] = '\0';  // Ensure null termination

    ptr->control_type = control_type;

    dashio_conn_copy(dashio_connection, &ptr->dashio_connection);
    return ptr;
}

int erase_nvs_partition(void)
{
    const struct flash_area *fa;
    int rc;

    // Get the NVS partition
    rc = flash_area_open(NVS_DSM_PARTITION_ID, &fa);
    if (rc) {
        LOG_ERR("Failed to open flash area: %d\n", rc);
        return rc;
    }
    // Erase the entire partition
    rc = flash_area_erase(fa, 0, fa->fa_size);
    if (rc) {
        LOG_ERR("Failed to erase flash area: %d\n", rc);
    }

    flash_area_close(fa);
    return rc;
}


void reset_nvs() {
  // Assuming NVS_FLASH_DEVICE is defined and points to the flash device
  // and NVS_SECTOR_SIZE and NVS_SECTOR_COUNT are also defined
    erase_nvs_partition();

    LOG_WRN("Preparing for safe reboot...\n");

    // 1. Stop any tasks that write to NVS
    // 2. Wait for pending operations
    k_msleep(200);

    LOG_WRN("Rebooting...\n");
    sys_reboot(SYS_REBOOT_COLD);

}


/**
 * @brief Send dsm_entry to storage manager (non-blocking)
 * @return 0 on success, negative error code on failure
 */
int dsm_send_save_request(struct dsm_entry* entry)
{
    int ret = k_msgq_put(&dsm_save_queue, &entry, K_SECONDS(1));
    if (ret != 0) {
        save_queue_full_count++;
        /* Caller must handle cleanup on failure */
    }
    return ret;
}

/**
 * @brief Convenience function to create and send in one call
 */
int dsm_store_data_request(time_t timestamp, uint64_t data_id, dashio_dsm_control_type ct,
                             const uint8_t* cbor_data, uint16_t cbor_len)
{
    struct dsm_entry* entry = dsm_entry_alloc(timestamp, data_id, ct, cbor_data, cbor_len);
    if (!entry) {
        return -ENOMEM;
    }

    int ret = dsm_send_save_request(entry);
    if (ret != 0) {
        /* Send failed - cleanup */
        LOG_ERR("Failed to send data: %d", ret);
        k_free(entry);
    }
    return ret;
}


/**
 * @brief Send dsm_retrieve to storage manager (non-blocking)
 * @return 0 on success, negative error code on failure
 */
int dsm_send_retrieve_request(struct dsm_retrieval* retrieve)
{
    int ret = k_msgq_put(&dsm_retrieve_queue, &retrieve, K_SECONDS(1));
    if (ret != 0) {
        retrieve_queue_full_count++;
        /* Caller must handle cleanup on failure */
    }
    return ret;
}

int dsm_retrieve_data_request(time_t timestamp, const char *app_id,
                             const char *device_id, const dashio_dsm_control_type control_type, const char *control_id, const dashio_connection_t *dash_connection)
{

    struct dsm_retrieval* dsm_r = dsm_retrieve_alloc(timestamp, app_id, device_id, control_type, control_id, dash_connection);

    if (!dsm_r) {
        LOG_ERR("dsm_retrieve_alloc returned NULL");
        return -ENOMEM;
    }
    int ret = dsm_send_retrieve_request(dsm_r);

    if (ret != 0) {
        LOG_ERR("Failed to send retrieve request data: %d", ret);
        k_free(dsm_r);
    }
    return 0;
}

/**
 * @brief Get simple statistics
 */
void dsm_get_stats(uint32_t* allocs, uint32_t* queue_fulls)
{
    if (allocs) *allocs = alloc_count;
    if (queue_fulls) *queue_fulls = save_queue_full_count;
}

/*****************<-Queue Management--********************************************/


void get_entry_control_type_str(dashio_dsm_control_type ct, char *out_str, size_t str_len){
    switch (ct)
    {
    case DASHIO_DSM_LOG:
        snprintf(out_str, str_len, "LOG");
        break;
    case DASHIO_DSM_MAP:
        snprintf(out_str, str_len, "MAP");
        break;
    case DASHIO_DSM_TGRPH:
        snprintf(out_str, str_len, "TGRPH");
        break;
    default:
        break;
    }
}

/**
 * @brief Load metadata from NVS
 */
static int load_metadata(struct dsm_storage *storage) {
    ssize_t bytes_read, bytes_written;

    /* Attempt to read metadata */
    bytes_read = nvs_read(&storage->nvs, NVS_ID_METADATA, &storage->meta,
                         sizeof(struct dsm_metadata));

    if (bytes_read < 0) {
        if (bytes_read == -ENOENT) {
            /* Metadata doesn't exist yet, initialize with defaults */
            LOG_INF("No metadata found, initializing defaults");

            /* Initialize with default values */
            storage->meta.head_index = 0;
            storage->meta.tail_index = 0;
            storage->meta.entry_count = 0;
            storage->meta.used_bytes = 0;
            storage->meta.oldest_timestamp = 0;
            storage->meta.newest_timestamp = 0;

            /* Write default metadata */
            bytes_written = nvs_write(&storage->nvs, NVS_ID_METADATA, &storage->meta,
                                     sizeof(struct dsm_metadata));
            if (bytes_written < 0) {
                LOG_ERR("Failed to initialize metadata: %d", bytes_written);
                return bytes_written;
            }

            LOG_INF("Metadata initialized successfully");
            return 0;
        } else {
            /* Other read error */
            LOG_ERR("Failed to read metadata: %d", bytes_read);
            return bytes_read;
        }
    } else if (bytes_read != sizeof(struct dsm_metadata)) {
        /* Read succeeded but returned wrong size */
        LOG_ERR("Corrupted metadata size: %zu", bytes_read);

        /* Option 1: Return error */
        // return -EIO;

        /* Option 2: Reinitialize corrupted metadata */
        LOG_WRN("Reinitializing corrupted metadata");

        storage->meta.head_index = 0;
        storage->meta.tail_index = 0;
        storage->meta.entry_count = 0;
        storage->meta.used_bytes = 0;
        storage->meta.oldest_timestamp = 0;
        storage->meta.newest_timestamp = 0;

        bytes_written = nvs_write(&storage->nvs, NVS_ID_METADATA, &storage->meta,
                                 sizeof(struct dsm_metadata));
        if (bytes_written < 0) {
            LOG_ERR("Failed to reinitialize metadata: %d", bytes_written);
            return bytes_written;
        }

        LOG_INF("Metadata reinitialized successfully");
    } else {
        /* Metadata read successfully */
        LOG_INF("Loaded metadata: entries=%d, head=%d, tail=%d, used bytes=%d",
                storage->meta.entry_count, storage->meta.head_index, storage->meta.tail_index, storage->meta.used_bytes);
    }
    return 0;
}

/**
 * @brief Save metadata to NVS
 */
static int save_metadata(struct dsm_storage *storage) {
    int rc;

    rc = nvs_write(&storage->nvs, NVS_ID_METADATA, &storage->meta,
                sizeof(struct dsm_metadata));
    if (rc < 0) {
        LOG_ERR("Failed to save metadata: %d", rc);
        return rc;
    }

    return 0;
}

static int dsm_storage_init(void) {
    int rc;
    /* Initialize mutex */
    k_mutex_init(&dsm_store.mutex);
    /* Initialize NVS */
    rc = nvs_mount(&dsm_store.nvs);
    if (rc) {
        LOG_ERR("NVS mount failed: %d", rc);
        return rc;
    }
    /* Load metadata */
    rc = load_metadata(&dsm_store);
    if (rc) {
        LOG_ERR("Failed to load metadata: %d", rc);
        return rc;
    }
    LOG_INF("Time series storage initialized with %u entries", dsm_store.meta.entry_count);
    return 0;
}

/**
 * @brief Convert ring buffer index to NVS ID
 *
 * This function maps a circular buffer index to a unique NVS ID
 * for storing or retrieving timestamp entries.
 *
 * @param index Index in the circular buffer
 * @return uint16_t NVS ID for the entry
 */
static uint16_t entry_nvs_id(uint32_t index) {
    uint16_t nvs_id = (uint16_t)((index % MAX_ENTRIES) + DSM_ENTRY_BASE_ID);

    // Handle wraparound at MAX_NXS_ID
    if (nvs_id > MAX_NXS_ID - DSM_ENTRY_BASE_ID) {
        nvs_id = DSM_ENTRY_BASE_ID + (nvs_id - (MAX_NXS_ID - DSM_ENTRY_BASE_ID + 1));
    }

    return nvs_id;
}

size_t dsm_get_free_space(struct dsm_storage *storage) {
    size_t total = storage->nvs.sector_size * storage->nvs.sector_count;
    return total - storage->meta.used_bytes;
}

static int store_data_with_dsm_entry(struct dsm_storage *storage, struct dsm_entry *entry) {
    int rc;

    // Validate inputs
    if (!storage || !entry) {
        LOG_ERR("Invalid parameters");
        return -EINVAL;
    }

    size_t full_size = sizeof(struct dsm_entry) + entry->cbor_data_len;

    // Sanity check entry size
    if (entry->cbor_data_len > 4096 || full_size > 8192) {
        LOG_ERR("Entry too large: cbor_len=%u, full_size=%u", entry->cbor_data_len, full_size);
        return -EINVAL;
    }

    // Use timeout instead of K_FOREVER to avoid deadlocks
    rc = k_mutex_lock(&storage->mutex, K_MSEC(5000));
    if (rc != 0) {
        LOG_ERR("Failed to acquire mutex: %d", rc);
        return -EBUSY;
    }

    // Check if timestamp is older than newest stored entry (clock reset protection)
    if (storage->meta.entry_count > 0 && entry->timestamp < storage->meta.newest_timestamp) {
        LOG_WRN("Rejecting entry with old timestamp: %lld < %lld (possible clock reset)",
               (long long)entry->timestamp, (long long)storage->meta.newest_timestamp);
        k_mutex_unlock(&storage->mutex);
        return -ETIME;
    }

    // Validate current state
    if (storage->meta.head_index >= MAX_ENTRIES ||
        storage->meta.tail_index >= MAX_ENTRIES) {
        LOG_ERR("Invalid buffer state: head=%u, tail=%u, max=%u",
               storage->meta.head_index, storage->meta.tail_index, MAX_ENTRIES);
        k_mutex_unlock(&storage->mutex);
        return -EINVAL;
    }

    /* Rotation loop with safety limits */
    uint32_t rotation_count = 0;
    const uint32_t MAX_ROTATIONS = storage->meta.entry_count + 10;

    while ((dsm_get_free_space(storage) < (DSM_HIGH_WATER_MARK + full_size) ||
            storage->meta.entry_count >= MAX_ENTRIES) &&
           storage->meta.entry_count > 0) {

        if (++rotation_count > MAX_ROTATIONS) {
            LOG_ERR("Rotation limit exceeded: %u", rotation_count);
            k_mutex_unlock(&storage->mutex);
            return -ELOOP;
        }

        uint16_t oldest_id = entry_nvs_id(storage->meta.tail_index);

        // Validate NVS ID
        if (oldest_id < DSM_ENTRY_BASE_ID) {
            LOG_ERR("Invalid NVS ID during rotation: %u", oldest_id);
            k_mutex_unlock(&storage->mutex);
            return -EINVAL;
        }

        // Allocate temporary entry (with error handling)
        struct dsm_entry *temp = k_malloc(sizeof(struct dsm_entry));
        if (!temp) {
            LOG_ERR("Failed to allocate temp entry during rotation");
            k_mutex_unlock(&storage->mutex);
            return -ENOMEM;
        }

        // Read entry header to get size info
        rc = nvs_read(&storage->nvs, oldest_id, temp, sizeof(struct dsm_entry));
        if ((uint32_t)rc < sizeof(struct dsm_entry)) {
            LOG_WRN("Failed to read oldest entry at NVS ID %u: %d", oldest_id, rc);
            k_free(temp);
            // Skip this entry and advance tail anyway to avoid infinite loop
            storage->meta.tail_index = (storage->meta.tail_index + 1) % MAX_ENTRIES;
            if (storage->meta.entry_count > 0) {
                storage->meta.entry_count--;
            }
            continue;
        }

        // Validate entry data
        if (temp->cbor_data_len > 4096) {
            LOG_ERR("Corrupted entry detected: cbor_len=%u", temp->cbor_data_len);
            k_free(temp);
            k_mutex_unlock(&storage->mutex);
            return -EILSEQ;
        }

        size_t old_entry_size = sizeof(struct dsm_entry) + temp->cbor_data_len;

        // Optional: Delete from NVS to help with fragmentation
        rc = nvs_delete(&storage->nvs, oldest_id);
        if (rc < 0) {
            LOG_DBG("nvs_delete failed for ID %u: %d (continuing)", oldest_id, rc);
        }

        // Update used bytes tracking
        if (storage->meta.used_bytes >= old_entry_size) {
            storage->meta.used_bytes -= old_entry_size;
        } else {
            LOG_WRN("Used bytes underflow: %u - %u", storage->meta.used_bytes, old_entry_size);
            storage->meta.used_bytes = 0;
        }

        /* Advance tail in circular fashion */
        storage->meta.tail_index = (storage->meta.tail_index + 1) % MAX_ENTRIES;
        storage->meta.entry_count--;

        /* Update oldest timestamp if there are still entries */
        if (storage->meta.entry_count > 0) {
            uint16_t new_tail_id = entry_nvs_id(storage->meta.tail_index);

            // Reuse temp for reading new oldest entry
            rc = nvs_read(&storage->nvs, new_tail_id, temp, sizeof(struct dsm_entry));
            if ((uint32_t)rc >= sizeof(struct dsm_entry)) {
                storage->meta.oldest_timestamp = temp->timestamp;
            } else {
                LOG_WRN("Failed to update oldest timestamp");
            }
        }

        k_free(temp);

        LOG_DBG("Rotated entry at NVS ID %u, %u entries remaining",
               oldest_id, storage->meta.entry_count);
    }

    /* Store new entry */
    uint32_t store_index = storage->meta.head_index;
    uint16_t nvs_id = entry_nvs_id(store_index);

    // Final validation of store NVS ID
    if (nvs_id < DSM_ENTRY_BASE_ID) {
        LOG_ERR("Invalid store NVS ID: %u", nvs_id);
        k_mutex_unlock(&storage->mutex);
        return -EINVAL;
    }

    rc = nvs_write(&storage->nvs, nvs_id, entry, full_size);
    if (rc < 0) {
        LOG_ERR("Failed to write entry at NVS ID %u: %d", nvs_id, rc);
        k_mutex_unlock(&storage->mutex);
        return rc;
    }

    storage->meta.used_bytes += full_size;

    /* Update head index in circular fashion */
    storage->meta.head_index = (storage->meta.head_index + 1) % MAX_ENTRIES;
    storage->meta.entry_count++;

    /* Update timestamps */
    storage->meta.newest_timestamp = entry->timestamp;
    if (storage->meta.entry_count == 1) {
        storage->meta.oldest_timestamp = entry->timestamp;
    }

    // Save metadata (with error handling but don't fail the operation)
    rc = save_metadata(storage);
    if (rc < 0) {
        LOG_WRN("Failed to save metadata: %d (entry was stored successfully)", rc);
    }

    LOG_INF("Stored entry at index %u (NVS ID %u), timestamp %lld, size %u bytes, total entries: %u",
           store_index, nvs_id, (long long)entry->timestamp, full_size,
           storage->meta.entry_count);

    k_mutex_unlock(&storage->mutex);
    return 0;
}


// Validation function to check buffer state
static bool __unused validate_circular_buffer_state(struct dsm_storage *storage) {
    if (!storage) return false;

    // Check bounds
    if (storage->meta.head_index >= MAX_ENTRIES ||
        storage->meta.tail_index >= MAX_ENTRIES) {
        LOG_ERR("Buffer indices out of bounds: head=%u, tail=%u, max=%u",
               storage->meta.head_index, storage->meta.tail_index, MAX_ENTRIES);
        return false;
    }

    // Check entry count consistency
    uint32_t calculated_count;
    if (storage->meta.head_index >= storage->meta.tail_index) {
        calculated_count = storage->meta.head_index - storage->meta.tail_index;
    } else {
        calculated_count = (storage->meta.head_index + MAX_ENTRIES) - storage->meta.tail_index;
    }

    if (calculated_count != storage->meta.entry_count) {
        LOG_WRN("Entry count mismatch: stored=%u, calculated=%u",
               storage->meta.entry_count, calculated_count);
    }
    return true;
}

static int read_dsm_header(struct dsm_storage *storage, struct dsm_entry *header_out, uint16_t nvs_id) {
    int rc = nvs_read(&storage->nvs, nvs_id, header_out, sizeof(struct dsm_entry));
    return (rc == sizeof(struct dsm_entry)) ? 0 : -EIO;
}

static int read_dsm_full_entry(struct dsm_storage *storage, struct dsm_entry **entry_out, uint16_t nvs_id, size_t full_size) {

    struct dsm_entry *entry = k_malloc(full_size);
    if (!entry) return -ENOMEM;

    int rc = nvs_read(&storage->nvs, nvs_id, entry, full_size);
    if ((uint32_t)rc != full_size) {
        k_free(entry);
        return -EIO;
    }

    *entry_out = entry;
    return 0;
}

static int dsm_clear_all(struct dsm_storage *storage) {
    int rc;

    k_mutex_lock(&storage->mutex, K_FOREVER);

    /* Reset metadata */
    storage->meta.head_index = 0;
    storage->meta.tail_index = 0;
    storage->meta.entry_count = 0;
    storage->meta.oldest_timestamp = 0;
    storage->meta.newest_timestamp = 0;

    /* Save metadata */
    rc = save_metadata(storage);

    k_mutex_unlock(&storage->mutex);
    return rc;
}

// New function to generate device-only hash (the "mask")
static uint32_t __unused generate_device_hash(const char *device_id) {
    uint32_t hash = FNV_OFFSET_BASIS;

    // Hash device_id
    if (device_id) {
        while (*device_id) {
            hash ^= (uint8_t)*device_id++;
            hash *= FNV_PRIME;
        }
    }

    // Add separator for better distribution
    hash ^= 0xFF;
    hash *= FNV_PRIME;

    return hash;
}

/**
 * Generates a 64-bit hash ID with embedded device mask.
 *
 * Uses FNV-1a hashing with a 48/16 bit split: upper 48 bits contain the
 * combined device+control hash for masking, lower 16 bits contain the track/line hash.
 *
 * @param device_id Device identifier string (can be NULL)
 * @param control_id Control identifier string (can be NULL)
 * @param header_id Line identifier string (can be NULL)
 * @return 64-bit hash with device+control mask in upper 48 bits
 */
uint64_t generate_data_id_64(const char *device_id, const char *control_id, const char *header_id) {
    uint64_t device_control_hash = FNV_OFFSET_BASIS;
    uint64_t track_line_hash = FNV_OFFSET_BASIS;

    // Hash device_id + control_id together
    if (device_id) {
        while (*device_id) {
            device_control_hash ^= (uint8_t)*device_id++;
            device_control_hash *= FNV_PRIME;
        }
    }

    // Add separator between device and control
    device_control_hash ^= 0xFF;
    device_control_hash *= FNV_PRIME;

    if (control_id) {
        while (*control_id) {
            device_control_hash ^= (uint8_t)*control_id++;
            device_control_hash *= FNV_PRIME;
        }
    }

    // Hash line_id separately
    if (header_id) {
        while (*header_id) {
            track_line_hash ^= (uint8_t)*header_id++;
            track_line_hash *= FNV_PRIME;
        }
    }

    // Combine the two hashes: upper 48 bits for device+control, lower 16 bits for track/line
    return ((device_control_hash & 0xFFFFFFFFFFFF) << 16) | (track_line_hash & 0xFFFF);
}

// Extract device+control portion from the 64-bit hash
static uint64_t extract_device_control_mask_64(uint64_t full_hash) {
    return (full_hash >> 16) & 0xFFFFFFFFFFFF;
}

// Check if two 64-bit hashes have the same device+control
static bool __unused same_device_control_64(uint64_t hash1, uint64_t hash2) {
    return extract_device_control_mask_64(hash1) == extract_device_control_mask_64(hash2);
}

// Generate 48-bit device+control mask for filtering
static uint64_t __unused generate_device_control_mask_64(const char *device_id, const char *control_id) {
    uint64_t device_control_hash = FNV_OFFSET_BASIS;

    if (device_id) {
        while (*device_id) {
            device_control_hash ^= (uint8_t)*device_id++;
            device_control_hash *= FNV_PRIME;
        }
    }

    // Add separator between device and control
    device_control_hash ^= 0xFF;
    device_control_hash *= FNV_PRIME;

    if (control_id) {
        while (*control_id) {
            device_control_hash ^= (uint8_t)*control_id++;
            device_control_hash *= FNV_PRIME;
        }
    }

    return device_control_hash & 0xFFFFFFFFFFFF;
}

static uint64_t generate_line_key(const char *device_id, const char *control_id, const char *line_id, char *key_buf, size_t buf_size)
{
    uint64_t hash = generate_data_id_64(device_id, control_id, line_id);
    uint32_t high = (uint32_t)(hash >> 32);
    uint32_t low = (uint32_t)(hash & 0xFFFFFFFF);

    snprintf(key_buf, buf_size, "tgline/%08x%08x", high, low);
    return hash;
}

void generate_header_key_from_hash(uint64_t hash, char *key_buf, size_t buf_size)
{
    uint32_t high = (uint32_t)(hash >> 32);
    uint32_t low = (uint32_t)(hash & 0xFFFFFFFF);

    snprintf(key_buf, buf_size, "tgline/%08x%08x", high, low);
}

// Generate device+control mask for filtering
static uint64_t __unused get_device_control_mask(const char *device_id, const char *control_id) {
    // Use empty line_id to get just the device+control portion
    uint64_t hash = generate_data_id_64(device_id, control_id, "");
    return hash & 0xFFFFFFFFFFFF0000ULL;  // Clear lower 16 bits
}

control_header_map_t *dsm_get_header_map_get(const char *device_id, const char *control_id) {
    uint64_t dc_hash = extract_device_control_mask_64(generate_data_id_64(device_id, control_id, NULL));

    control_header_map_t *entry;
    SYS_SLIST_FOR_EACH_CONTAINER(&track_line_map_list, entry, node) {
        if (entry->device_control_hash == dc_hash) {
            return entry;
        }
    }
    return NULL;
}

void dsm_line_map_clear(void) {
    control_header_map_t *entry, *tmp;
    SYS_SLIST_FOR_EACH_CONTAINER_SAFE(&track_line_map_list, entry, tmp, node) {
        sys_slist_remove(&track_line_map_list, NULL, &entry->node);
        k_free(entry);
    }
}

void dsm_header_map_add(uint64_t data_id) {
    uint64_t dc_hash = extract_device_control_mask_64(data_id);

    // Search for existing entry
    control_header_map_t *entry;
    SYS_SLIST_FOR_EACH_CONTAINER(&track_line_map_list, entry, node) {
        if (entry->device_control_hash == dc_hash) {
            // Check for existing line_id
            for (size_t i = 0; i < entry->header_count; i++) {
                if (entry->header_data_ids[i] == data_id) {
                    return;  // Already present
                }
            }
            // Add new line_id
            if (entry->header_count < MAX_LINE_IDS_PER_ENTRY) {
                entry->header_data_ids[entry->header_count++] = data_id;
            }
            return;
        }
    }

    // Not found: allocate a new entry
    entry = k_malloc(sizeof(control_header_map_t));
    if (!entry) {
        LOG_ERR("Failed to allocate control_header_map_t");
        return;
    }

    entry->device_control_hash = dc_hash;
    entry->header_data_ids[0] = data_id;
    entry->header_count = 1;
    sys_slist_append(&track_line_map_list, &entry->node);
}

/**
 * Save map track information to settings
 *
 * @param device_id The device ID
 * @param control_id The control ID
 * @param track_id Type of the line
 * @param track_name Type of the line
 * @param color Color of the line
 *
 * @return 0 on success, negative error code otherwise
 */
int dsm_save_map_track(const char *device_id, const char *control_id, const char *track_id,
                           const char *track_name, const char *color) {

    uint8_t cbor_buf[MAX_CBOR_BUF_SIZE];
    char key[MAX_KEY_SIZE];
    size_t encoded_size = 0;
    int rc;

    // Generate the hierarchical key
    uint64_t hash = generate_line_key(device_id, control_id, track_id, key, sizeof(key));
    dsm_header_map_add(hash);

    // Create TimegraphLine struct with the provided data
    struct MapTrack track_data = {0}; // Initialize to zero

    // Set up zcbor_string fields with proper pointer and length
    if (track_id) {
        track_data.track_id.value = (const uint8_t *)track_id;
        track_data.track_id.len = strlen(track_id);
    }

    if (track_name) {
        track_data.track_name.value = (const uint8_t *)track_name;
        track_data.track_name.len = strlen(track_name);
    }

    if (color) {
        track_data.color.value = (const uint8_t *)color;
        track_data.color.len = strlen(color);
    }

    if (cbor_encode_MapTrack(cbor_buf, sizeof(cbor_buf), &track_data, &encoded_size) != ZCBOR_SUCCESS) {
        LOG_ERR("Failed to encode MapTrack line as CBOR for key: %s", key);
        return -EINVAL;
    }

    // Save the CBOR data to settings
    rc = settings_save_one(key, cbor_buf, encoded_size);
    if (rc) {
        LOG_ERR("Failed to save settings key %s: %d", key, rc);
        return rc;
    }

    LOG_INF("Saved MapTrack: %s", key);
    return 0;
}

int dsm_delete_map_track(const char *device_id, const char *control_id, const char *track_id){
    char key[MAX_KEY_SIZE];
    generate_line_key(device_id, control_id, track_id, key, sizeof(key));

    int rc = settings_delete(key);
    if (rc) {
        LOG_ERR("Failed to delete settings key %s: %d", key, rc);
        return rc;
    }
    LOG_INF("Deleted map track line: %s", key);
    return 0;
}



/**
 * Save timegraph line information to settings
 *
 * @param device_id The device ID
 * @param control_id The control ID
 * @param line_name Name of the line
 * @param line_type Type of the line
 * @param color Color of the line
 * @param axis_side Which axis the line uses
 *
 * @return 0 on success, negative error code otherwise
 */
int dsm_save_timegraph_line(const char *device_id, const char *control_id, const char *line_id,
                           const char *line_name, const char *line_type, const char *color,
                           const char axis_side) {
    uint8_t cbor_buf[MAX_CBOR_BUF_SIZE];
    char key[MAX_KEY_SIZE];
    size_t encoded_size = 0;
    int rc;

    // Generate the hierarchical key
    uint64_t hash = generate_line_key(device_id, control_id, line_id, key, sizeof(key));
    dsm_header_map_add(hash);

    // Create TimegraphLine struct with the provided data
    struct TimegraphLine line_data = {0}; // Initialize to zero

    // Set up zcbor_string fields with proper pointer and length
    if (line_id) {
        line_data.line_id.value = (const uint8_t *)line_id;
        line_data.line_id.len = strlen(line_id);
    }

    if (line_name) {
        line_data.line_name.value = (const uint8_t *)line_name;
        line_data.line_name.len = strlen(line_name);
    }

    if (line_type) {
        line_data.line_type.value = (const uint8_t *)line_type;
        line_data.line_type.len = strlen(line_type);
    }

    if (color) {
        line_data.color.value = (const uint8_t *)color;
        line_data.color.len = strlen(color);
    }

    // Assuming axis is also a zcbor_string - if it's just a char, handle differently
    static char axis_str[2];  // Static storage
    axis_str[0] = axis_side;
    axis_str[1] = '\0';
    line_data.axis.value = (const uint8_t *)axis_str;
    line_data.axis.len = 1;

    if (cbor_encode_TimegraphLine(cbor_buf, sizeof(cbor_buf), &line_data, &encoded_size) != ZCBOR_SUCCESS) {
        LOG_ERR("Failed to encode timegraph line as CBOR for key: %s", key);
        return -EINVAL;
    }

    // Save the CBOR data to settings
    rc = settings_save_one(key, cbor_buf, encoded_size);
    if (rc) {
        LOG_ERR("Failed to save settings key %s: %d", key, rc);
        return rc;
    }

    LOG_INF("Saved timegraph line: %s", key);
    return 0;
}

/**
 * Load timegraph line information from settings
 *
 * @param hash The hash of the requested line
 * @param line_data Pointer to the TimegraphLine struct to load into
 *
 * @return 0 on success, negative error code otherwise
 */
int dsm_load_timegraph_line(uint64_t hash, struct TimegraphLine *line_data) {
    char key[MAX_KEY_SIZE];
    uint8_t cbor_buf[MAX_CBOR_BUF_SIZE];

    generate_header_key_from_hash(hash, key, sizeof(key));

    ssize_t len = settings_load_one(key, cbor_buf, sizeof(cbor_buf));
    if (len <= 0) {
        LOG_ERR("Failed to load settings for key: %s", key);
        return -ENOENT;
    }

    if (cbor_decode_TimegraphLine(cbor_buf, (size_t)len, line_data, NULL) != ZCBOR_SUCCESS) {
        LOG_ERR("Failed to decode CBOR data for key: %s", key);
        return -EINVAL;
    }
    return 0;
}

/**
 * Delete timegraph line information from settings
 *
 * @param device_id The device ID
 * @param control_id The control ID
 * @param line_id The line ID
 *
 * @return 0 on success, negative error code otherwise
 */
int dsm_delete_timegraph_line(const char *device_id, const char *control_id, const char *line_id) {
    char key[MAX_KEY_SIZE];
    generate_line_key(device_id, control_id, line_id, key, sizeof(key));

    int rc = settings_delete(key);
    if (rc) {
        LOG_ERR("Failed to delete settings key %s: %d", key, rc);
        return rc;
    }

    LOG_INF("Deleted timegraph line: %s", key);
    return 0;
}

// Check if a specific line exists
bool dsm_timegraph_line_exists(const char *device_id, const char *control_id, const char *line_id) {
    char key[MAX_KEY_SIZE];
    uint8_t dummy_buf[1];

    generate_line_key(device_id, control_id, line_id, key, sizeof(key));

    ssize_t len = settings_load_one(key, dummy_buf, sizeof(dummy_buf));
    return len > 0;
}

void print_line_info(const struct TimegraphLine *line) {
    char line_id_str[32] = {0};
    char line_name_str[101] = {0};
    char line_type_str[8] = {0};
    char color_str[16] = {0};
    char axis_str[2] = {0};

    // Copy with length limits
    memcpy(line_id_str, line->line_id.value, MIN(line->line_id.len, 31));
    memcpy(line_name_str, line->line_name.value, MIN(line->line_name.len, 101));
    memcpy(line_type_str, line->line_type.value, MIN(line->line_type.len, 7));
    memcpy(color_str, line->color.value, MIN(line->color.len, 15));
    memcpy(axis_str, line->axis.value, MIN(line->axis.len, 1));

    LOG_INF("LineID: %s, LineName: %s, LineType: %s, LineColor: %s, LineAxis: %s",
        line_id_str, line_name_str, line_type_str, color_str, axis_str);
}

/**
 * @brief Convert a number_r to string.
 *
 * @param n        Pointer to number_r.
 * @param buf      Output buffer.
 * @param buf_len  Length of output buffer.
 * @return true on success.
 */
static bool __unused number_r_to_string(const struct number_r *n, char *buf, size_t buf_len) {
	if (!n || !buf || buf_len == 0) {
		return false;
	}
	switch (n->number_choice) {
	case number_int_c:
		snprintf(buf, buf_len, "%d", n->Int);
		break;
	case number_float_c:
		snprintf(buf, buf_len, "%.6f", n->Float);
		break;
	default:
		return false;
	}
	return true;
}

/**
 * @brief Convert a TimegraphData value into a string.
 *
 * @param data Pointer to TimegraphData structure.
 * @param buffer Output buffer for the string.
 * @param buffer_size Size of the output buffer in bytes.
 *
 * @return true on success, false on error.
 */
bool timegraph_data_to_string(const struct TimegraphData *data, char *buffer, size_t buffer_size) {
	if (data->bool_char_present && data->is_bool) {
		// Copy the bool_char string directly ("T" or "F")
		size_t len = data->bool_char.bool_char.len;
		if (len >= buffer_size) len = buffer_size - 1;
		memcpy(buffer, data->bool_char.bool_char.value, len);
		buffer[len] = '\0';
	} else if (data->float_val_present) {
		if (data->float_val.float_val.number_choice == number_int_c) {
			snprintf(buffer, buffer_size, "%d", data->float_val.float_val.Int);
		} else if (data->float_val.float_val.number_choice == number_float_c) {
			snprintf(buffer, buffer_size, "%.6f", data->float_val.float_val.Float);
		} else {
			snprintf(buffer, buffer_size, "NaN");
		}
	} else if (data->array_data_present && data->is_array) {
		// Copy array_data string directly
		size_t len = data->array_data.array_data.len;
		if (len >= buffer_size) len = buffer_size - 1;
		memcpy(buffer, data->array_data.array_data.value, len);
		buffer[len] = '\0';
	} else {
		snprintf(buffer, buffer_size, "");
        return false;
	}
    return true;
}

/**
 * @brief Format a TimegraphData record with timestamp as a TSV string.
 *
 * Converts timestamp to ISO8601 UTC format and appends the value from
 * TimegraphData as a CSV line. Uses dynamic memory (k_malloc) only if array_data is present.
 *
 * @param timestamp   The UNIX epoch time (UTC) to format.
 * @param tgd         Pointer to TimegraphData to format.
 * @param out_buf     Output buffer to hold the resulting string.
 * @param out_buf_len Length of the output buffer.
 *
 * @return true on success, false on error (null input, formatting failure, or insufficient space).
 */
bool dashio_format_timegraphData(time_t timestamp, const struct TimegraphData *tgd,
                                char *out_buf, size_t out_buf_len) {
    if (!tgd || !out_buf || out_buf_len == 0) {
        return false;
    }

    char timestamp_str[21];  // "YYYY-MM-DDTHH:MM:SSZ"
    if (!epoch_to_iso8601(timestamp, timestamp_str, sizeof(timestamp_str))) {
        return false;
    }

    size_t data_str_len = 32;  // Default buffer size for bool/int/float
    if (tgd->array_data_present && tgd->is_array) {
        data_str_len = tgd->array_data.array_data.len + 1;  // +1 for null terminator
    }

    char *data_str = NULL;
    bool used_heap = false;

    // Allocate dynamically for large array_data
    if (data_str_len > 32) {
        data_str = k_malloc(data_str_len);
        if (!data_str) {
            return false;
        }
        used_heap = true;
    } else {
        static char local_data_str[32];
        data_str = local_data_str;
    }

    if (!timegraph_data_to_string(tgd, data_str, data_str_len)) {
        if (used_heap) {
            k_free(data_str);
        }
        return false;
    }

    int written = snprintf(out_buf, out_buf_len, "%s,%s\t", timestamp_str, data_str);

    if (used_heap) {
        k_free(data_str);
    }

    return (written > 0 && (size_t)written < out_buf_len);
}

/**
 * @brief Convert a number_r to string (float format always for JSON).
 */
static bool number_r_to_json_string(const struct number_r *n, char *buf, size_t buf_len) {
	if (!n || !buf || buf_len == 0) {
		return false;
	}
	switch (n->number_choice) {
	case number_int_c:
		snprintf(buf, buf_len, "%d", n->Int);
		break;
	case number_float_c:
		snprintf(buf, buf_len, "%.6f", n->Float);  // Use %.6f for JSON float
		break;
	default:
		return false;
	}
	return true;
}

/**
 * @brief Format MapData as JSON with optional fields.
 *
 * JSON format includes:
 * {
 *   "time": "YYYY-MM-DDTHH:MM:SSZ",
 *   "latitude": val,
 *   "longitude": val,
 *   "altitude": val,
 *   "avgeSpeed": val,
 *   "peakSpeed": val,
 *   "course": val,
 *   "distance": val
 * }
 *
 * Only fields with *_present flags are included.
 */
bool dashio_format_mapData(time_t timestamp, const struct MapData *md,
                         char *out_buf, size_t out_buf_len) {
	if (!md || !out_buf || out_buf_len == 0) {
		return false;
	}

	char timestamp_str[21];  // "YYYY-MM-DDTHH:MM:SSZ"
	if (!epoch_to_iso8601(timestamp, timestamp_str, sizeof(timestamp_str))) {
		return false;
	}

	// Buffers for numeric values
	char lat_buf[32], lon_buf[32], alt_buf[32], spd_avg_buf[32], spd_peak_buf[32];
	char course_buf[32], dist_buf[32];

	if (!number_r_to_json_string(&md->lat, lat_buf, sizeof(lat_buf))) return false;
	if (!number_r_to_json_string(&md->lon, lon_buf, sizeof(lon_buf))) return false;
	if (md->alt_present && !number_r_to_json_string(&md->alt.alt, alt_buf, sizeof(alt_buf))) return false;
	if (md->spd_avg_present && !number_r_to_json_string(&md->spd_avg.spd_avg, spd_avg_buf, sizeof(spd_avg_buf))) return false;
	if (md->spd_peak_present && !number_r_to_json_string(&md->spd_peak.spd_peak, spd_peak_buf, sizeof(spd_peak_buf))) return false;
	if (md->course_present && !number_r_to_json_string(&md->course.course, course_buf, sizeof(course_buf))) return false;
	if (md->dist_present && !number_r_to_json_string(&md->dist.dist, dist_buf, sizeof(dist_buf))) return false;

	// Start JSON string
	int written = snprintf(out_buf, out_buf_len,
		"{\"time\":\"%s\",\"latitude\":%s,\"longitude\":%s",
		timestamp_str, lat_buf, lon_buf);
	if (written < 0 || (size_t)written >= out_buf_len) return false;

	size_t remaining = out_buf_len - written;
	char *cursor = out_buf + written;

	// Append optional fields
	if (md->alt_present) {
		int n = snprintf(cursor, remaining, ",\"altitude\":%s", alt_buf);
		if (n < 0 || (size_t)n >= remaining) return false;
		cursor += n;
		remaining -= n;
	}
	if (md->spd_avg_present) {
		int n = snprintf(cursor, remaining, ",\"avgeSpeed\":%s", spd_avg_buf);
		if (n < 0 || (size_t)n >= remaining) return false;
		cursor += n;
		remaining -= n;
	}
	if (md->spd_peak_present) {
		int n = snprintf(cursor, remaining, ",\"peakSpeed\":%s", spd_peak_buf);
		if (n < 0 || (size_t)n >= remaining) return false;
		cursor += n;
		remaining -= n;
	}
	if (md->course_present) {
		int n = snprintf(cursor, remaining, ",\"course\":%s", course_buf);
		if (n < 0 || (size_t)n >= remaining) return false;
		cursor += n;
		remaining -= n;
	}
	if (md->dist_present) {
		int n = snprintf(cursor, remaining, ",\"distance\":%s", dist_buf);
		if (n < 0 || (size_t)n >= remaining) return false;
		cursor += n;
		remaining -= n;
	}

	// Close JSON
	if (remaining < 2) return false;
	strcat(cursor, "}");
	return true;
}

/**
 * @brief Format LogData into JSON format.
 *
 * Output format:
 * {
 *   "time": "YYYY-MM-DDTHH:MM:SSZ",
 *   "color": "color_string",
 *   "lines": ["line1", "line2", ...]
 * }
 *
 * @param timestamp     The UNIX epoch time.
 * @param ld            Pointer to LogData struct.
 * @param out_buf       Output buffer.
 * @param out_buf_len   Length of the output buffer.
 * @return true on success, false on failure.
 */
bool dashio_format_logData(time_t timestamp, const struct LogData *ld,
                         char *out_buf, size_t out_buf_len) {
	if (!ld || !out_buf || out_buf_len == 0) {
		return false;
	}

	char timestamp_str[21];
	if (!epoch_to_iso8601(timestamp, timestamp_str, sizeof(timestamp_str))) {
		return false;
	}

	// Null-terminate color string
	char color_buf[ld->color.len + 1];
	memcpy(color_buf, ld->color.value, ld->color.len);
	color_buf[ld->color.len] = '\0';

	int written = snprintf(out_buf, out_buf_len,
		"{\"time\":\"%s\",\"color\":\"%s\",\"lines\":[",
		timestamp_str, color_buf);
	if (written < 0 || (size_t)written >= out_buf_len) return false;

	size_t remaining = out_buf_len - written;
	char *cursor = out_buf + written;

	for (size_t i = 0; i < ld->tstr0_63_count; ++i) {
		if (i >= 25) break;  // Enforce max of 25 lines

		const struct zcbor_string *line = &ld->tstr0_63[i];

		// Null-terminate line string
		char line_buf[line->len + 1];
		memcpy(line_buf, line->value, line->len);
		line_buf[line->len] = '\0';

		int n = snprintf(cursor, remaining, "%s\"%s\"",
		                 (i > 0) ? "," : "", line_buf);
		if (n < 0 || (size_t)n >= remaining) return false;
		cursor += n;
		remaining -= n;
	}

	// Close JSON object
	if (remaining < 2) return false;
	strcat(cursor, "]}\t");
	return true;
}

void make_timegraph_buffer(const dashio_connection_t *dashio_connection, const struct dsm_entry *entry, uint32_t count, char *header) {
    ARG_UNUSED(count);
    if (!out_buf) {
        out_buf = k_malloc(MAX_OUT_BUFFER_SIZE);
        if (!out_buf) {
            LOG_ERR("Failed to allocate output buffer");
            return;
        }
        offset = 0;

        // Insert header at start
        if (header) {
            size_t header_len = strlen((char *)header);
            if (header_len + 1 >= MAX_OUT_BUFFER_SIZE) {  // +1 for final \n
                LOG_ERR("Header too large for buffer");
                k_free(out_buf);
                out_buf = NULL;
                return;
            }
            memcpy(out_buf, header, header_len);
            offset = header_len;
        }
    }

    char tmp[256];
    struct TimegraphData tgd;

    if (cbor_decode_TimegraphData(entry->cbor_data, entry->cbor_data_len, &tgd, NULL) != ZCBOR_SUCCESS) {
        LOG_ERR("Error decoding TimegraphData CBOR");
        return;
    }

    if (!dashio_format_timegraphData(entry->timestamp, &tgd, tmp, sizeof(tmp))) {
        LOG_ERR("Error formatting TimegraphData");
        return;
    }

    size_t tmp_len = strlen(tmp);
    size_t required_len = tmp_len + 2;  // +2 for '\n' + '\0'

    if (offset + required_len >= MAX_OUT_BUFFER_SIZE) {
        //over write the last \t and add \0
        out_buf[offset-1] = '\n';
        out_buf[offset] = '\0';
        dashio_dsm_send_cb(out_buf, dashio_connection);
        k_free(out_buf);
        out_buf = NULL;
        offset = 0;

        // Reallocate and reinsert header
        out_buf = k_malloc(MAX_OUT_BUFFER_SIZE);
        if (!out_buf) {
            LOG_ERR("Failed to reallocate output buffer");
            return;
        }
        if (header) {
            size_t header_len = strlen((char *)header);
            memcpy(out_buf, header, header_len);
            offset = header_len;
        }
    }

    memcpy(out_buf + offset, tmp, tmp_len);
    offset += tmp_len;
}

void make_log_buffer(const dashio_connection_t *dashio_connection, const struct dsm_entry *entry, uint32_t count, char *header){
    ARG_UNUSED(count);
    if (!out_buf) {
        out_buf = k_malloc(MAX_OUT_BUFFER_SIZE);
        if (!out_buf) {
            LOG_ERR("Failed to allocate output buffer");
            return;
        }
        offset = 0;

        // Insert header at start
        if (header) {
            size_t header_len = strlen((char *)header);
            if (header_len + 1 >= MAX_OUT_BUFFER_SIZE) {  // +1 for final \n
                LOG_ERR("Header too large for buffer");
                k_free(out_buf);
                out_buf = NULL;
                return;
            }
            memcpy(out_buf, header, header_len);
            offset = header_len;
        }
    }

    char tmp[1024];
    struct LogData log_data;

    if (cbor_decode_LogData(entry->cbor_data, entry->cbor_data_len, &log_data, NULL) != ZCBOR_SUCCESS) {
        LOG_ERR("Error decoding LogData CBOR");
        k_free(out_buf);
        out_buf = NULL;
        return;
    }
    if (!dashio_format_logData(entry->timestamp, &log_data, tmp, sizeof(tmp))) {
        LOG_ERR("Error formatting TimegraphData");
        k_free(out_buf);
        out_buf = NULL;
        return;
    }
    size_t tmp_len = strlen(tmp);
    size_t required_len = tmp_len + 2;  // +2 for '\n' + '\0'

    if (offset + required_len >= MAX_OUT_BUFFER_SIZE) {
        //over write the last \t and add \0
        out_buf[offset-1] = '\n';
        out_buf[offset] = '\0';
        dashio_dsm_send_cb(out_buf, dashio_connection);
        k_free(out_buf);
        out_buf = NULL;
        offset = 0;

        // Reallocate and reinsert header
        out_buf = k_malloc(MAX_OUT_BUFFER_SIZE);
        if (!out_buf) {
            LOG_ERR("Failed to reallocate output buffer");
            return;
        }
        if (header) {
            size_t header_len = strlen((char *)header);
            memcpy(out_buf, header, header_len);
            offset = header_len;
        }
    }
    memcpy(out_buf + offset, tmp, tmp_len);
    offset += tmp_len;
}

void make_dsm_buffer_flush(const dashio_connection_t *dashio_connection) {
    if (out_buf && offset > 0) {
        // Replace last character with '\n' if it's a '\t', otherwise append '\n'
        if (out_buf[offset - 1] == '\t') {
            out_buf[offset - 1] = '\n';
        } else {
            if (offset < MAX_OUT_BUFFER_SIZE - 1) {
                out_buf[offset++] = '\n';
            }
        }
        out_buf[offset++] = '\0';
        dashio_dsm_send_cb(out_buf, dashio_connection);
        k_free(out_buf);
        out_buf = NULL;
        offset = 0;
    }
}

void print_data_cbors_info(const struct dsm_entry *entry, uint32_t count, uint8_t *header){
    ARG_UNUSED(count);
    ARG_UNUSED(header);
    char ct[6] = {0};
    get_entry_control_type_str(entry->control_type, ct, sizeof(ct));
    //LOG_HEXDUMP_INF(entry->cbor_data, entry->cbor_data_len, "CBORS:");
    switch(entry->control_type){
        case DASHIO_DSM_TGRPH:{
            struct TimegraphData tgd;
            if(cbor_decode_TimegraphData(entry->cbor_data, entry->cbor_data_len, &tgd, NULL) != ZCBOR_SUCCESS){
                LOG_ERR("Error decoding cbors TimegraphData");
                break;
            }
            char tmp[100];
            if (!dashio_format_timegraphData(entry->timestamp, &tgd, tmp, sizeof(tmp))){
                LOG_ERR("Error in timegraphData decoding.");
            }
            LOG_INF("TGRPH: %s", tmp);
            break;
        }
        case DASHIO_DSM_MAP:{
            struct MapData mp;
            if (cbor_decode_MapData(entry->cbor_data, entry->cbor_data_len, &mp, NULL) != ZCBOR_SUCCESS){
                LOG_ERR("Error decoding cbors mapData");
                break;
            }
            break;
        }
        case DASHIO_DSM_LOG:{
            struct LogData ld;
            if (cbor_decode_LogData(entry->cbor_data, entry->cbor_data_len, &ld, NULL) != ZCBOR_SUCCESS){
                LOG_ERR("Error decoding cbors logData");
                break;
            }
            break;
        }
        default:
            break;
    }
}

/**
 * @brief Stores a boolean time graph data point into the storage queue.
 *
 * This function encodes a boolean value into CBOR format using the TimegraphData
 * structure, generates a unique data ID from the given identifiers, and enqueues
 * the result for deferred flash storage.
 *
 * @param device_id  Unique device identifier string.
 * @param control_id Control identifier string associated with the data.
 * @param line_id    Optional line identifier string (can be NULL if not applicable).
 * @param data       Boolean value to store.
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_time_graph_bool_data(const char *device_id, const char *control_id, const char *line_id, bool data)
{
    // Prepare the TimegraphData structure
    struct TimegraphData tg_data = {0}; // Initialize to zero
    tg_data.is_array = false;
    tg_data.is_bool = true;

    // Set the bool_char as a zcbor_string
    static char bool_str[2]; // Static to ensure it persists
    bool_str[0] = (data == 0) ? 'F' : 'T';
    bool_str[1] = '\0';

    tg_data.bool_char.bool_char.value = (const uint8_t*)bool_str;
    tg_data.bool_char.bool_char.len = 1;
    tg_data.bool_char_present = true;

    // Encode the data to CBOR
    size_t cbor_size = 0;
    uint8_t cbor_buf[MAX_CBOR_BUF_SIZE];

    if (cbor_encode_TimegraphData(cbor_buf, sizeof(cbor_buf), &tg_data, &cbor_size) != ZCBOR_SUCCESS) {
        return false; // Encoding failed
    }

    // Generate a unique data ID for this data point
    uint64_t data_id = generate_data_id_64(device_id, control_id, line_id);

    // Enqueue the encoded data for storage
    int rc = dsm_store_data_request(get_time_time_t(), data_id, DASHIO_DSM_TGRPH, cbor_buf, (uint16_t)cbor_size);
    if (rc == 0) return true;
    return false;
}

/**
 * @brief Stores a float time graph data point into the storage queue.
 *
 * This function encodes a boolean value into CBOR format using the TimegraphData
 * structure, generates a unique data ID from the given identifiers, and enqueues
 * the result for deferred flash storage.
 *
 * @param device_id  Unique device identifier string.
 * @param control_id Control identifier string associated with the data.
 * @param line_id    Optional line identifier string (can be NULL if not applicable).
 * @param data       float value to store.
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_time_graph_float_data(const char *device_id, const char *control_id, const char *line_id, float data){
    // Prepare the TimegraphData structure
    struct TimegraphData tg_data = {0}; // Initialize to zero
    tg_data.is_array = false;
    tg_data.is_bool = false;

    // Set the float value in the nested struct
    tg_data.float_val.float_val.Float = (double)data;  // Cast float to double
    tg_data.float_val.float_val.number_choice = 1;  // Set the union choice
    tg_data.float_val_present = true;  // Set the presence flag

    // Encode the data to CBOR
    size_t cbor_size = 0;
    uint8_t cbor_buf[MAX_CBOR_BUF_SIZE];
    if (cbor_encode_TimegraphData(cbor_buf, sizeof(cbor_buf), &tg_data, &cbor_size) != ZCBOR_SUCCESS) {
        return false; // Encoding failed
    }

    // Generate a unique data ID for this data point
    uint64_t data_id = generate_data_id_64(device_id, control_id, line_id);

    // Enqueue the encoded data for storage
    int rc = dsm_store_data_request(get_time_time_t(), data_id, DASHIO_DSM_TGRPH, cbor_buf, (uint16_t)cbor_size);
    if (rc == 0) return true;
    return false;
}

/**
 * @brief Stores an array of time graph data points into the storage queue.
 *
 * This function encodes a boolean value into CBOR format using the TimegraphData
 * structure, generates a unique data ID from the given identifiers, and enqueues
 * the result for deferred flash storage.
 *
 * @param device_id  Unique device identifier string.
 * @param control_id Control identifier string associated with the data.
 * @param line_id    Optional line identifier string (can be NULL if not applicable).
 * @param data       string array with the format "[n,n,n,n]" where n are the array values"
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_time_graph_array_data(const char *device_id, const char *control_id, const char *line_id, const char *data, size_t data_len){
    // Prepare the TimegraphData structure
    struct TimegraphData tg_data = {0}; // Initialize to zero
    tg_data.is_array = true;
    tg_data.is_bool = false;

    // Set up zcbor_string fields with proper pointer and length
    if (data) {
        tg_data.array_data.array_data.value = data;
        tg_data.array_data.array_data.len = data_len;
        tg_data.array_data_present = true;
    }
    // Set the float value in the nested struct
    // Encode the data to CBOR
    size_t cbor_size = 0;
    uint8_t cbor_buf[MAX_CBOR_BUF_SIZE];
    if (cbor_encode_TimegraphData(cbor_buf, sizeof(cbor_buf), &tg_data, &cbor_size) != ZCBOR_SUCCESS) {
        return false; // Encoding failed
    }

    // Generate a unique data ID for this data point
    uint64_t data_id = generate_data_id_64(device_id, control_id, line_id);

    // Enqueue the encoded data for storage
    int rc = dsm_store_data_request(get_time_time_t(), data_id, DASHIO_DSM_TGRPH, cbor_buf, (uint16_t)cbor_size);
    if (rc == 0) return true;
    return false;
}


// Function to create and populate LogData structure
struct LogData* create_log_data(const char* color_str, char** line_strings, size_t num_lines) {
    // Allocate memory for LogData
    struct LogData* log_data = k_malloc(sizeof(struct LogData));
    if (!log_data) return NULL;

    // Initialize structure
    memset(log_data, 0, sizeof(struct LogData));

    // Set color (max 15 chars as per CDDL)
    log_data->color.value = (uint8_t*)color_str;
    log_data->color.len = strnlen(color_str, 15);

    // Ensure we don't exceed array bounds
    size_t actual_lines = (num_lines > DSM_MAX_NUM_LOG_LINES) ? DSM_MAX_NUM_LOG_LINES : num_lines;

    // Populate lines array
    log_data->tstr0_63_count = actual_lines;
    log_data->line_count = (uint32_t)actual_lines;

    for (size_t i = 0; i < actual_lines; i++) {
        log_data->tstr0_63[i].value = (uint8_t*)line_strings[i];
        log_data->tstr0_63[i].len = strnlen(line_strings[i], 63); // max 63 chars per CDDL
    }
    return log_data;
}

/**
 * @brief Stores a LOG entry into the storage queue.
 *
 * This function encodes LOG entry into a LogData
 * structure, generates a unique data ID from the given identifiers, and enqueues
 * the result for deferred flash storage.
 *
 * @param device_id    Unique device identifier string.
 * @param control_id   Control identifier string associated with the data.
 * @param color_str    Color of the log entry.
 * @param line_strings array of strings representing lines in the log entry,
 * @param num_lines    number of lines in the data
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_event_log_entry(const char *device_id, const char *control_id, const char* color_str, char** line_strings, size_t num_lines){

    struct LogData *log_data = create_log_data(color_str, line_strings, num_lines);
    if (log_data == NULL){
        LOG_ERR("Failed to create LogData");
        return false;
    }
    // Encode the data to CBOR
    size_t cbor_size = 0;
    uint8_t cbor_buf[MAX_CBOR_BUF_SIZE];
    if (cbor_encode_LogData(cbor_buf, sizeof(cbor_buf), log_data, &cbor_size) != ZCBOR_SUCCESS) {
        LOG_ERR("Failed to encode Event LOG into CBOR");
        k_free(log_data);
        return false;
    }
    // Generate a unique data ID for this data point
    uint64_t data_id = generate_data_id_64(device_id, control_id, NULL);

    // Enqueue the encoded data for storage
    int rc = dsm_store_data_request(get_time_time_t(), data_id, DASHIO_DSM_LOG, cbor_buf, (uint16_t)cbor_size);

    if (rc == 0) return true;
    return false;
}

/**
 * Initialize the NVS backend
 *
 * @return 0 on success, negative error code otherwise
 */
static int nvs_backend_init(struct nvs_fs *fs, int fa_id)
{
    int rc;
    const struct flash_area *fa;
    struct flash_pages_info info;

    sys_slist_init(&track_line_map_list);

    /* Get partition information */
    rc = flash_area_open(fa_id, &fa);
    if (rc) {
        LOG_ERR("Failed to open flash area: %d", rc);
        return rc;
    }

    /* Configure NVS */
    fs->offset = fa->fa_off;
    fs->flash_device = fa->fa_dev;

    /* Get sector size */
    rc = flash_get_page_info_by_offs(fs->flash_device, fs->offset, &info);
    if (rc) {
        LOG_ERR("Failed to get page info: %d", rc);
        flash_area_close(fa);
        return rc;
    }

    fs->sector_size = info.size;

    /* Calculate sector count based on partition size */
    fs->sector_count = fa->fa_size / fs->sector_size;

    if (fs->sector_count < 2) {
        LOG_ERR("NVS needs at least two sectors");
        flash_area_close(fa);
        return -EINVAL;
    }

    LOG_INF("NVS setup: offset=0x%x, sector_size=%d, sector_count=%d, total_size=%d bytes",
            (unsigned int)fs->offset, fs->sector_size,fs->sector_count,
            fs->sector_count * fs->sector_size);

    flash_area_close(fa);

    return 0;
}

static int dsm_retrieve_from_timestamp(
    struct dsm_storage *storage,
    time_t from_timestamp,
    const dashio_connection_t *dashio_connection,
    uint64_t data_id,
    void (*callback)(const dashio_connection_t *dashio_connection, const struct dsm_entry *entry, uint32_t count, char *dash_header),
    char *dash_header
) {
    if (!storage || !callback) {
        return -EINVAL;
    }

    int rc = k_mutex_lock(&storage->mutex, K_MSEC(5000));
    if (rc != 0) {
        LOG_ERR("Failed to acquire storage mutex");
        return -EBUSY;
    }

    uint32_t count = 0;

    // Early exit conditions
    if (storage->meta.entry_count == 0) {
        LOG_DBG("No entries in storage");
        goto unlock_exit;
    }

    if (from_timestamp > storage->meta.newest_timestamp) {
        LOG_DBG("Requested timestamp %lld newer than newest entry %lld - no data to return",
                (long long)from_timestamp, (long long)storage->meta.newest_timestamp);
        goto unlock_exit;
    }

    time_t search_timestamp = from_timestamp;

    // Optimize: if requested timestamp is older than our oldest data,
    // we know ALL entries in the buffer are candidates (if they match data_id)
    bool search_all_entries = (search_timestamp <= storage->meta.oldest_timestamp);

    if (search_all_entries) {
        LOG_DBG("Search timestamp %lld is older than oldest entry %lld - will check all entries for data_id match",
                (long long)search_timestamp, (long long)storage->meta.oldest_timestamp);
    }

    // Validate timestamps
    LOG_DBG("Timestamp validation: from_timestamp=%lld, oldest=%lld, newest=%lld, search_timestamp=%lld",
            (long long)from_timestamp, (long long)storage->meta.oldest_timestamp,
            (long long)storage->meta.newest_timestamp, (long long)search_timestamp);

    if (search_timestamp <= 0) {
        LOG_ERR("Invalid search_timestamp: %lld", (long long)search_timestamp);
        goto unlock_exit;
    }

    LOG_DBG("Searching for data_id=0x%llx from timestamp=%lld", (unsigned long long)data_id, (long long)search_timestamp);

    // Improved search strategy: start from head and work backwards
    // This is more efficient for recent data queries
    uint32_t current_index = storage->meta.head_index;
    uint32_t entries_checked = 0;
    uint32_t matches_found = 0;

    while (entries_checked < storage->meta.entry_count) {
        uint16_t nvs_id = entry_nvs_id(current_index);

        // Validate NVS ID
        if (nvs_id < DSM_ENTRY_BASE_ID) {
            LOG_WRN("Invalid NVS ID %u at index %u", nvs_id, current_index);
            // Move to previous entry (circular buffer) and continue
            current_index = (current_index == 0) ? (MAX_ENTRIES - 1) : (current_index - 1);
            entries_checked++;
            continue;
        }

        // Read header first (more efficient than full entry)
        struct dsm_entry header = {0};
        if (!read_dsm_header(storage, &header, nvs_id)) {
            LOG_WRN("Failed to read header at index %u", current_index);
            // Move to previous entry (circular buffer) and continue
            current_index = (current_index == 0) ? (MAX_ENTRIES - 1) : (current_index - 1);
            entries_checked++;
            continue;
        }

        // Debug: Log each entry we're examining
        LOG_DBG("Checking entry at index %u: timestamp=%lld, data_id=0x%llx (search_timestamp=%lld, target_data_id=0x%llx)",
                current_index, (long long)header.timestamp, (unsigned long long)header.data_id,
                (long long)search_timestamp, (unsigned long long)data_id);

        // Increment entries_checked for this valid entry
        entries_checked++;

        // Validate search_timestamp hasn't been corrupted
        if (search_timestamp <= 0) {
            LOG_ERR("search_timestamp corrupted: %lld (original from_timestamp=%lld)",
                    (long long)search_timestamp, (long long)from_timestamp);
            break;
        }

        // Check if this entry matches our criteria
        bool timestamp_match = search_all_entries || (header.timestamp >= search_timestamp);
        bool data_id_match = (header.data_id == data_id);

        if (data_id_match && timestamp_match) {
            // Read full entry only when we have a match
            struct dsm_entry *entry = NULL;
            rc = read_dsm_full_entry(storage, &entry, nvs_id,
                                   header.cbor_data_len + sizeof(struct dsm_entry));

            if (rc == 0 && entry) {
                count++;
                matches_found++;
                callback(dashio_connection, entry, count, dash_header);
                k_free(entry);
                LOG_DBG("Found matching entry %u at timestamp %lld (data_id match: %s, timestamp match: %s)",
                        matches_found, (long long)header.timestamp,
                        data_id_match ? "yes" : "no", timestamp_match ? "yes" : "no");
            } else {
                LOG_WRN("Failed to read full entry at index %u", current_index);
            }
        }
        if (data_id_match && (header.timestamp < search_timestamp)){
            break;
        }
        // Continue searching - don't break early based on timestamp
        // We want to check ALL entries to find everything >= search_timestamp

        // Move to previous entry (circular buffer)
        current_index = (current_index == 0) ? (MAX_ENTRIES - 1) : (current_index - 1);

        // Safety check to prevent infinite loops
        if (entries_checked > MAX_ENTRIES) {
            LOG_ERR("Exceeded maximum entries to check, breaking loop");
            break;
        }
    }

    LOG_DBG("Search complete: checked %u entries, found %u matches", entries_checked, matches_found);

unlock_exit:
    k_mutex_unlock(&storage->mutex);
    return count;
}

void iterate_map_tracks_for_device_control(struct dsm_retrieval *retrieval){
    control_header_map_t *header = dsm_get_header_map_get(retrieval->device_id, retrieval->control_id);
    char key[MAX_KEY_SIZE];
    //struct MapTrack mp;

    if (header->header_count == 0){
        return;
    }

    for(uint32_t i=0; i < header->header_count; i++){
        generate_header_key_from_hash(header->header_data_ids[i], key, sizeof(key));
        LOG_INF("Header hash: %s", key);

        //TODO: Map tacks
    }
}

// TODO:
void iterate_log_for_device_control(struct dsm_retrieval *retrieval){

    uint64_t log_hash = generate_data_id_64(retrieval->device_id, retrieval->control_id, NULL);
    size_t header_len = strlen(retrieval->device_id) +
        strlen(retrieval->control_id) +
        strlen(retrieval->app_id) +
        sizeof("\tLOG\t\t\t") + 1;

    char *header_str = k_malloc(header_len);
    if (!header_str) {
        LOG_ERR("Failed to allocate memory for header");
        return;
    }
    snprintf(header_str, header_len, "\t%s\tLOG\t%s\t%s\t",
        retrieval->device_id,
        retrieval->control_id,
        retrieval->app_id
    );

    int retrieve_rc = dsm_retrieve_from_timestamp(&dsm_store, retrieval->timestamp, &retrieval->dashio_connection,
                                                log_hash,
                                                make_log_buffer,
                                                header_str);

    if (retrieve_rc < 0) {
        LOG_WRN("Failed to retrieve (rc=%d)", retrieve_rc);
        //error_count++;
    } else {
        //processed_count++;
        LOG_INF("Successfully processed log, retrieved %d entries", retrieve_rc);
    }
    // Flush buffer and cleanup
    make_dsm_buffer_flush(&retrieval->dashio_connection);
    k_free(header_str);
}

bool dsm_start(void (*send_callback)(const char *message, const dashio_connection_t *dashio_connection)) {
    if (send_callback != NULL){
        dashio_dsm_send_cb = send_callback;
    }
    int rc;

    /* Initialize settings subsystem */
    rc = settings_subsys_init();
    if (rc < 0) {
        LOG_ERR("Failed to initialize settings subsystem: %d", rc);
        return false;
    }

    /* Load settings from NVS to restore saved values */
    rc = settings_load();
    // start fresh for development
    if (rc < 0) {
        LOG_ERR("Failed to load settings: %d", rc);
        return false;
    }

    /* Initialize the NVS backend for dsm_store */
    rc = nvs_backend_init(&dsm_store.nvs, NVS_DSM_PARTITION_ID);
    if (rc) {
        LOG_ERR("Failed to initialize settings NVS: %d", rc);
        return false;
    }

    rc = dsm_storage_init();
     if (rc < 0) {
         LOG_ERR("Failed to initialize time series storage: %d", rc);
         return false;
     }

    dsm_task_tid = k_thread_create(
        &dsm_task_thread_data,
        dsm_task_stack_area,
        K_THREAD_STACK_SIZEOF(dsm_task_stack_area),
        dsm_task_function,
        NULL,
        NULL,
        NULL,
        DSM_MANAGER_PRIORITY,
        0,
        K_NO_WAIT
    );
    return true;
}

void dsm_clear_flash(void){
    LOG_INF("CLearing Flash");
    reset_nvs();
}

// Helper function to calculate header string length more accurately
static size_t calculate_header_length(const char *device_id, const char *control_id, const char *app_id,
                                    const char *line_id, const char *line_name, const char *line_type,
                                    const char *color, const char *axis) {
    // More precise calculation including tab separators and format string
    return strlen(device_id) + strlen(control_id) + strlen(app_id) +
           strlen(line_id) + strlen(line_name) + strlen(line_type) +
           strlen(color) + strlen(axis) +
           10 + // 9 tabs + 1 null terminator
           6;   // "TGRPH" + safety margin
}

// Main improved loop function
int process_timegraph_headers(struct dsm_retrieval *retrieval) {
    control_header_map_t *header = dsm_get_header_map_get(retrieval->device_id, retrieval->control_id);

    if (!header) {
        LOG_INF("No Stored data for that Line");
        return -EINVAL;
    }

    if (!retrieval) {
        LOG_ERR("Invalid retrieval passed to process_timegraph_headers");
        return -EINVAL;
    }

    uint32_t processed_count = 0;
    uint32_t error_count = 0;

    for (uint32_t i = 0; i < header->header_count; i++) {
        // Generate key (assuming this is still needed)
        char key[64] = {0};  // Assuming reasonable key size
        generate_header_key_from_hash(header->header_data_ids[i], key, sizeof(key));

        // Load timegraph line data
        struct TimegraphLine tgl;
        int rc = dsm_load_timegraph_line(header->header_data_ids[i], &tgl);
        if (rc != 0) {
            LOG_WRN("Failed to load timegraph line for header %d (rc=%d)", i, rc);
            error_count++;
            continue;
        }

        // Extract string data with proper bounds checking
        char line_id_str[32] = {0};
        char line_name_str[101] = {0};    // Increased size for longer names
        char line_type_str[16] = {0};    // Increased size
        char color_str[16] = {0};
        char axis_str[4] = {0};          // Increased size for axis values

        safe_string_copy(line_id_str, sizeof(line_id_str), tgl.line_id.value, tgl.line_id.len);
        safe_string_copy(line_name_str, sizeof(line_name_str), tgl.line_name.value, tgl.line_name.len);
        safe_string_copy(line_type_str, sizeof(line_type_str), tgl.line_type.value, tgl.line_type.len);
        safe_string_copy(color_str, sizeof(color_str), tgl.color.value, tgl.color.len);
        safe_string_copy(axis_str, sizeof(axis_str), tgl.axis.value, tgl.axis.len);

        // Validate required fields
        if (strlen(line_id_str) == 0) {
            LOG_WRN("Empty line_id for header %d, skipping", i);
            error_count++;
            continue;
        }

        // Calculate header length more precisely
        size_t header_len = calculate_header_length(retrieval->device_id, retrieval->control_id,
                                                   retrieval->app_id, line_id_str, line_name_str,
                                                   line_type_str, color_str, axis_str);

        // Allocate header string with error checking
        char *header_str = k_malloc(header_len);
        if (!header_str) {
            LOG_ERR("Failed to allocate %zu bytes for header %d", header_len, i);
            error_count++;
            continue;
        }

        // Format header string with length validation
        uint32_t formatted_len = snprintf(header_str, header_len,
                                   "\t%s\tTGRPH\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t",
                                   retrieval->device_id,
                                   retrieval->control_id,
                                   retrieval->app_id,
                                   line_id_str,
                                   line_name_str,
                                   line_type_str,
                                   color_str,
                                   axis_str);

        if (formatted_len >= header_len) {
            LOG_ERR("Header string truncated for header %d (needed %d, have %zu)",
                    i, formatted_len, header_len);
            k_free(header_str);
            error_count++;
            continue;
        }

        // Retrieve data with the formatted header
        int retrieve_rc = dsm_retrieve_from_timestamp(&dsm_store, retrieval->timestamp, &retrieval->dashio_connection,
                                                header->header_data_ids[i],
                                                make_timegraph_buffer,
                                                header_str);

        if (retrieve_rc < 0) {
            LOG_WRN("Failed to retrieve data for header %d (rc=%d)", i, retrieve_rc);
            error_count++;
        } else {
            processed_count++;
            LOG_INF("Successfully processed header %d, retrieved %d entries", i, retrieve_rc);
        }
        // Flush buffer and cleanup
        make_dsm_buffer_flush(&retrieval->dashio_connection);
        k_free(header_str);
    }

    LOG_INF("Processed %d/%d headers successfully, %d errors",
            processed_count, header->header_count, error_count);

    return processed_count;
}


void dsm_task_function(void *p1, void *p2, void *p3) {
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);
    struct dsm_entry *entry;
    struct dsm_retrieval *retrieval;
    int ret;

    LOG_INF("Dashio storage manager started");

    struct k_poll_event events[] = {
            K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_MSGQ_DATA_AVAILABLE,
                                            K_POLL_MODE_NOTIFY_ONLY,
                                            &dsm_save_queue, 0),
            K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_MSGQ_DATA_AVAILABLE,
                                            K_POLL_MODE_NOTIFY_ONLY,
                                            &dsm_retrieve_queue, 0),
    };

    while (1) {
        // Wait for data to be available in either queue
        // Set up poll events for both message queues

        ret = k_poll(events, ARRAY_SIZE(events), K_FOREVER);
        if (ret != 0) {
            LOG_ERR("Poll failed with error: %d", ret);
            continue;
        }

        // Check which event was triggered and process accordingly

        // Check save queue (events[0])
        if (events[0].state == K_POLL_STATE_MSGQ_DATA_AVAILABLE) {
            // Reset the event state for next poll
            while (k_msgq_get(&dsm_save_queue, &entry, K_NO_WAIT) == 0) {
                LOG_DBG("Retrieved from queue: timestamp=%lld, data_id=%llu, type=%d, cbor_data_len=%u",
                entry->timestamp, entry->data_id, entry->control_type, entry->cbor_data_len);
                LOG_HEXDUMP_DBG(entry->cbor_data, entry->cbor_data_len, "CBOR:");
                store_data_with_dsm_entry(&dsm_store, entry);
                k_free(entry);
            }
            events[0].state = K_POLL_STATE_NOT_READY;
        }

        // Check retrieve queue (events[1])
        if (events[1].state == K_POLL_STATE_MSGQ_DATA_AVAILABLE) {
            // Reset the event state for next poll

            while (k_msgq_get(&dsm_retrieve_queue, &retrieval, K_NO_WAIT) == 0) {
                LOG_INF("Retrieving from flash: timestamp=%lld, appID: %s, deviceID: %s, controlType: %d, controlID: %s, connectionType: %d",
                       retrieval->timestamp, retrieval->app_id, retrieval->device_id,
                       retrieval->control_type, retrieval->control_id, retrieval->dashio_connection.connection);

                switch (retrieval->control_type) {
                    case DASHIO_DSM_TGRPH:
                        process_timegraph_headers(retrieval);
                        break;
                    case DASHIO_DSM_MAP:
                        iterate_map_tracks_for_device_control(retrieval);
                        break;
                    case DASHIO_DSM_LOG:
                        iterate_log_for_device_control(retrieval);
                        break;
                    default:
                        break;
                }
                k_free(retrieval);
            }
            events[1].state = K_POLL_STATE_NOT_READY;
        }
    }

    return;
}
