/**
 * @file time_series_storage.h
 * @brief Circular time series storage using CBOR and NVS for Zephyr
 */

#ifndef TIME_SERIES_STORAGE_H
#define TIME_SERIES_STORAGE_H

#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/kernel.h>
#if __has_include(<zephyr/kvss/nvs.h>) /* Zephyr 4.4 / NCS 3.4 moved it */
#include <zephyr/kvss/nvs.h>
#else
#include <zephyr/fs/nvs.h>
#endif
#include <zephyr/settings/settings.h>
#include <stdio.h>
#include <dashio_sdu.h>
#include <dash_cbors_types.h>
#include <dash_cbors_encode.h>
#include <dash_cbors_decode.h>
#include "rtc_utils.h"
#include <dashio_internals.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DSM_METADATA_VERSION 3 /* Increment when struct layout changes */

/* Queue Configuration */
#define DSM_QUEUE_SIZE 10 /* Queue depth for bursty traffic */

#ifdef CONFIG_DASHIO_DSM_STACK_SIZE
#define DSM_MANAGER_STACK_SIZE CONFIG_DASHIO_DSM_STACK_SIZE
#else
#define DSM_MANAGER_STACK_SIZE 16384
#endif
#define DSM_MANAGER_PRIORITY   6
#define DSM_HIGH_WATER_MARK    8192 // 8 KB reserve

/* NVS-specific defines */
/* The board's dsm_data_partition, or ext_data */
#if DT_NODE_EXISTS(DT_NODELABEL(dsm_data_partition))
#define DSM_PARTITION_NODELABEL dsm_data_partition
#else
#define DSM_PARTITION_NODELABEL ext_data
#endif
#ifdef PARTITION_ID
#define NVS_DSM_PARTITION_ID PARTITION_ID(DSM_PARTITION_NODELABEL)
#else
#define NVS_DSM_PARTITION_ID FIXED_PARTITION_ID(DSM_PARTITION_NODELABEL)
#endif

#define FNV_PRIME        16777619
#define FNV_OFFSET_BASIS 2166136261

#define MAX_KEY_SIZE 128


/* Bounds struct LogData.tstr0_63[] and the CBOR code's "lines" (see dash_cbors.cddl) */
#define DSM_MAX_NUM_LOG_LINES CONFIG_DASHIO_DSM_MAX_LOG_LINES

typedef enum {
	DASHIO_DSM_TGRPH,
	DASHIO_DSM_LOG,
	DASHIO_DSM_MAP,
	DASHIO_DSM_DELETE /* No data: the server is to clear the line, track or log data_id names */
} dashio_dsm_control_type;


/**
 * @brief Structure for timestamp metadata
 */
struct dsm_metadata {
	uint32_t version;
	uint32_t head_index;             /* next write slot */
	uint32_t last_ack_index;         /* first unsynced entry slot — replaces tail_index */
	uint32_t entry_count;            /* entries between last_ack_index and head */
	uint32_t used_bytes;             /* bytes used — can be derived, kept for convenience */
	time_t newest_timestamp;         /* clock reset guard on write */
	time_t last_ack_timestamp;       /* scan start point, set on server ACK */
	bool sequence_break;             /* send break message on next upload */
	time_t sequence_break_timestamp; /* when the break occurred */
	/*
	 * true iff last_ack_index == head_index because a completed ACK
	 * advanced it there (everything currently stored has been synced).
	 * false iff they're equal only because head_index wrapped back onto
	 * an unmoved last_ack_index (nothing since has been synced).
	 * Cleared on every store, set on every completed ACK — needed
	 * because the two histories leave identical index values behind
	 * and can't be told apart from head_index/last_ack_index alone.
	 */
	bool fully_synced;
};

/**
 * @brief Structure for a time series entry
 */
struct dsm_entry {
	time_t timestamp;       /* UTC timestamp in seconds */
	uint64_t data_id;       /* ID representing hash of deviceID, controlID, and if relevent lineID or
				   TrackID*/
	uint16_t cbor_data_len; /* Length of CBOR data */
	dashio_dsm_control_type control_type;
	uint8_t cbor_data[]; /* CBOR encoded data - flexible array */
};

/**
 * @brief Time series storage handle
 */
/* Largest CBOR data in one entry. A 3-line event log, the largest, is about 237 bytes. */
#define DSM_MAX_ENTRY_DATA CONFIG_DASHIO_DSM_MAX_ENTRY_DATA

/* An entry with room for the largest data: a save queue item, or an entry read back from flash */
union dsm_entry_buf {
	struct dsm_entry entry;
	uint8_t bytes[sizeof(struct dsm_entry) + DSM_MAX_ENTRY_DATA];
};

struct dsm_storage {
	struct nvs_fs nvs;        /* NVS file system */
	struct dsm_metadata meta; /* Storage metadata */
	struct k_mutex mutex;     /* Mutex for thread safety */
};

/**
 * @brief Get simple statistics
 */
void dsm_get_stats(uint32_t *allocs, uint32_t *queue_fulls);
bool dsm_start(send_callback_t send_callback);
void dsm_task_function(void *p1, void *p2, void *p3);
void dsm_clear_flash(void);
void abort_dsm_thread(void);

