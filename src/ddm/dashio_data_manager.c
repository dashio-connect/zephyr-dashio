#include <dashio_data_manager.h>
#include <zephyr/logging/log.h>
#include <app_version.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

LOG_MODULE_REGISTER(dashio_data_manager, CONFIG_DASHIO_DDM_LOG_LEVEL);

// void (*dash_ddm_send_cb)(const char *message, const dashio_connection_t *dash_connection) = NULL;

send_callback_t dash_ddm_send_cb = NULL;

#define DDM_MESSAGE_BUFFER  256
#define MAX_OTA_RETRIES     3
// FNV-1a 64-bit parameters
#define FNV_PRIME_64        0x100000001b3ULL
#define FNV_OFFSET_BASIS_64 0xcbf29ce484222325ULL

K_THREAD_STACK_DEFINE(ddm_stack_area, CONFIG_DASHIO_DDM_STACK_SIZE);

static dashio_ddm_msg_t ddm_msg_pool[DDM_RX_QUEUE_SIZE];
static bool ddm_msg_pool_used[DDM_RX_QUEUE_SIZE] = {false};

// Mutex to protect the message pool allocation
K_MUTEX_DEFINE(ddm_msg_pool_mutex);

// Queue holds indices into the message pool, not the messages themselves
K_MSGQ_DEFINE(ddm_rx_queue, sizeof(int), DDM_RX_QUEUE_SIZE, 4);

static k_tid_t ddm_tid = 0;
struct k_thread ddm_thread_data;

static char device_id_str[DASHIO_MAX_DEVICE_ID_LEN];
static char device_type_str[DASHIO_MAX_DEVICE_TYPE_LEN];
static char json_to_decode[DASHIO_MAX_JSON_DECODE_LEN];
static char json_encoded[DASHIO_MAX_JSON_ENCODED_LEN];
static char svr_upd_fw_version[DASHIO_MAX_SVR_UPD_FW_VERSION_LEN];
static char send_message_buffer[DDM_MESSAGE_BUFFER];

static struct k_work_delayable ota_finalize_work;

void ddm_task_function(void *p1, void *p2, void *p3);
void ddm_init_data_control_process_state(ddm_data_transfer_state_t state);

/* ==================================== The Data Transfer Buffer ==================================== */

ddm_process_state_t data_control_process_state;
char data_control_buffer[CONFIG_DASHIO_OTA_CHUNK_SIZE];

static size_t data_control_buffer_offset = 0;

void set_data_transfer_state(ddm_data_transfer_state_t state)
{
	data_control_process_state.transfer_state = state;
}

uint64_t hex_string_to_uint64(char *hex_str)
{
	uint64_t result = 0;

	for (int i = 0; i < 16 && hex_str[i]; i++) {
		result = (result << 4);
		char c = hex_str[i];
		if (c >= '0' && c <= '9') {
			result |= (c - '0');
		} else if (c >= 'a' && c <= 'f') {
			result |= (c - 'a' + 10);
		} else if (c >= 'A' && c <= 'F') {
			result |= (c - 'A' + 10);
		}
	}
	return result;
}

// Base64 lookup table: maps ASCII character to 6-bit value + 1
// Invalid characters remain 0
// We add 1 to all valid values so 'A' maps to 1 instead of 0
static const uint8_t base64_lookup[256] = {
	['A'] = 1,  ['B'] = 2,  ['C'] = 3,  ['D'] = 4,  ['E'] = 5,  ['F'] = 6,  ['G'] = 7,  ['H'] = 8,  ['I'] = 9,  ['J'] = 10, ['K'] = 11, ['L'] = 12, ['M'] = 13, ['N'] = 14, ['O'] = 15, ['P'] = 16,
	['Q'] = 17, ['R'] = 18, ['S'] = 19, ['T'] = 20, ['U'] = 21, ['V'] = 22, ['W'] = 23, ['X'] = 24, ['Y'] = 25, ['Z'] = 26, ['a'] = 27, ['b'] = 28, ['c'] = 29, ['d'] = 30, ['e'] = 31, ['f'] = 32,
	['g'] = 33, ['h'] = 34, ['i'] = 35, ['j'] = 36, ['k'] = 37, ['l'] = 38, ['m'] = 39, ['n'] = 40, ['o'] = 41, ['p'] = 42, ['q'] = 43, ['r'] = 44, ['s'] = 45, ['t'] = 46, ['u'] = 47, ['v'] = 48,
	['w'] = 49, ['x'] = 50, ['y'] = 51, ['z'] = 52, ['0'] = 53, ['1'] = 54, ['2'] = 55, ['3'] = 56, ['4'] = 57, ['5'] = 58, ['6'] = 59, ['7'] = 60, ['8'] = 61, ['9'] = 62, ['+'] = 63, ['/'] = 64,
	['='] = 65 // Special marker for padding
};

