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

#ifdef __cplusplus
extern "C" {
#endif

#define DASHIO_JSON_OPTIONAL_INT_SENTINEL   -999999
#define DASHIO_JSON_OPTIONAL_FLOAT_SENTINEL NAN

#define DASHIO_MAX_ACTION_LEN    5
#define DASHIO_MAX_DATA_TYPE_LEN 5


typedef struct dashio_data_json_get_rx {
	char *appID;   // required
	char *devType; // (optional) device type and will only be
		       // checked if it is included in the JSON
	int chunkNum; // required
	int screenNum; //optional - used for CFG
} dashio_data_json_get_rx_t;

static const struct json_obj_descr dashio_data_json_get_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_rx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_rx, chunkNum, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_rx, screenNum, JSON_TOK_NUMBER),
};

typedef struct dashio_data_json_get_tx {
	char *appID;                          //
	char *dataType;                       // (optional) defines different types of data
					                      // subtypes to be transferred. e.g. Modbus = MDB
	int chunkNum;                         // required
	int numChunks;                        // required
	char *hash;                           // optional
} dashio_data_json_get_tx_t;

static const struct json_obj_descr dashio_data_json_get_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_tx, appID, JSON_TOK_STRING),    JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_tx, dataType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_tx, chunkNum, JSON_TOK_NUMBER), JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_tx, numChunks, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_tx, hash, JSON_TOK_STRING),
};

dashio_data_error_code_t encode_data_get_tx(const dashio_data_json_get_tx_t *request,
					    char *json_buf, size_t buf_size);
dashio_data_error_code_t parse_data_get_rx(char *json_str, dashio_data_json_get_rx_t *request);

void set_data_transfer_state(dashio_data_transfer_state_t state);
void dashio_init_data_control_process_state(dashio_data_transfer_state_t state);

int add_to_data_control_buffer(const char *data, size_t length);
void set_data_transfer_state(dashio_data_transfer_state_t state);
ssize_t base64_add_to_data_control_buffer(const char *str, size_t len);

void process_data_message(dashio_rx_msg_t *data_msg);
#ifdef __cplusplus
}
#endif

#endif /* DASHIO_DATA_MANAGER_H */
