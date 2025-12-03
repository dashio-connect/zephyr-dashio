/**
 * @file dashio_data.h
 * @brief dashio data control implementation
 *
 */

#ifndef DASHIO_DATA_H
#define DASHIO_DATA_H

#include <zephyr/data/json.h>
#include <zephyr/kernel.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

#include <dashio.h>
#include <dashio_ota_flash_manager.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DDM_OPTIONAL_INT_SENTINEL   -999999
#define DDM_OPTIONAL_FLOAT_SENTINEL NAN

#define DASHIO_MAX_ACTION_LEN    5
#define DASHIO_MAX_DATA_TYPE_LEN 5
#define DDM_PRIORITY             6
#define DDM_RX_QUEUE_SIZE        2

/* ==================================== DDM Errors ==================================== */
typedef enum {
	DASHIO_DATA_CONTINUE = 0,
	DASHIO_DATA_FINISHED = 1,

	/* Data errors (10-19) */
	DASHIO_DATA_MESSAGE_ERROR = 10,
	DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR = 11,
	DASHIO_DATA_REVISION_ERROR = 12,
	DASHIO_DATA_NO_CHUNKS_ERROR = 13,
	DASHIO_DATA_CHUNK_ORDER_ERROR = 14,
	DASHIO_DATA_MEM_OVERFLOW_ERROR = 15,
	DASHIO_DATA_NOT_RECEIVING_ERROR = 16,
	DASHIO_DATA_REQUEST_ERROR = 17,

	/* JSON errors (100-199) */
	DASHIO_JSON_PARSE_ERROR = 100,
	DASHIO_JSON_DECODE_ERROR = 101,
	DASHIO_JSON_INVALID_TEXT_LENGTH = 102,
	DASHIO_JSON_MEMORY_ERROR = 103,
	DASHIO_JSON_ENCODE_ERROR = 104,

	/* OTA errors (200-299) */
	DASHIO_OTA_INVALID_OLD_VERSION = 200,
	DASHIO_OTA_BEGIN_ERROR = 201,
	DASHIO_OTA_WRITE_ERROR = 202,
	DASHIO_OTA_END_ERROR = 203,
	DASHIO_OTA_PARTITION_ERROR = 204,

	/* NVS errors (300-399) */
	DASHIO_NVS_OPEN_ERROR = 300,
	DASHIO_NVS_STORE_ERROR = 301,
	DASHIO_NVS_COMMIT_ERROR = 302
} dashio_ddm_error_code_t;

/* ================================== Transfer Process Structs ==================================== */

typedef enum {
	DDM_TRANSFER_IDLE,
	DDM_TRANSFER_RECEIVING,
	DDM_TRANSFER_SENDING,
	DDM_TRANSFER_ERROR
} ddm_data_transfer_state_t;

typedef struct ddm_process_state {
	uint16_t current_chunk_num;
	uint8_t chunk_retry_counter;
	uint16_t total_number_chunks;
	uint32_t fw_bytes_to_download;
	uint32_t fw_bytes_received;
	ddm_data_transfer_state_t transfer_state;
} ddm_process_state_t;

/* ==================================== Function Definitions ==================================== */

int add_to_data_control_buffer(const char *data, size_t length);
void set_data_transfer_state(ddm_data_transfer_state_t state);
ssize_t base64_add_to_data_control_buffer(const char *str, size_t len);
void process_ddm_message(dashio_rx_msg_t *data_msg);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_DATA_MANAGER_H */
