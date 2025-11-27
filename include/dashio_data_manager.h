/**
 * @file dashio_data_manager.h
 * @brief dashio data manager implementation
 *
 */

#ifndef DASHIO_DATA_MANAGER_H
#define DASHIO_DATA_MANAGER_H

#include <zephyr/data/json.h>
#include <zephyr/kernel.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <dashio_defines.h>
#include <dashio_controls.h>
#include <dashio.h>
#include <dashio_ota_flash_manager.h>
#include <dashio_internals.h>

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

typedef struct dashio_ddm_msg {
	dashio_controls_t data_type;
	dashio_controls_t data_message_type;
	char json_str[DASHIO_MAX_JSON_DECODE_LEN];
	dashio_connection_t dash_connection;
} dashio_ddm_msg_t;

/* ==================================== JSON Structs ==================================== */

typedef struct dashio_ddm_json_ota_request_rx {
	char *appID;     // required
	char *action;    // required - "INFO", "UPD", "DASH"
	char *devType;   // required - must match this device type
	char *fwVersion; // optional
	char *manuID;    // optional
	char *modelID;   // optional
	int size;        // optional - size in bytes
	int numChunks;   // optional
} dashio_ddm_json_ota_request_rx_t;

static const struct json_obj_descr dashio_ddm_json_request_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_rx, appID, JSON_TOK_STRING),   JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_rx, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_rx, devType, JSON_TOK_STRING), JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_rx, fwVersion, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_rx, manuID, JSON_TOK_STRING),  JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_rx, modelID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_rx, size, JSON_TOK_NUMBER),    JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_rx, numChunks, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_ota_request_tx {
	char *appID;     // required
	char *action;    // required - "INFO", "UPD", "DASH"
	char *fwVersion; // optional
	char *manuID;    // optional
	char *modelID;   // optional
	int chunkSize;   // required
} dashio_ddm_json_ota_request_tx_t;

static const struct json_obj_descr dashio_ddm_json_request_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_tx, appID, JSON_TOK_STRING),     JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_tx, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_tx, fwVersion, JSON_TOK_STRING), JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_tx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_tx, modelID, JSON_TOK_STRING),   JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_request_tx, chunkSize, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_get_rx {
	char *appID;   // required
	char *devType; // (optional) device type and will only be
		       // checked if it is included in the JSON
	int chunkNum; // required
} dashio_ddm_json_get_rx_t;

static const struct json_obj_descr dashio_ddm_json_get_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_rx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_rx, chunkNum, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_get_tx {
	char *appID;                          //
	char *dataType;                       // (optional) defines different types of data
					      // subtypes to be transferred. e.g. Modbus = MDB
	int chunkNum;                         // required
	int numChunks;                        // required
	const char hash[DASHIO_MAX_HASH_LEN]; // optional
} dashio_ddm_json_get_tx_t;

static const struct json_obj_descr dashio_ddm_json_get_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_tx, appID, JSON_TOK_STRING),    JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_tx, dataType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_tx, chunkNum, JSON_TOK_NUMBER), JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_tx, numChunks, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_tx, hash, JSON_TOK_STRING),
};

typedef struct dashio_ddm_json_update_rx {
	char *appID;    //
	int chunkNum;   // required
	char *dataType; // (optional) defines different subtypes
			// types of data to be transferred. e.g.
			// Modbus uses "MS", "DM", "DC.
	char *hash;     // optional
} dashio_ddm_json_update_rx_t;

static const struct json_obj_descr dashio_ddm_json_upd_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_update_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_update_rx, chunkNum, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_update_rx, dataType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_update_rx, hash, JSON_TOK_STRING),
};

typedef struct dashio_ddm_json_update_tx {
	char *appID;  // required
	int chunkNum; // required (typically the last received chunkNumber plus 1)
} dashio_ddm_json_update_tx_t;

static const struct json_obj_descr dashio_ddm_json_upd_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_update_tx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_update_tx, chunkNum, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_ota_svr_info_rx {
	char *devType;   // required
	char *fwVersion; // required
	char *manuID;    // required
	char *modelID;   // required
	int size;        // required
} dashio_ddm_json_ota_svr_info_rx_t;