int add_to_data_control_buffer(const char *data, size_t length)
{
	// Check for null pointer
	if (data == NULL) {
		return -EINVAL;
	}

	// Check if data will fit in buffer
	if (data_control_buffer_offset + length > CONFIG_DASHIO_OTA_CHUNK_SIZE) {
		return -ENOMEM;
	}

	// Copy data into buffer
	memcpy(&data_control_buffer[data_control_buffer_offset], data, length);
	data_control_buffer_offset += length;

	return 0;
}

ssize_t base64_add_to_data_control_buffer(const char *str, size_t len)
{
	size_t total_bytes_added = 0;

	// Check for null pointer
	if (str == NULL) {
		return -EINVAL;
	}

	// Length must be a multiple of 4
	if (len % 4 != 0) {
		return -EINVAL;
	}

	// Process in 4-character chunks
	for (size_t pos = 0; pos < len; pos += 4) {
		uint8_t six_bit[4] = {0};
		size_t padding_count = 0;
		size_t bytes_decoded;

		// Decode each Base64 character to its 6-bit value
		for (size_t i = 0; i < 4; i++) {
			uint8_t c = (uint8_t)str[pos + i];
			uint8_t value = base64_lookup[c];

			if (c == '=') {
				padding_count++;
				six_bit[i] = 0; // Padding bits are zero
			} else if (value == 0) {
				// Invalid character (not in base64 alphabet)
				return -EINVAL;
			} else {
				six_bit[i] = value - 1; // Subtract 1 to get actual 6-bit value
			}
		}

		// Calculate how many bytes will be decoded
		bytes_decoded = 3 - padding_count;

		// Check if we have enough space in buffer
		if (data_control_buffer_offset + bytes_decoded > CONFIG_DASHIO_OTA_CHUNK_SIZE) {
			// Return bytes added so far if any, otherwise error
			return total_bytes_added > 0 ? (ssize_t)total_bytes_added : -ENOMEM;
		}

		// Combine the 6-bit values into bytes and add to buffer
		data_control_buffer[data_control_buffer_offset++] = (six_bit[0] << 2) | (six_bit[1] >> 4);
		total_bytes_added++;

		if (padding_count <= 1) {
			data_control_buffer[data_control_buffer_offset++] = (six_bit[1] << 4) | (six_bit[2] >> 2);
			total_bytes_added++;
		}

		if (padding_count == 0) {
			data_control_buffer[data_control_buffer_offset++] = (six_bit[2] << 6) | six_bit[3];
			total_bytes_added++;
		}
	}
	return (ssize_t)total_bytes_added;
}

uint64_t fnv1a_hash(const char *str, size_t len)
{
	uint64_t hash = FNV_OFFSET_BASIS_64;
	for (size_t i = 0; i < len; ++i) {
		hash ^= (uint64_t)str[i];
		hash *= FNV_PRIME_64;
	}
	return hash;
}

// Helper function to safely copy string data with null termination
void safe_string_copy(char *dest, size_t dest_size, const char *src, size_t src_len)
{
	if (!dest || !src || dest_size == 0) {
		return;
	}

	size_t copy_len = MIN(src_len, dest_size - 1);
	memcpy(dest, src, copy_len);
	dest[copy_len] = '\0';
}

