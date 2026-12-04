/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The storage manager (src/dsm/dashio_storage_manager.c): time graph values, event log entries
 * and map points kept in flash and uploaded to the Dash server. Applications use the
 * dashio_store_* API in dashio.h; this is the library's side.
 */

#ifndef DASHIO_STORAGE_MANAGER_H
#define DASHIO_STORAGE_MANAGER_H

#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/kernel.h>
#if __has_include(<zephyr/kvss/nvs.h>) /* Zephyr 4.4 / NCS 3.4 moved it */
#include <zephyr/kvss/nvs.h>
#else
#include <zephyr/fs/nvs.h>
#endif
#include <dashio_sdu.h>
#include <dashio_internals.h>

#ifdef __cplusplus
extern "C" {
#endif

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

/* An entry's kind. Stored in flash: don't reorder. */
typedef enum {
	DASHIO_DSM_TGRPH,
	DASHIO_DSM_LOG,
	DASHIO_DSM_MAP,
	DASHIO_DSM_DELETE /* No data: the server is to clear the line, track or log */
} dashio_dsm_control_type;

/* Start the storage manager's thread; it sends SDU messages with send_callback */
bool dsm_start(send_callback_t send_callback);

/* Stop the thread before its flash is erased (a factory reset) */
void abort_dsm_thread(void);

/*
 * Register what's stored, before an upload starts. A time graph has lines, a map tracks
 * (replace: the server keeps only the latest point, "action":"replace"). 0, -ENOMEM past the
 * Kconfig limits, -EINVAL for a NULL argument.
 */
int dsm_add_timegraph_line(const char *control_id, const char *line_id, const char *name,
			   const char *type, const char *color, char axis);
int dsm_add_map_track(const char *control_id, const char *track_id, const char *name,
		      const char *color, bool replace);
int dsm_add_log_id(const char *control_id);

/* Whether a time graph line, map track or event log (sub_id unused) is registered */
bool dsm_is_stored(dashio_dsm_control_type control_type, const char *control_id,
		   const char *sub_id);

/*
 * Queue a value for the thread to write to flash, stamped with the time now. Each waits up to
 * 2 s while the queue is full; true if queued. The line, track or log must be registered, or the
 * upload skips it.
 */
bool dsm_store_time_graph_bool_data(const char *control_id, const char *line_id, bool data);
bool dsm_store_time_graph_float_data(const char *control_id, const char *line_id, float data);
/* data: the values as text, "[n,n,n]" */
bool dsm_store_time_graph_array_data(const char *control_id, const char *line_id, const char *data,
				     size_t data_len);
bool dsm_store_event_log_entry(const char *control_id, const char *color_str, char **line_strings,
			       size_t num_lines);
bool dsm_store_map_point(const char *control_id, const char *track_id, double latitude,
			 double longitude);

/*
 * Queue a delete: the next upload has the server clear everything it holds for the time graph
 * line, map track (sub_id) or event log (sub_id NULL). A marker in the ring, in order with the
 * values: those stored after it go to the server after the delete. Needs no clock.
 */
bool dsm_store_delete(const char *control_id, const char *sub_id);

/* The server's SDU REQUEST, ACK and NACK go to ddm_data_sdu_*_handler() (dashio_sdu.h) */

/*
 * The SDU REQUEST asking the server for its newest time of each registered line, track and log:
 * \t<device ID>\tDATA\tSDU\tREQUEST\t{json}\n. Its length, or -ENOMEM if buf is too small.
 */
int dsm_build_timestamp_request(char *buf, size_t buf_len);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_STORAGE_MANAGER_H */
