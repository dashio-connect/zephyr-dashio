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


int add_to_data_control_buffer(const char *data, size_t length);
void set_data_transfer_state(dashio_data_transfer_state_t state);
ssize_t base64_add_to_data_control_buffer(const char *str, size_t len);
void process_data_message(dashio_rx_msg_t *data_msg);

void set_data_transfer_state(dashio_data_transfer_state_t state);
void dashio_init_data_control_process_state(dashio_data_transfer_state_t state);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_DATA_MANAGER_H */