dashio_ddm_error_code_t parse_ddm_request_rx(char *json_str, dashio_ddm_json_ota_request_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize optional fields with sentinel values
	memset(request, 0, sizeof(dashio_ddm_json_ota_request_rx_t));
	request->size = DDM_OPTIONAL_INT_SENTINEL;
	request->numChunks = DDM_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_json_request_rx_descr, ARRAY_SIZE(dashio_ddm_json_request_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields
	if (request->action == NULL || request->devType == NULL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t encode_ddm_request_tx(const dashio_ddm_json_ota_request_tx_t *request, char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	// Validate required fields
	if (request->action == NULL || request->chunkSize == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	int ret = json_obj_encode_buf(dashio_ddm_json_request_tx_descr, ARRAY_SIZE(dashio_ddm_json_request_tx_descr), request, json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t encode_ddm_get_tx(const dashio_ddm_json_get_tx_t *request, char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	// Validate required fields
	if (request->chunkNum == DDM_OPTIONAL_INT_SENTINEL || request->numChunks == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	int ret = json_obj_encode_buf(dashio_ddm_json_get_tx_descr, ARRAY_SIZE(dashio_ddm_json_get_tx_descr), request, json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t parse_ddm_get_rx(char *json_str, dashio_ddm_json_get_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_ddm_json_get_rx_t));
	request->chunkNum = DDM_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_json_get_rx_descr, ARRAY_SIZE(dashio_ddm_json_get_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields (devType is optional)
	if (request->chunkNum == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t parse_ddm_update_rx(char *json_str, dashio_ddm_json_update_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_ddm_json_update_rx_t));
	request->chunkNum = DDM_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_json_upd_rx_descr, ARRAY_SIZE(dashio_ddm_json_upd_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields (dataType is optional)
	if (request->chunkNum == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t encode_ddm_update_tx(const dashio_ddm_json_update_tx_t *request, char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	// Validate required fields
	if (request->chunkNum == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	int ret = json_obj_encode_buf(dashio_ddm_json_upd_tx_descr, ARRAY_SIZE(dashio_ddm_json_upd_tx_descr), request, json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t parse_ddm_svr_info_rx(char *json_str, dashio_ddm_json_ota_svr_info_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_ddm_json_ota_svr_info_rx_t));
	request->size = DDM_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_json_ota_svr_info_rx_descr, ARRAY_SIZE(dashio_ddm_json_ota_svr_info_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields
	if (request->devType == NULL || request->size == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t encode_ddm_svr_info_tx(const dashio_ddm_json_ota_svr_info_tx_t *request, char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	// Validate required fields
	if (request->devType == NULL || request->manuID == NULL || request->modelID == NULL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	int ret = json_obj_encode_buf(dashio_ddm_json_ota_svr_info_tx_descr, ARRAY_SIZE(dashio_ddm_json_ota_svr_info_tx_descr), request, json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t parse_ddm_svr_upd_rx(char *json_str, dashio_ddm_json_ota_svr_upd_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_ddm_json_ota_svr_upd_rx_t));
	request->chunkNum = DDM_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_json_svr_upd_rx_descr, ARRAY_SIZE(dashio_ddm_json_svr_upd_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields
	if (request->chunkNum == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t encode_ddm_svr_upd_tx(const dashio_ddm_json_ota_svr_upd_tx_t *request, char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	// Validate required fields
	if (request->devType == NULL || request->chunkNum == DDM_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	int ret = json_obj_encode_buf(dashio_ddm_json_svr_upd_tx_descr, ARRAY_SIZE(dashio_ddm_json_svr_upd_tx_descr), request, json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

// Work handler for finalizing OTA update
static void ota_finalize_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	LOG_INF("Finalizing OTA update...");

	// Mark the image as pending and reboot
	ota_result_t result = ota_mcuboot_swap_and_reboot();

	if (result != OTA_SUCCESS) {
		LOG_ERR("Failed to finalize OTA update: %d", result);
		data_control_process_state.transfer_state = DDM_TRANSFER_ERROR;
	}

	// If we reach here, the reboot failed
	LOG_ERR("Reboot failed - this should not happen");
}

void ddm_init_data_control_process_state(ddm_data_transfer_state_t state)
{
	data_control_process_state.current_chunk_num = 1;
	data_control_process_state.chunk_retry_counter = 0;
	data_control_process_state.total_number_chunks = 0;
	data_control_process_state.transfer_state = state;
}

void ddm_init(const char *device_id, const char *device_type, send_callback_t send_callback)
{
	if (send_callback != NULL) {
		dash_ddm_send_cb = send_callback;
	}
	safe_string_copy(device_id_str, DASHIO_MAX_DEVICE_ID_LEN, device_id, strlen(device_id));
	safe_string_copy(device_type_str, DASHIO_MAX_DEVICE_TYPE_LEN, device_type, strlen(device_type));

	ddm_init_data_control_process_state(DDM_TRANSFER_IDLE);

	// Initialize OTA flash manager
	ota_result_t result = ota_flash_init();
	if (result != OTA_SUCCESS) {
		LOG_ERR("Failed to initialize OTA flash: %d", result);
	}

	// Initialize delayed work for OTA finalization
	k_work_init_delayable(&ota_finalize_work, ota_finalize_work_handler);
	ddm_tid = k_thread_create(&ddm_thread_data, ddm_stack_area, K_THREAD_STACK_SIZEOF(ddm_stack_area), ddm_task_function, NULL, NULL, NULL, DDM_PRIORITY, 0, K_NO_WAIT);
#if IS_ENABLED(CONFIG_THREAD_NAME)
	k_thread_name_set(ddm_tid, "DashIO Connection Manager");
#endif
}

void ddm_send_ota_error(dashio_ddm_error_code_t err, dashio_connection_t *dash_connection)
{
	int ret = snprintk(send_message_buffer, DDM_MESSAGE_BUFFER, "\t%.12s\tDATA\tOTA\tERR\t%d\n", device_id_str, err);
	if (ret > 0 && (ssize_t)ret < DDM_MESSAGE_BUFFER) {
		if (dash_ddm_send_cb != NULL) {
			LOG_INF("DDM TX:\n%s", send_message_buffer);
			dash_ddm_send_cb(send_message_buffer, dash_connection);
		}
	}
}

void ddm_send_ota_status_percent(float percent, const dashio_connection_t *dash_connection)
{
	int ret = snprintk(send_message_buffer, DDM_MESSAGE_BUFFER, "\t%.12s\tDATA\tOTA\tSTATUS\t%.1f\n", device_id_str, (double)percent);
	if (ret > 0 && (ssize_t)ret < DDM_MESSAGE_BUFFER) {
		if (dash_ddm_send_cb != NULL) {
			LOG_INF("DDM TX:\n%s", send_message_buffer);
			dash_ddm_send_cb(send_message_buffer, dash_connection);
		}
	}
}

void ddm_send_ota_status_msg(const char *msg, const dashio_connection_t *dash_connection)
{
	int ret = snprintk(send_message_buffer, DDM_MESSAGE_BUFFER, "\t%.12s\tDATA\tOTA\tSTATUS\t%s\n", device_id_str, msg);
	if (ret > 0 && (ssize_t)ret < DDM_MESSAGE_BUFFER) {
		if (dash_ddm_send_cb != NULL) {
			LOG_INF("DDM TX:\n%s", send_message_buffer);
			dash_ddm_send_cb(send_message_buffer, dash_connection);
		}
	}
}

/**
 * @brief Compare a version string against defined version macros
 *
 * @param version_str Version string in format "major.minor.patch+tweak"
 * @return true if the version string is higher than the defined version
 * @return false if the version string is lower/equal or is invalid
 */
bool compare_version(const char *version_str)
{
	if (version_str == NULL) {
		return false;
	}

	uint8_t major = 0, minor = 0, patch = 0, tweak = 0;

	size_t len = strlen(version_str);
	char *str_copy = k_malloc(len + 1);
	if (str_copy != NULL) {
		memcpy(str_copy, version_str, len + 1);
	} else {
		return false;
	}

	bool result = false;
	char *saveptr;

	// Parse major version
	char *token = strtok_r(str_copy, ".", &saveptr);
	if (token == NULL) {
		goto cleanup;
	}
	major = (uint8_t)atoi(token);

	// Parse minor version
	token = strtok_r(NULL, ".", &saveptr);
	if (token == NULL) {
		goto cleanup;
	}
	minor = (uint8_t)atoi(token);

	// Parse patch level (may contain '+' for tweak)
	token = strtok_r(NULL, "+", &saveptr);
	if (token == NULL) {
		goto cleanup;
	}
	patch = (uint8_t)atoi(token);

	// Parse tweak version (optional)
	token = strtok_r(NULL, "+", &saveptr);
	if (token != NULL) {
		tweak = (uint8_t)atoi(token);
	}

	// Compare against defined version (higher priority first)
	if (major > APP_VERSION_MAJOR) {
		result = true;
	} else if (major == APP_VERSION_MAJOR) {
		if (minor > APP_VERSION_MINOR) {
			result = true;
		} else if (minor == APP_VERSION_MINOR) {
			if (patch > APP_PATCHLEVEL) {
				result = true;
			} else if (patch == APP_PATCHLEVEL) {
				if (tweak > APP_TWEAK) {
					result = true;
				}
			}
		}
	}

cleanup:
	k_free(str_copy);
	return result;
}

dashio_ddm_error_code_t ddm_data_ota_svr_info_handler(const dashio_connection_t *dash_connection)
{
	dashio_connection_t svr_conn;
	svr_conn.connection = dash_connection->connection;
	svr_conn.connection_id.dash_msg_type = DASHIO_MQTT_MSG_ANNOUNCE;
	dashio_connection_t other_conns = {.connection = DASHIO_ALL_CONN};

	dashio_ddm_json_ota_svr_info_rx_t svr_info;

	dashio_ddm_error_code_t err = parse_ddm_svr_info_rx(json_to_decode, &svr_info);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("JSON error: %d", err);
		return err;
	}
	if (strcmp(svr_info.devType, device_type_str) != 0) {
		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
	}
	if (strcmp(svr_info.manuID, CONFIG_DASHIO_OTA_MANUFACTURER_ID) != 0) {
		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
	}
	if (strcmp(svr_info.modelID, CONFIG_DASHIO_OTA_MODEL_ID) != 0) {
		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
	}
	if (!compare_version(svr_info.fwVersion)) {
		return DASHIO_DATA_REVISION_ERROR;
	}

	data_control_process_state.fw_bytes_to_download = svr_info.size;
	safe_string_copy(svr_upd_fw_version, DASHIO_MAX_SVR_UPD_FW_VERSION_LEN, svr_info.fwVersion, strlen(svr_info.fwVersion));

	dashio_ddm_json_ota_svr_upd_tx_t request_svr_upd;
	request_svr_upd.devType = device_type_str;
	request_svr_upd.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID;
	request_svr_upd.modelID = CONFIG_DASHIO_OTA_MODEL_ID;
	request_svr_upd.fwVersion = svr_upd_fw_version;
	request_svr_upd.chunkNum = 1;

	err = encode_ddm_svr_upd_tx(&request_svr_upd, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	int ret = snprintk(send_message_buffer, DDM_MESSAGE_BUFFER, "\t%.12s\tDATA\tOTA\tSVR_UPD\t%s\n", device_id_str, json_encoded);

	if (ret > 0 && (ssize_t)ret < DDM_MESSAGE_BUFFER) {
		if (dash_ddm_send_cb != NULL) {
			LOG_INF("DDM TX:\n%s", send_message_buffer);
			dash_ddm_send_cb(send_message_buffer, &svr_conn);
		}
		float percent = (float)data_control_process_state.fw_bytes_received / data_control_process_state.fw_bytes_to_download * 100;
		ddm_send_ota_status_percent(percent, &other_conns);
		return DASHIO_DATA_CONTINUE;
	}
	return DASHIO_DATA_REQUEST_ERROR;
}

dashio_ddm_error_code_t ddm_data_ota_svr_upd_handler(const dashio_connection_t *dash_connection)
{
	bool last_chunk = false;
	dashio_connection_t svr_conn;
	svr_conn.connection = dash_connection->connection;
	svr_conn.connection_id.dash_msg_type = DASHIO_MQTT_MSG_ANNOUNCE;
	dashio_connection_t other_conns = {.connection = DASHIO_ALL_CONN};

	dashio_ddm_json_ota_svr_upd_rx_t svr_upd;
	dashio_ddm_error_code_t err = parse_ddm_svr_upd_rx(json_to_decode, &svr_upd);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("JSON error: %d", err);
		return err;
	}
	dashio_ddm_json_ota_svr_upd_tx_t svr_upd_response;

	svr_upd_response.devType = device_type_str;
	svr_upd_response.fwVersion = svr_upd_fw_version;
	svr_upd_response.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID;
	svr_upd_response.modelID = CONFIG_DASHIO_OTA_MODEL_ID;

	data_control_process_state.current_chunk_num = svr_upd.chunkNum;
	uint64_t rx_hash = hex_string_to_uint64(svr_upd.hash);
	// Check hash
	uint64_t calc_hash = fnv1a_hash(data_control_buffer, data_control_buffer_offset);

	LOG_INF("Rx Hash str: %s, chunkNum: %d, transfer state: %d", svr_upd.hash, svr_upd.chunkNum, data_control_process_state.transfer_state);
	LOG_INF("UPDATE: Buf len: %d, hash: %llx, rx hash: %llx", data_control_buffer_offset, calc_hash, rx_hash);

	if (data_control_process_state.current_chunk_num != svr_upd.chunkNum) {
		return DASHIO_DATA_CHUNK_ORDER_ERROR;
	}
	svr_upd_response.chunkNum = svr_upd.chunkNum;

	if ((data_control_buffer_offset > 0) && (data_control_process_state.transfer_state != DDM_TRANSFER_ERROR) && (rx_hash == calc_hash)) {

		svr_upd_response.chunkNum = svr_upd.chunkNum + 1;
		data_control_process_state.current_chunk_num = svr_upd_response.chunkNum;

		// Write chunk to flash(slot 1 is the secondary / update slot)
		ota_result_t result = ota_flash_write_chunk(OTA_SLOT_1,
							    data_control_process_state.fw_bytes_received, // Current offset
							    data_control_buffer, data_control_buffer_offset);

		if (result != OTA_SUCCESS) {
			LOG_ERR("Failed to write chunk %d to flash: %d", svr_upd.chunkNum, result);
			data_control_process_state.transfer_state = DDM_TRANSFER_ERROR;
			return DASHIO_DATA_NOT_RECEIVING_ERROR;
		}

		LOG_DBG("Wrote chunk %d (%zu bytes) at offset %u", svr_upd.chunkNum, data_control_buffer_offset, data_control_process_state.fw_bytes_received);

		data_control_process_state.fw_bytes_received += data_control_buffer_offset;

		if (data_control_process_state.fw_bytes_received == data_control_process_state.fw_bytes_to_download) {
			// Last chunk received
			last_chunk = true;
			LOG_INF("Firmware download complete (%u bytes)", data_control_process_state.fw_bytes_received);

			// Schedule delayed work to finalize the update
			// This allows response messages to be sent back to the app first
			k_work_schedule(&ota_finalize_work, K_MSEC(500));
		}
	} else {
		data_control_process_state.chunk_retry_counter++;
		if (data_control_process_state.chunk_retry_counter == MAX_OTA_RETRIES) {
			data_control_process_state.chunk_retry_counter = 0;
			return DASHIO_DATA_NOT_RECEIVING_ERROR;
		}
	}
	if (!last_chunk) {
		err = encode_ddm_svr_upd_tx(&svr_upd_response, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
		if (err != DASHIO_DATA_CONTINUE) {
			return err;
		}
		int ret = snprintk(send_message_buffer, DDM_MESSAGE_BUFFER, "\t%.12s\tDATA\tOTA\tSVR_UPD\t%s\n", device_id_str, json_encoded);
		if (ret > 0 && (ssize_t)ret < DDM_MESSAGE_BUFFER) {
			if (dash_ddm_send_cb != NULL) {
				LOG_INF("DDM TX:\n%s", send_message_buffer);
				dash_ddm_send_cb(send_message_buffer, &svr_conn);
			}
			float percent = (float)data_control_process_state.fw_bytes_received / data_control_process_state.fw_bytes_to_download * 100;
			ddm_send_ota_status_percent(percent, &other_conns);
			return DASHIO_DATA_CONTINUE;
		}
	} else {
		ddm_send_ota_status_msg("Success", &other_conns);
		return DASHIO_DATA_FINISHED;
	}
	return DASHIO_DATA_REQUEST_ERROR;
}

dashio_ddm_error_code_t ddm_data_ota_send_svr_info(void)
{
	dashio_ddm_json_ota_svr_info_tx_t svr_info_tx;
	svr_info_tx.devType = device_type_str;
	svr_info_tx.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID;
	svr_info_tx.modelID = CONFIG_DASHIO_OTA_MODEL_ID;
	dashio_ddm_error_code_t err = encode_ddm_svr_info_tx(&svr_info_tx, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	dashio_connection_t dash_conn = {.connection = DASHIO_MQTT_CONN, .connection_id.dash_msg_type = DASHIO_MQTT_MSG_ANNOUNCE};

	int ret = snprintk(send_message_buffer, DDM_MESSAGE_BUFFER, "\t%.12s\tDATA\tOTA\tSVR_INFO\t%s\n", device_id_str, json_encoded);
	LOG_INF("SVR_INFO msg: %s", send_message_buffer);
	if (ret > 0 && (ssize_t)ret < DDM_MESSAGE_BUFFER) {
		if (dash_ddm_send_cb != NULL) {
			LOG_INF("DDM TX:\n%s", send_message_buffer);
			dash_ddm_send_cb(send_message_buffer, &dash_conn);
		}
		return DASHIO_DATA_CONTINUE;
	}
	return DASHIO_DATA_REQUEST_ERROR;
}

dashio_ddm_error_code_t ddm_data_ota_request_handler(const dashio_connection_t *dash_connection)
{
	dashio_ddm_json_ota_request_rx_t request;
	dashio_ddm_error_code_t err = parse_ddm_request_rx(json_to_decode, &request);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("JSON error: %d", err);
		return err;
	}
	data_control_process_state.fw_bytes_to_download = request.size;

	dashio_ddm_json_ota_request_tx_t request_response;

	request_response.action = request.action;
	request_response.appID = request.appID ? request.appID : "BRDCST";
	request_response.chunkSize = CONFIG_DASHIO_OTA_CHUNK_SIZE;
	request_response.fwVersion = APP_VERSION_TWEAK_STRING;
	request_response.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID;
	request_response.modelID = CONFIG_DASHIO_OTA_MODEL_ID;

	dashio_controls_t data_request_action = parse_dashio_control(request.action);
	switch (data_request_action) {
	case DASHIO_DATA_ACTION_INFO:
		LOG_INF("Request ACTION: INFO");
		break;

	case DASHIO_DATA_ACTION_DASH:
		// start the LTE connection do clever stuff, mumble mumble...
		ddm_init_data_control_process_state(DDM_TRANSFER_RECEIVING);
		ota_result_t result = ota_flash_erase_slot(OTA_SLOT_1);
		if (result != OTA_SUCCESS) {
			LOG_ERR("Failed to erase slot 1: %d", result);
			return DASHIO_DATA_REQUEST_ERROR;
		}
		err = ddm_data_ota_send_svr_info();
		if (err != DASHIO_DATA_CONTINUE) {
			return err;
		}
		break;
	case DASHIO_DATA_ACTION_UPD: {
		ddm_init_data_control_process_state(DDM_TRANSFER_RECEIVING);
		ota_result_t result = ota_flash_erase_slot(OTA_SLOT_1);
		if (result != OTA_SUCCESS) {
			LOG_ERR("Failed to erase slot 1: %d", result);
			return DASHIO_DATA_REQUEST_ERROR;
		}
	} break;

	default:
		LOG_ERR("Request ACTION: %d, Not supported", data_request_action);
		return DASHIO_DATA_REQUEST_ERROR;
	}

	err = encode_ddm_request_tx(&request_response, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	int ret = snprintk(send_message_buffer, DDM_MESSAGE_BUFFER, "\t%.12s\tDATA\tOTA\tREQUEST\t%s\n", device_id_str, json_encoded);

	if (ret > 0 && (ssize_t)ret < DDM_MESSAGE_BUFFER) {
		if (dash_ddm_send_cb != NULL) {
			LOG_INF("DDM TX:\n%s", send_message_buffer);
			dash_ddm_send_cb(send_message_buffer, dash_connection);
		}
		return DASHIO_DATA_CONTINUE;
	}
	return DASHIO_DATA_REQUEST_ERROR;
}

dashio_ddm_error_code_t ddm_data_ota_update_handler(const dashio_connection_t *dash_connection)
{
	bool last_chunk = false;
	dashio_ddm_json_update_rx_t update;
	dashio_ddm_error_code_t err = parse_ddm_update_rx(json_to_decode, &update);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("JSON error: %d", err);
		return err;
	}
	dashio_ddm_json_update_tx_t update_response;

	uint64_t rx_hash = hex_string_to_uint64(update.hash);
	// Check hash
	uint64_t calc_hash = fnv1a_hash(data_control_buffer, data_control_buffer_offset);

	LOG_INF("Rx Hash str: %s, chunkNum: %d, transfer state: %d", update.hash, update.chunkNum, data_control_process_state.transfer_state);
	LOG_INF("UPDATE: Buf len: %d, hash: %llx, rx hash: %llx", data_control_buffer_offset, calc_hash, rx_hash);

	update_response.appID = update.appID ? update.appID : "";
	if (data_control_process_state.current_chunk_num != update.chunkNum) {
		return DASHIO_DATA_CHUNK_ORDER_ERROR;
	}

	update_response.chunkNum = update.chunkNum;

	if ((data_control_buffer_offset > 0) && (data_control_process_state.transfer_state != DDM_TRANSFER_ERROR) && (rx_hash == calc_hash)) {
		data_control_process_state.chunk_retry_counter = 0;
		update_response.chunkNum = update.chunkNum + 1;
		data_control_process_state.current_chunk_num = update_response.chunkNum;
		// Write chunk to flash (slot 1 is the secondary/update slot)
		ota_result_t result = ota_flash_write_chunk(OTA_SLOT_1,
							    data_control_process_state.fw_bytes_received, // Current offset
							    data_control_buffer, data_control_buffer_offset);

		if (result != OTA_SUCCESS) {
			LOG_ERR("Failed to write chunk %d to flash: %d", update.chunkNum, result);
			data_control_process_state.transfer_state = DDM_TRANSFER_ERROR;
			return DASHIO_DATA_NOT_RECEIVING_ERROR;
		}

		LOG_DBG("Wrote chunk %d (%zu bytes) at offset %u", update.chunkNum, data_control_buffer_offset, data_control_process_state.fw_bytes_received);

		data_control_process_state.fw_bytes_received += data_control_buffer_offset;

		if (data_control_process_state.fw_bytes_received == data_control_process_state.fw_bytes_to_download) {
			// Last chunk received
			last_chunk = true;
			LOG_INF("Firmware download complete (%u bytes)", data_control_process_state.fw_bytes_received);

			// Schedule delayed work to finalize the update
			// This allows response messages to be sent back to the app first
			k_work_schedule(&ota_finalize_work, K_MSEC(500));
		}
	} else {
		data_control_process_state.chunk_retry_counter++;
		if (data_control_process_state.chunk_retry_counter == MAX_OTA_RETRIES) {
			data_control_process_state.chunk_retry_counter = 0;
			return DASHIO_DATA_NOT_RECEIVING_ERROR;
		}
	}

	if (!last_chunk) {
		err = encode_ddm_update_tx(&update_response, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
		if (err != DASHIO_DATA_CONTINUE) {
			return err;
		}
		int ret = snprintk(send_message_buffer, DDM_MESSAGE_BUFFER, "\t%.12s\tDATA\tOTA\tUPDATE\t%s\n", device_id_str, json_encoded);

		if (ret > 0 && (ssize_t)ret < DDM_MESSAGE_BUFFER) {
			if (dash_ddm_send_cb != NULL) {
				LOG_INF("DDM TX:\n%s", send_message_buffer);
				dash_ddm_send_cb(send_message_buffer, dash_connection);
			}
			float percent = (float)data_control_process_state.fw_bytes_received / data_control_process_state.fw_bytes_to_download * 100;
			ddm_send_ota_status_percent(percent, dash_connection);
			return DASHIO_DATA_CONTINUE;
		}
	} else {
		ddm_send_ota_status_msg("Success", dash_connection);
		return DASHIO_DATA_FINISHED;
	}
	return DASHIO_DATA_REQUEST_ERROR;
}

dashio_ddm_error_code_t parse_ota(dashio_controls_t data_message_type, const char *json_str, dashio_connection_t *dash_connection)
{
	safe_string_copy(json_to_decode, DASHIO_MAX_JSON_DECODE_LEN, json_str, strlen(json_str));
	dashio_ddm_error_code_t err = DASHIO_DATA_MESSAGE_ERROR;
	switch (data_message_type) {
	case DASHIO_DATA_MSG_SVR_INFO:
		LOG_INF("Rx: SVR_INFO");
		err = ddm_data_ota_svr_info_handler(dash_connection);
		break;
	case DASHIO_DATA_MSG_SVR_UPD:
		LOG_INF("Rx: SVR_UPD");
		err = ddm_data_ota_svr_upd_handler(dash_connection);
		break;
	case DASHIO_DATA_MSG_REQUEST:
		LOG_INF("Rx: REQUEST");
		err = ddm_data_ota_request_handler(dash_connection);
		break;
	case DASHIO_DATA_MSG_UPDATE:
		LOG_INF("Rx: UPDATE");
		err = ddm_data_ota_update_handler(dash_connection);
		break;
	default:
		break;
	}
	return err;
}

dashio_ddm_error_code_t process_ddm_message(dashio_ddm_msg_t *ddm_msg)
{
	dashio_ddm_error_code_t err = DASHIO_DATA_MESSAGE_ERROR;
	switch (ddm_msg->data_type) {
	case DASHIO_DATA_TYPE_OTA:
		err = parse_ota(ddm_msg->data_message_type, ddm_msg->json_str, &ddm_msg->dash_connection);
		if (err != DASHIO_DATA_CONTINUE && err != DASHIO_DATA_FINISHED) {
			ddm_send_ota_error(err, &ddm_msg->dash_connection);
		}
		break;
	case DASHIO_DATA_TYPE_CGF:
	case DASHIO_DATA_TYPE_MDB:
	default:
		LOG_INF("data_type: %d, Not yet supported.", ddm_msg->data_type);
		break;
	}

	return err;
}

// Allocate a message slot from the pool
static int allocate_msg_slot(void)
{
	k_mutex_lock(&ddm_msg_pool_mutex, K_FOREVER);

	for (int i = 0; i < DDM_RX_QUEUE_SIZE; i++) {
		if (!ddm_msg_pool_used[i]) {
			ddm_msg_pool_used[i] = true;
			k_mutex_unlock(&ddm_msg_pool_mutex);
			return i;
		}
	}

	k_mutex_unlock(&ddm_msg_pool_mutex);
	return -1; // No free slots
}

// Free a message slot back to the pool
static void free_ddm_msg_slot(int slot_index)
{
	if (slot_index < 0 || slot_index >= DDM_RX_QUEUE_SIZE) {
		return;
	}

	k_mutex_lock(&ddm_msg_pool_mutex, K_FOREVER);

	// Mark slot as available
	ddm_msg_pool_used[slot_index] = false;

	k_mutex_unlock(&ddm_msg_pool_mutex);
}

int send_ddm_msg(const char *data_type_str, const char *data_message_type_str, const char *json_str, const dashio_connection_t *dash_connection)
{
	// Allocate a slot from the message pool
	int slot_index = allocate_msg_slot();
	if (slot_index < 0) {
		return -ENOMEM; // No free slots available
	}

	// Initialize the message in the allocated slot
	dashio_ddm_msg_t *msg = &ddm_msg_pool[slot_index];
	msg->data_type = parse_dashio_control(data_type_str);
	msg->data_message_type = parse_dashio_control(data_message_type_str);
	safe_string_copy(msg->json_str, DASHIO_MAX_JSON_DECODE_LEN, json_str, strlen(json_str));
	dashio_connection_copy(dash_connection, &msg->dash_connection);

	// Put only the index into the queue
	int ret = k_msgq_put(&ddm_rx_queue, &slot_index, K_MSEC(500));
	if (ret != 0) {
		// Send failed - free the slot
		free_ddm_msg_slot(slot_index);
	}
	return ret;
}

// Function to receive messages from the queue
int receive_rx_msg_from_ddm(dashio_ddm_msg_t **msg, k_timeout_t timeout)
{
	int slot_index;

	// Get the index from the queue
	int ret = k_msgq_get(&ddm_rx_queue, &slot_index, timeout);
	if (ret != 0) {
		return ret;
	}

	// Return pointer to the message in the pool
	*msg = &ddm_msg_pool[slot_index];
	return 0;
}

// Function to free the message after processing
void free_received_ddm_msg(dashio_ddm_msg_t *msg)
{
	// Calculate the slot index from the message pointer
	int slot_index = msg - ddm_msg_pool;
	free_ddm_msg_slot(slot_index);
}

void ddm_task_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	LOG_DBG("Dashio Data Manager Thread started");

	dashio_ddm_msg_t *rx_ddm_message;

	while (receive_rx_msg_from_ddm(&rx_ddm_message, K_FOREVER) == 0) {
		process_ddm_message(rx_ddm_message); /* Process the message */
		data_control_buffer_offset = 0;
		free_received_ddm_msg(rx_ddm_message); /* Clean up */
	}
	return;
}
