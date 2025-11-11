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

#define DDM_OPTIONAL_INT_SENTINEL   -999999
#define DDM_OPTIONAL_FLOAT_SENTINEL NAN

#define DASHIO_MAX_ACTION_LEN    5
#define DASHIO_MAX_DATA_TYPE_LEN 5

/*============= DDM Errors ==================*/
typedef enum {
	DASHIO_DATA_CONTINUE = 0,
	DASHIO_DATA_FINISHED = 1,

	/* Data errors (10-19) */
	DASHIO_DATA_MESSAGE_ERR = 10,
	DASHIO_DATA_INVALID_DEVICE_TYPE_ERR = 11,
	DASHIO_DATA_REVISION_ERR = 12,
	DASHIO_DATA_NO_CHUNKS_ERR = 13,
	DASHIO_DATA_INCORRECT_CHUNK_ORDER = 14,
	DASHIO_DATA_MEM_OVERFLOW = 15,
	DASHIO_DATA_NOT_RECEIVING = 16,

	/* JSON errors (100-199) */
	DASHIO_JSON_PARSE_ERROR = 100,
	DASHIO_JSON_DECODE_ERR = 101,
	DASHIO_JSON_INVALID_TEXT_LENGTH = 102,
	DASHIO_JSON_ENCODE_ERR = 103,

	/* OTA errors (200-299) */
	DASHIO_OTA_INVALID_OLD_VERSION = 200,
	DASHIO_OTA_BEGIN_ERR = 201,
	DASHIO_OTA_WRITE_ERR = 202,
	DASHIO_OTA_END_ERR = 203,
	DASHIO_OTA_PARTITION_ERR = 204,

	/* NVS errors (300-399) */
	DASHIO_NVS_OPEN_ERR = 300,
	DASHIO_NVS_STORE_ERR = 301,
	DASHIO_NVS_COMMIT_ERR = 302
} dashio_ddm_error_code_t;

/*============= JSON Structs ==================*/

typedef struct dashio_ddm_json_request_rx {
	const char appID[DASHIO_MAX_APP_ID_LEN];        // required - "INFO", "UPD", "DASH"
	const char action[DASHIO_MAX_ACTION_LEN];       // required - "INFO", "UPD", "DASH"
	const char devType[DASHIO_MAX_DEVICE_TYPE_LEN]; // required - must match this device type
	int size;                                       // optional - size in bytes
	int numChunks;                                  // optional
	int revision;                                   // optional
} dashio_ddm_json_request_rx_t;

static const struct json_obj_descr dashio_ddm_json_request_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_request_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_request_rx, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_request_rx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_request_rx, size, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_request_rx, numChunks, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_request_rx, revision, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_request_tx {
	const char appID[DASHIO_MAX_APP_ID_LEN];  // required - "INFO", "UPD", "DASH"
	const char action[DASHIO_MAX_ACTION_LEN]; // required - "INFO", "UPD"
	int chunkSize;                            // required
} dashio_ddm_json_request_tx_t;

static const struct json_obj_descr dashio_ddm_json_request_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_request_tx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_request_tx, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_request_tx, chunkSize, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_get_rx {
	const char appID[DASHIO_MAX_APP_ID_LEN];        // required - "INFO", "UPD", "DASH"
	const char devType[DASHIO_MAX_DEVICE_TYPE_LEN]; // (optional) device type and will only be
							// checked if it is included in the JSON
	int chunkNum;                                   // required
} dashio_ddm_json_get_rx_t;

static const struct json_obj_descr dashio_ddm_json_get_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_rx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_rx, chunkNum, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_get_tx {
	const char appID[DASHIO_MAX_APP_ID_LEN]; // required - "INFO", "UPD", "DASH"
	const char
		dataType[DASHIO_MAX_DATA_TYPE_LEN]; // (optional) defines different types of data
						    // subtypes to be transferred. e.g. Modbus = MDB
	int chunkNum;                               // required
	int numChunks;                              // required
	const char hash[DASHIO_MAX_HASH_LEN]        // optional
} dashio_ddm_json_get_tx_t;

static const struct json_obj_descr dashio_ddm_json_get_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_tx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_tx, dataType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_tx, chunkNum, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_tx, numChunks, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_get_tx, hash, JSON_TOK_STRING),
};

typedef struct dashio_ddm_json_upd_rx {
	const char appID[DASHIO_MAX_APP_ID_LEN];       // required - "INFO", "UPD", "DASH"
	int chunkNum;                                  // required
	const char dataType[DASHIO_MAX_DATA_TYPE_LEN]; // (optional) defines different subtypes
						       // types of data to be transferred. e.g.
						       // Modbus uses "MS", "DM", "DC.
	const char hash[DASHIO_MAX_HASH_LEN];          // optional
} dashio_ddm_json_upd_rx_t;

static const struct json_obj_descr dashio_ddm_json_upd_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_upd_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_upd_rx, chunkNum, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_upd_rx, dataType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_upd_rx, hash, JSON_TOK_STRING),
};

