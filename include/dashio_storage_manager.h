/**
 * @file time_series_storage.h
 * @brief Circular time series storage using CBOR and NVS for Zephyr
 */

#ifndef DASHIO_STORAGE_MANAGER_H
#define DASHIO_STORAGE_MANAGER_H

#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/kernel.h>
#include <zephyr/fs/nvs.h>
#include <zephyr/settings/settings.h>
#include <stdio.h>

#include <dashio_cbors_types.h>
#include <dashio_cbors_encode.h>
#include <dashio_cbors_decode.h>
#include <rtc_utils.h>
#include <dashio_internals.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Queue Configuration */
#define QUEUE_SIZE 8              /* Queue depth for bursty traffic */

#define DSM_MANAGER_STACK_SIZE 3072
#define DSM_MANAGER_PRIORITY 6
#define DSM_HIGH_WATER_MARK 8192  // 8 KB reserve

/* NVS-specific defines */
#define NVS_DSM_PARTITION_ID FIXED_PARTITION_ID(EXT_DATA)


#define FNV_PRIME 16777619
#define FNV_OFFSET_BASIS 2166136261

#define MAX_KEY_SIZE 128

#define MAX_LINE_IDS_PER_ENTRY 12  // Can be dynamic if needed

#define MAX_CBOR_BUF_SIZE 1024
#define DSM_MAX_NUM_LOG_LINES 15 // ((1025 - 16) / 64) ~= 15

typedef enum  {
  DASHIO_DSM_TGRPH,
  DASHIO_DSM_LOG,
  DASHIO_DSM_MAP
} dashio_dsm_control_type;

typedef struct {
    sys_snode_t node;
    uint64_t device_control_hash;  // upper 48 bits from generate_data_id_64
    uint64_t header_data_ids[MAX_LINE_IDS_PER_ENTRY];  // full data_id_64 for each line or track
    size_t header_count;
} control_header_map_t;

/**
 * @brief Structure for timestamp metadata
 */
struct dsm_metadata {
    uint32_t head_index;         /* Current head index in circular buffer */
    uint32_t tail_index;         /* Current tail index in circular buffer */
    uint32_t entry_count;        /* Number of valid entries */
    uint32_t used_bytes;         /* Number of bytes used. */
    time_t oldest_timestamp;     /* Timestamp of oldest stored entry */
    time_t newest_timestamp;     /* Timestamp of newest stored entry */
};

/**
 * @brief Structure for a time series entry
 */
struct dsm_entry {
    time_t timestamp;           /* UTC timestamp in seconds */
    uint64_t data_id;           /* ID representing hash of deviceID, controlID, and if relevent lineID or TrackID*/
    uint16_t cbor_data_len;     /* Length of CBOR data */
    dashio_dsm_control_type control_type;
    uint8_t cbor_data[];        /* CBOR encoded data - flexible array */
};

/**
 * @brief Structure for a time series retrieval
 */
struct dsm_retrieval {
    time_t timestamp;           /* UTC timestamp in seconds */
    dashio_dsm_control_type control_type;
    dashio_connection_t dashio_connection;
    char device_id[32];
    char control_id[32];
    char app_id[32];
};

/**
 * @brief Time series storage handle
 */
struct dsm_storage {
    struct nvs_fs nvs;         /* NVS file system */
    struct dsm_metadata meta;  /* Storage metadata */
    struct k_mutex mutex;      /* Mutex for thread safety */
};

/**
 * @brief Get simple statistics
 */
void dsm_get_stats(uint32_t* allocs, uint32_t* queue_fulls);


bool dsm_start(void (*send_callback)(const char *message, const dashio_connection_t *dashio_connection));
void dsm_task_function(void *p1, void *p2, void *p3);
void dsm_clear_flash(void);


int dsm_save_dash_username(const char *new_addr, const size_t new_addr_len);
ssize_t dsm_load_dash_username(char *addr, size_t addr_len);
int dsm_save_dash_password(const char *new_addr, const size_t new_addr_len);
ssize_t dsm_load_dash_password(char *addr, size_t addr_len);