int dsm_save_dash_username(const char *new_addr, const size_t new_addr_len);
ssize_t dsm_load_dash_username(char *addr, size_t addr_len);
int dsm_save_dash_password(const char *new_addr, const size_t new_addr_len);
ssize_t dsm_load_dash_password(char *addr, size_t addr_len);

int dsm_save_reboot_reason(const char *new_reason, const size_t new_reason_len);
ssize_t dsm_load_reboot_reason(char *reason, size_t reason_len);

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
 * @brief Register a timegraph line at boot
 *
 * Adds a timegraph line to the registry and rebuilds the controlInfo
 * JSON fragment. Must be called before any upload session starts.
 * Multiple lines can be registered under the same control_id.
 *
 * @param device_id   Device ID
 * @param control_id  Timegraph control ID
 * @param line_id     Line ID within the control
 * @param name        Display name of the line
 * @param type        Line type (e.g. "line", "bar")
 * @param color       Line color string
 * @param axis        Axis side ('l' or 'r')
 *
 * @return 0 on success
 * @return -ENOMEM if max controls or lines per control exceeded
 * @return -EINVAL if any required parameter is NULL
 */
int dsm_add_timegraph_line(const char *device_id, const char *control_id, const char *line_id, const char *name, const char *type, const char *color, char axis);

/**
 * @brief Register a map track at boot
 *
 * Adds a map track to the registry and rebuilds the controlInfo
 * JSON fragment. Must be called before any upload session starts.
 *
 * @param device_id   Device ID
 * @param control_id  Map control ID
 * @param track_id    Track ID within the control
 * @param name        Display name of the track
 * @param color       Track color string
 * @param replace     The server keeps only the track's latest point ("action":"replace")
 *
 * @return 0 on success
 * @return -ENOMEM if max map controls exceeded
 * @return -EINVAL if any required parameter is NULL
 */
int dsm_add_map_track(const char *device_id, const char *control_id, const char *track_id, const char *name, const char *color,
		      bool replace);

/**
 * @brief Register a log control at boot
 *
 * Adds a log control ID to the registry and rebuilds the controlInfo
 * JSON fragment. Must be called before any upload session starts.
 *
 * @param device_id   Device ID
 * @param control_id  Log control ID
 *
 * @return 0 on success
 * @return -ENOMEM if max log controls exceeded
 * @return -EINVAL if any required parameter is NULL
 */
int dsm_add_log_id(const char *device_id, const char *control_id);

/**
 * @brief Whether a time graph line, map track or event log is registered
 *
 * @param control_type The control's type
 * @param control_id   The control's ID
 * @param sub_id       The line or track ID; unused for a log
 */
bool dsm_is_stored(dashio_dsm_control_type control_type, const char *control_id,
		   const char *sub_id);

int dsm_retrieve_data_request(time_t timestamp, const char *app_id, const char *device_id, const dashio_dsm_control_type control_type, const char *control_id,
			      const dashio_connection_t *dash_connection);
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
bool dsm_store_event_log_entry(const char *device_id, const char *control_id, const char *color_str, char **line_strings, size_t num_lines);

/**
 * @brief Stores a map point into the storage queue.
 *
 * The track must be registered with dsm_add_map_track().
 *
 * @param device_id  Unique device identifier string.
 * @param control_id Map control identifier string.
 * @param track_id   Track identifier string within the map control.
 * @param latitude   Signed latitude in degrees (negative is south).
 * @param longitude  Signed longitude in degrees (negative is west).
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_map_point(const char *device_id, const char *control_id, const char *track_id, double latitude, double longitude);

/**
 * @brief Queue a delete: the next upload has the server clear everything it holds for the
 *        time graph line, map track (sub_id) or event log (sub_id NULL)
 *
 * A marker in the ring, in order with the values: those stored after it go to the server after
 * the delete. Needs no clock.
 *
 * @return true if queued
 */
bool dsm_store_delete(const char *device_id, const char *control_id, const char *sub_id);

int retrieve_from_timestamp(time_t from_timestamp, uint64_t data_id, const dashio_connection_t *dash_connection,
			    void (*callback)(const dashio_connection_t *dash_connection, const struct dsm_entry *entry, uint32_t count, char *dash_header), char *dash_header);

uint64_t generate_data_id_64(const char *device_id, const char *control_id, const char *line_id);

dashio_ddm_error_code_t ddm_data_sdu_request_handler(const char *json_str, dashio_connection_t *dash_connection);

/**
 * @brief Build a timestamp request message to send to the server
 *
 * Constructs a full SDU REQUEST message containing all registered control IDs
 * and their sub-elements (lines, tracks) to request the server's current
 * timestamps. Sections for control types with no registered controls are
 * omitted entirely.
 *
 * Message format: \tDeviceID\tDATA\tSDU\tREQUEST\t{json}\n
 *
 * @param device_id Device ID string
 * @param buf       Buffer to write the message into
 * @param buf_len   Size of the buffer
 *
 * @return length of the message on success
 * @return -EINVAL if buf or device_id is NULL
 * @return -ENOMEM if buffer is too small
 */
int dsm_build_timestamp_request(char *buf, size_t buf_len);

#ifdef __cplusplus
}
#endif

#endif /* TIME_SERIES_STORAGE_H */