typedef struct dashio_ddm_json_upd_tx {
	const char appID[DASHIO_MAX_APP_ID_LEN]; // required - "INFO", "UPD", "DASH"
	int chunkNum; // required (typically the last received chunkNumber plus 1)
} dashio_ddm_json_upd_tx_t;

static const struct json_obj_descr dashio_ddm_json_upd_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_upd_tx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_upd_tx, chunkNum, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_svr_info_rx {
	const char appID[DASHIO_MAX_APP_ID_LEN];        // required - "INFO", "UPD", "DASH"
	const char devType[DASHIO_MAX_DEVICE_TYPE_LEN]; // required
	int size;                                       // required
	int revision;                                   // required
} dashio_ddm_json_svr_info_rx_t;

static const struct json_obj_descr dashio_ddm_json_svr_info_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_info_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_info_rx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_info_rx, size, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_info_rx, revision, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_svr_info_tx {
	const char appID[DASHIO_MAX_APP_ID_LEN];        // required - "INFO", "UPD", "DASH"
	const char devType[DASHIO_MAX_DEVICE_TYPE_LEN]; // required
} dashio_ddm_json_svr_info_tx_t;

static const struct json_obj_descr dashio_ddm_json_svr_info_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_info_tx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_info_tx, devType, JSON_TOK_STRING),
};

typedef struct dashio_ddm_json_svr_upd_rx {
	const char appID[DASHIO_MAX_APP_ID_LEN]; // required - "INFO", "UPD", "DASH"
	int chunkNum; // required (typically the last received chunkNumber plus 1)
} dashio_ddm_json_svr_upd_rx_t;

static const struct json_obj_descr dashio_ddm_json_svr_upd_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_upd_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_upd_rx, chunkNum, JSON_TOK_NUMBER),
};

typedef struct dashio_ddm_json_svr_upd_tx {
	const char appID[DASHIO_MAX_APP_ID_LEN];        // required - "INFO", "UPD", "DASH"
	const char devType[DASHIO_MAX_DEVICE_TYPE_LEN]; // required
	int chunkNum;                                   // required
	int revision;                                   // required
} dashio_ddm_json_svr_upd_tx_t;

static const struct json_obj_descr dashio_ddm_json_svr_upd_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_upd_tx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_upd_tx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_upd_tx, chunkNum, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_json_svr_upd_tx, revision, JSON_TOK_NUMBER),
};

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
dashio_error_code_t parse_ddm_request_rx(const char *json_str, dashio_ddm_json_request_t *request);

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
dashio_error_code_t encode_ddm_request_tx(const dashio_ddm_json_request_tx_t *request,
					  char *json_buf, size_t buf_size);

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
dashio_error_code_t encode_ddm_get_tx(const dashio_ddm_json_get_tx_t *request, char *json_buf,
				      size_t buf_size);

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
dashio_error_code_t parse_ddm_get_rx(const char *json_str, dashio_ddm_json_get_rx_t *request);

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
dashio_error_code_t parse_ddm_upd_rx(const char *json_str, dashio_ddm_json_upd_rx_t *request);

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
dashio_error_code_t encode_ddm_upd_tx(const dashio_ddm_json_upd_tx_t *request, char *json_buf,
				      size_t buf_size);

/**
 * @brief Parse incoming server info JSON message
 *
 * Parses a JSON string containing server info and populates the request structure.
 * Validates that all required fields (devType, size, revision) are present.
 *
 * @param json_str JSON string to parse (null-terminated)
 * @param request Pointer to structure to populate with parsed data
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_PARSE_ERROR if json_str or request is NULL, or JSON parsing fails
 * @return DASHIO_DATA_MESSAGE_ERR if any required field is missing
 */
dashio_error_code_t parse_ddm_svr_info_rx(const char *json_str,
					  dashio_ddm_json_svr_info_rx_t *request);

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
dashio_error_code_t encode_ddm_svr_info_tx(const dashio_ddm_json_svr_info_tx_t *request,
					   char *json_buf, size_t buf_size);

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
dashio_error_code_t parse_ddm_svr_upd_rx(const char *json_str,
					 dashio_ddm_json_svr_upd_rx_t *request);

/**
 * @brief Encode server update transmission JSON message
 *
 * Encodes a server update structure into a JSON string for transmission.
 * Validates that all required fields (devType, chunkNum, revision) are set before encoding.
 *
 * @param request Pointer to structure containing data to encode
 * @param json_buf Buffer to write JSON string to
 * @param buf_size Size of json_buf in bytes
 *
 * @return DASHIO_DATA_CONTINUE on success
 * @return DASHIO_JSON_ENCODE_ERR if parameters are NULL, buf_size is 0, or encoding fails
 * @return DASHIO_DATA_MESSAGE_ERR if any required field is not set
 */
dashio_error_code_t encode_ddm_svr_upd_tx(const dashio_ddm_json_svr_upd_tx_t *request,
					  char *json_buf, size_t buf_size);

#endif /* DASHIO_DATA_MANAGER_H */