static const struct json_obj_descr dashio_ddm_json_ota_svr_info_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_info_rx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_info_rx, fwVersion, JSON_TOK_STRING), JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_info_rx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_info_rx, modelID, JSON_TOK_STRING),   JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_info_rx, size, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_ota_svr_info_tx {
	char *devType; // required
	char *manuID;  // required
	char *modelID; // required
} dashio_ddm_json_ota_svr_info_tx_t;

static const struct json_obj_descr dashio_ddm_json_ota_svr_info_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_info_tx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_info_tx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_info_tx, modelID, JSON_TOK_STRING),
};

typedef struct dashio_ddm_json_ota_svr_upd_rx {
	int chunkNum; // required (typically the last received chunkNumber plus 1)
	char *hash;   // optional
} dashio_ddm_json_ota_svr_upd_rx_t;

static const struct json_obj_descr dashio_ddm_json_svr_upd_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_upd_rx, chunkNum, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_upd_rx, hash, JSON_TOK_STRING),
};

typedef struct dashio_ddm_json_ota_svr_upd_tx {
	char *devType;   // required
	char *fwVersion; // required
	char *manuID;    // required
	char *modelID;   // required
	int chunkNum;    // required
} dashio_ddm_json_ota_svr_upd_tx_t;

static const struct json_obj_descr dashio_ddm_json_svr_upd_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_upd_tx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_upd_tx, fwVersion, JSON_TOK_STRING), JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_upd_tx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_upd_tx, modelID, JSON_TOK_STRING),   JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_ota_svr_upd_tx, chunkNum, JSON_TOK_NUMBER),
};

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
/**
 * @brief Parse incoming DDM request JSON message
 *
 * Parses a JSON string containing a DDM request and populates the request structure.
 * Validates that required fields (action, devType) are present.
 *
 * @param json_str JSON string to parse (null-terminated)
 * @param request Pointer to structure to populate with parsed data
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_PARSE_ERROR if json_str or request is NULL, or JSON parsing fails
 * @return DASHIO_DATA_MESSAGE_ERR if required fields are missing
 */
dashio_ddm_error_code_t parse_ddm_request_rx(char *json_str, dashio_ddm_json_ota_request_rx_t *request);

/**
 * @brief Encode DDM request transmission JSON message
 *
 * Encodes a DDM request structure into a JSON string for transmission.
 * Validates that required fields (action, chunkSize) are set before encoding.
 *
 * @param request Pointer to structure containing data to encode
 * @param json_buf Buffer to write JSON string to
 * @param buf_size Size of json_buf in bytes
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_ENCODE_ERR if parameters are NULL, buf_size is 0, or encoding fails
 * @return DASHIO_DATA_MESSAGE_ERR if required fields are not set
 */
dashio_ddm_error_code_t encode_ddm_request_tx(const dashio_ddm_json_ota_request_tx_t *request, char *json_buf, size_t buf_size);

/**
 * @brief Encode DDM get transmission JSON message
 *
 * Encodes a DDM get structure into a JSON string for transmission.
 * Validates that required fields (chunkNum, numChunks) are set before encoding.
 * Optional field dataType will be included if set.
 *
 * @param request Pointer to structure containing data to encode
 * @param json_buf Buffer to write JSON string to
 * @param buf_size Size of json_buf in bytes
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_ENCODE_ERR if parameters are NULL, buf_size is 0, or encoding fails
 * @return DASHIO_DATA_MESSAGE_ERR if required fields are not set
 */
dashio_ddm_error_code_t encode_ddm_get_tx(const dashio_ddm_json_get_tx_t *request, char *json_buf, size_t buf_size);

/**
 * @brief Parse incoming DDM get JSON message
 *
 * Parses a JSON string containing a DDM get message and populates the request structure.
 * Validates that required field (chunkNum) is present. Optional field devType is parsed if present.
 *
 * @param json_str JSON string to parse (null-terminated)
 * @param request Pointer to structure to populate with parsed data
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_PARSE_ERROR if json_str or request is NULL, or JSON parsing fails
 * @return DASHIO_DATA_MESSAGE_ERR if required field chunkNum is missing
 */
dashio_ddm_error_code_t parse_ddm_get_rx(char *json_str, dashio_ddm_json_get_rx_t *request);

