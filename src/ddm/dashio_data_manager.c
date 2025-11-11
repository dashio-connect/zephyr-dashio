#include <dashio_data_manager.h>

uint64_t get_hash(const char *hash_str, int hash_str_len)
{
	uint64_t prime = 0x100000001b3ULL;
	uint64_t hash = 0xcbf29ce484222325ULL;
	for (size_t i = 0; i < hash_str_len; ++i) {
		hash ^= (uint8_t)hash_str[i];
		hash *= prime;
	}
	return hash;
}

dashio_ddm_error_code_t parse_ddm_request_rx(const char *json_str, dashio_ddm_json_request_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize optional fields with sentinel values
	request->appID = NULL;
	request->action = NULL;
	request->devType = NULL;
	request->size = DDM_OPTIONAL_INT_SENTINEL;
	request->numChunks = DDM_OPTIONAL_INT_SENTINEL;
	request->revision = DDM_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_json_request_rx_descr,
				 ARRAY_SIZE(dashio_ddm_json_request_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields
	if (request->action == NULL || request->devType == NULL) {
		return DASHIO_DATA_MESSAGE_ERR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t encode_ddm_request_tx(const dashio_ddm_json_request_tx_t *request,
					  char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERR;
	}

	// Validate required fields
	if (request->action[0] == '\0' || request->chunkSize == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERR;
	}

	int ret = json_obj_encode_buf(dashio_ddm_json_request_tx_descr,
				      ARRAY_SIZE(dashio_ddm_json_request_tx_descr), request,
				      json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t encode_ddm_get_tx(const dashio_ddm_json_get_tx_t *request, char *json_buf,
				      size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERR;
	}

	// Validate required fields
	if (request->chunkNum == DDM_OPTIONAL_INT_SENTINEL ||
	    request->numChunks == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERR;
	}

	int ret = json_obj_encode_buf(dashio_ddm_json_get_tx_descr,
				      ARRAY_SIZE(dashio_ddm_json_get_tx_descr), request, json_buf,
				      buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t parse_ddm_get_rx(const char *json_str, dashio_ddm_json_get_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_ddm_json_get_rx_t));
	request->chunkNum = DDM_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_json_get_rx_descr,
				 ARRAY_SIZE(dashio_ddm_json_get_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields (devType is optional)
	if (request->chunkNum == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t parse_ddm_upd_rx(const char *json_str, dashio_ddm_json_upd_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_ddm_json_upd_rx_t));
	request->chunkNum = DDM_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_json_upd_rx_descr,
				 ARRAY_SIZE(dashio_ddm_json_upd_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields (dataType is optional)
	if (request->chunkNum == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t encode_ddm_upd_tx(const dashio_ddm_json_upd_tx_t *request, char *json_buf,
				      size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERR;
	}

	// Validate required fields
	if (request->chunkNum == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERR;
	}

	int ret = json_obj_encode_buf(dashio_ddm_json_upd_tx_descr,
				      ARRAY_SIZE(dashio_ddm_json_upd_tx_descr), request, json_buf,
				      buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t parse_ddm_svr_info_rx(const char *json_str,
					  dashio_ddm_json_svr_info_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_ddm_json_svr_info_rx_t))

		;
	request->appID = NULL;
	request->size = DDM_OPTIONAL_INT_SENTINEL;
	request->revision = DDM_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_json_svr_info_rx_descr,
				 ARRAY_SIZE(dashio_ddm_json_svr_info_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields
	if (request->devType[0] == '\0' || request->size == DDM_OPTIONAL_INT_SENTINEL ||
	    request->revision == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t encode_ddm_svr_info_tx(const dashio_ddm_json_svr_info_tx_t *request,
					   char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERR;
	}

	// Validate required fields
	if (request->devType[0] == '\0') {
		return DASHIO_DATA_MESSAGE_ERR;
	}

	int ret = json_obj_encode_buf(dashio_ddm_json_svr_info_tx_descr,
				      ARRAY_SIZE(dashio_ddm_json_svr_info_tx_descr), request,
				      json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t parse_ddm_svr_upd_rx(const char *json_str,
					 dashio_ddm_json_svr_upd_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_ddm_json_svr_upd_rx_t));
	request->chunkNum = DDM_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_json_svr_upd_rx_descr,
				 ARRAY_SIZE(dashio_ddm_json_svr_upd_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields
	if (request->chunkNum == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t encode_ddm_svr_upd_tx(const dashio_ddm_json_svr_upd_tx_t *request,
					  char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERR;
	}

	// Validate required fields
	if (request->devType[0] == '\0' || request->chunkNum == DDM_OPTIONAL_INT_SENTINEL ||
	    request->revision == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERR;
	}

	int ret = json_obj_encode_buf(dashio_ddm_json_svr_upd_tx_descr,
				      ARRAY_SIZE(dashio_ddm_json_svr_upd_tx_descr), request,
				      json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERR;
	}

	return DASHIO_DATA_CONTINUE;
}