/**
 * Save device name to persistent storage
 * @param new_name Pointer to the device name string to save
 * @param new_name_len Length of the device name string in bytes
 * @return 0 on success, non-zero error code on failure
 */
int dsm_save_device_name(const char *new_name, const size_t new_name_len);

/**
 * Load device name from persistent storage
 * @param name Buffer to store the loaded device name
 * @param name_len Size of the buffer in bytes
 * @return Length of the loaded string on success, -ENOENT on failure
 */
ssize_t dsm_load_device_name(char *name, size_t name_len);

/**
 * Save device type to persistent storage
 * @param new_device_type Pointer to the device type string to save
 * @param new_device_type_len Length of the device type string in bytes
 * @return 0 on success, non-zero error code on failure
 */
int dsm_save_device_type(const char *new_device_type, const size_t new_device_type_len);

/**
 * Load device type from persistent storage
 * @param device_type Buffer to store the loaded device type
 * @param device_type_len Size of the buffer in bytes
 * @return Length of the loaded string on success, -ENOENT on failure
 */
ssize_t dsm_load_device_type(char *, size_t device_type_len);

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
int dsm_save_timegraph_line(const char *device_id, const char *control_id, const char *line_id, const char *line_name, const char *line_type, const char *color, char axis_side);

/**
 * Load timegraph line information from settings
 *
 * @param hash The hash of the requested line
 * @param line_data Pointer to the TimegraphLine struct to load into
 *
 * @return 0 on success, negative error code otherwise
 */
int dsm_load_timegraph_line(uint64_t hash, struct TimegraphLine *line_data);

/**
 * Delete timegraph line information from settings
 *
 * @param device_id  The device ID
 * @param control_id The control ID
 * @param line_id    The line ID
 *
 * @return 0 on success, negative error code otherwise
 */
int dsm_delete_timegraph_line(const char *device_id, const char *control_id, const char *line_id);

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
bool dsm_store_event_log_entry(const char *device_id, const char *control_id, const char* color_str, char** line_strings, size_t num_lines);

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
int dsm_save_map_track(const char *device_id, const char *control_id, const char *track_id, const char *track_name, const char *color);

/**
 * Delete map track information from settings
 *
 * @param device_id The device ID
 * @param control_id The control ID
 * @param track_id The track ID
 *
 * @return 0 on success, negative error code otherwise
 */
int dsm_delete_map_track(const char *device_id, const char *control_id, const char *track_id);

int dsm_retrieve_data_request(time_t timestamp, const char *app_id,
                             const char *device_id, const dashio_dsm_control_type control_type, const char *control_id, const dashio_connection_t *dashio_connection);

void print_line_info(const struct TimegraphLine *line);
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
bool dsm_store_time_graph_bool_data(const char *device_id, const char *control_id, const char *line_id, bool data);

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
bool dsm_store_time_graph_float_data(const char *device_id, const char *control_id, const char *line_id, float data);


/**
 * @brief Stores array data time graph data point into the storage queue.
 *
 * This function encodes a byte array into CBOR format using the TimegraphData
 * structure, generates a unique data ID from the given identifiers, and enqueues
 * the result for deferred flash storage.
 *
 * @param device_id  Unique device identifier string.
 * @param control_id Control identifier string associated with the data.
 * @param line_id    Optional line identifier string (can be NULL if not applicable).
 * @param data       char array to store.
 * @param data_len   length of the array data.
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_time_graph_array_data(const char *device_id, const char *control_id, const char *line_id, const char *data, size_t data_len);

int retrieve_from_timestamp(
    time_t from_timestamp,
    uint64_t data_id,
    const dashio_connection_t *dash_connection,
    void (*callback)(const dashio_connection_t *dashio_connection, const struct dsm_entry *entry, uint32_t count, char *dash_header),
    char *dash_header
);

uint64_t generate_data_id_64(const char *device_id, const char *control_id, const char *line_id);
#ifdef __cplusplus
}
#endif

#endif /* TIME_SERIES_STORAGE_H */