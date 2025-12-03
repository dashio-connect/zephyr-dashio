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

#include <dashio_internals.h>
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