/**
 * @brief Parse incoming DDM update JSON message
 *
 * Parses a JSON string containing a DDM update message and populates the request structure.
 * Validates that required field (chunkNum) is present. Optional field dataType is parsed if
 * present.
 *
 * @param json_str JSON string to parse (null-terminated)
 * @param request Pointer to structure to populate with parsed data
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_PARSE_ERROR if json_str or request is NULL, or JSON parsing fails
 * @return DASHIO_DATA_MESSAGE_ERR if required field chunkNum is missing
 */
dashio_ddm_error_code_t parse_ddm_update_rx(char *json_str, dashio_ddm_json_update_rx_t *request);

/**
 * @brief Encode DDM update transmission JSON message
 *
 * Encodes a DDM update structure into a JSON string for transmission.
 * Validates that required field (chunkNum) is set before encoding.
 *
 * @param request Pointer to structure containing data to encode
 * @param json_buf Buffer to write JSON string to
 * @param buf_size Size of json_buf in bytes
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_ENCODE_ERR if parameters are NULL, buf_size is 0, or encoding fails
 * @return DASHIO_DATA_MESSAGE_ERR if required field is not set
 */
dashio_ddm_error_code_t encode_ddm_update_tx(const dashio_ddm_json_update_tx_t *request, char *json_buf, size_t buf_size);

/**
 * @brief Parse incoming server info JSON message
 *
 * Parses a JSON string containing server info and populates the request structure.
 * Validates that all required fields (devType, size, fwVersion..) are present.
 *
 * @param json_str JSON string to parse (null-terminated)
 * @param request Pointer to structure to populate with parsed data
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_PARSE_ERROR if json_str or request is NULL, or JSON parsing fails
 * @return DASHIO_DATA_MESSAGE_ERR if any required field is missing
 */
dashio_ddm_error_code_t parse_ddm_svr_info_rx(char *json_str, dashio_ddm_json_ota_svr_info_rx_t *request);

/**
 * @brief Encode server info transmission JSON message
 *
 * Encodes a server info structure into a JSON string for transmission.
 * Validates that required field (devType) is set before encoding.
 *
 * @param request Pointer to structure containing data to encode
 * @param json_buf Buffer to write JSON string to
 * @param buf_size Size of json_buf in bytes
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_ENCODE_ERR if parameters are NULL, buf_size is 0, or encoding fails
 * @return DASHIO_DATA_MESSAGE_ERR if required field is not set
 */
dashio_ddm_error_code_t encode_ddm_svr_info_tx(const dashio_ddm_json_ota_svr_info_tx_t *request, char *json_buf, size_t buf_size);

/**
 * @brief Parse incoming server update JSON message
 *
 * Parses a JSON string containing server update and populates the request structure.
 * Validates that required field (chunkNum) is present.
 *
 * @param json_str JSON string to parse (null-terminated)
 * @param request Pointer to structure to populate with parsed data
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_PARSE_ERROR if json_str or request is NULL, or JSON parsing fails
 * @return DASHIO_DATA_MESSAGE_ERR if required field is missing
 */
dashio_ddm_error_code_t parse_ddm_svr_upd_rx(char *json_str, dashio_ddm_json_ota_svr_upd_rx_t *request);

/**
 * @brief Encode server update transmission JSON message
 *
 * Encodes a server update structure into a JSON string for transmission.
 * Validates that all required fields (devType, chunkNum, fwVersion) are set before encoding.
 *
 * @param request Pointer to structure containing data to encode
 * @param json_buf Buffer to write JSON string to
 * @param buf_size Size of json_buf in bytes
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_ENCODE_ERR if parameters are NULL, buf_size is 0, or encoding fails
 * @return DASHIO_DATA_MESSAGE_ERR if any required field is not set
 */
dashio_ddm_error_code_t encode_ddm_svr_upd_tx(const dashio_ddm_json_ota_svr_upd_tx_t *request, char *json_buf, size_t buf_size);

void ddm_init(const char *device_id, const char *device_type, send_callback_t send_callback);
int send_ddm_msg(const char *data_type_str, const char *data_message_type_str, const char *json_str, const dashio_connection_t *dash_connection);
int add_to_data_control_buffer(const char *data, size_t length);
void set_data_transfer_state(ddm_data_transfer_state_t state);
ssize_t base64_add_to_data_control_buffer(const char *str, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_DATA_MANAGER_H */
