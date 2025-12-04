#include <zephyr/logging/log.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <dashio_data.h>
#include <dashio_internals.h>

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
	#include <dashio_ota_flash_manager.h>
#endif

LOG_MODULE_REGISTER(dashio_data, CONFIG_DASHIO_DATA_LOG_LEVEL);

#define DDM_MESSAGE_BUFFER  256
// FNV-1a 64-bit parameters
#define FNV_PRIME_64        0x100000001b3ULL
#define FNV_OFFSET_BASIS_64 0xcbf29ce484222325ULL

char json_to_decode[DASHIO_MAX_JSON_DECODE_LEN];
char json_encoded[DASHIO_MAX_JSON_ENCODED_LEN];

/* ==================================== The Data Transfer Buffer ==================================== */

dashio_data_process_state_t data_control_process_state;

char data_control_buffer[CONFIG_DASHIO_OTA_CHUNK_SIZE];
char data_control_tx_buffer[CONFIG_DASHIO_TX_CHUNK_SIZE+1];


size_t data_control_buffer_offset = 0;

extern dashio_device_t dashio_device; // Declaration from dashio_connection_manager


dashio_data_error_code_t encode_data_get_tx(const dashio_data_json_get_tx_t *get_tx, char *json_buf, size_t buf_size)
{
	if (get_tx == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	// Validate required fields
	if (get_tx->chunkNum == DASHIO_JSON_OPTIONAL_INT_SENTINEL || get_tx->numChunks == DASHIO_JSON_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	int ret = json_obj_encode_buf(dashio_data_json_get_tx_descr, ARRAY_SIZE(dashio_data_json_get_tx_descr), get_tx, json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t parse_data_get_rx(char *json_str, dashio_data_json_get_rx_t *get_tx)
{
	if (json_str == NULL || get_tx == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}
	// Validate required fields
	if (get_tx->devType == NULL || get_tx->manuID == NULL || get_tx->modelID == NULL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	// Initialize struct
	memset(get_tx, 0, sizeof(dashio_data_json_get_rx_t));
	get_tx->chunkNum = DASHIO_JSON_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_data_json_get_rx_descr, ARRAY_SIZE(dashio_data_json_get_rx_descr), get_tx);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields (devType is optional)
	if (get_tx->chunkNum == DASHIO_JSON_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}


void set_data_transfer_state(dashio_data_transfer_state_t state)
{
	data_control_process_state.transfer_state = state;
}


void dashio_init_data_control_process_state(dashio_data_transfer_state_t state)
{
	data_control_process_state.current_chunk_num = 1;
	data_control_process_state.chunk_retry_counter = 0;
	data_control_process_state.total_number_chunks = 0;
	data_control_process_state.transfer_state = state;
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

dashio_data_error_code_t dashio_data_cfg_get_handler(const dashio_connection_t *dash_connection)
{
    LOG_INF("=== START dashio_data_cfg_get_handler ===");

    dashio_data_json_get_rx_t get_rx;
    dashio_data_error_code_t err = parse_data_get_rx(json_to_decode, &get_rx);
    if (err != DASHIO_DATA_CONTINUE) {
        LOG_ERR("JSON error: %d", err);
        return err;
    }

    LOG_INF("Parsed get_rx successfully");

    if (get_rx.devType && strcmp(get_rx.devType, dashio_device.device_type) != 0) {
        return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
    }

    LOG_INF("Device type check passed");

    int screen_number = 1;
    config_info_t info;
    memset(&info, 0, sizeof(info));

    LOG_INF("About to call get_config_info_from_settings(screen_number=%d)", screen_number);

    int rc = get_config_info_from_settings(screen_number, &info);

    LOG_INF("get_config_info_from_settings returned: %d", rc);
    LOG_INF("info: has_stored_data=%d, stored_size=%u", info.has_stored_data, info.stored_size);

    if (rc) {
        return DASHIO_DATA_MESSAGE_ERROR;
    }

    LOG_INF("About to calculate remaining");
    size_t remaining = info.stored_size % CONFIG_DASHIO_TX_CHUNK_SIZE;

    LOG_INF("remaining=%u, about to calculate number_of_chunks", remaining);
    uint16_t number_of_chunks = info.stored_size / CONFIG_DASHIO_TX_CHUNK_SIZE;

    LOG_INF("number_of_chunks=%u (before adjustment)", number_of_chunks);

    if (remaining) {
        number_of_chunks++;
    }

    LOG_INF("number_of_chunks=%u (after adjustment)", number_of_chunks);

    dashio_data_json_get_tx_t get_tx;
    get_tx.appID = "";
    get_tx.dataType = "CFG";
    get_tx.chunkNum = get_rx.chunkNum;
    get_tx.numChunks = number_of_chunks;

    LOG_INF("About to encode_data_get_tx");
    int ret = encode_data_get_tx(&get_tx, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);

    LOG_INF("encode_data_get_tx returned: %d", ret);

    if (ret != DASHIO_DATA_CONTINUE) {
        return ret;
    }

    LOG_INF("About to call get_config_from_settings");
    ret = get_config_from_settings(screen_number, get_rx.chunkNum - 1, data_control_tx_buffer);

    LOG_INF("get_config_from_settings returned: %d", ret);

    if (ret) {
        return DASHIO_DATA_MESSAGE_ERROR;
    }

    LOG_INF("=== END dashio_data_cfg_get_handler ===");

    //dashio_send_data_cfg_get_msg(dash_connection, json_encoded, data_control_tx_buffer);
    return DASHIO_DATA_CONTINUE;
}

// dashio_data_error_code_t dashio_data_cfg_get_handler(const dashio_connection_t *dash_connection)
// {
// 	dashio_data_json_get_rx_t get_rx;
// 	dashio_data_error_code_t err = parse_data_get_rx(json_to_decode, &get_rx);
// 	if (err != DASHIO_DATA_CONTINUE) {
// 		LOG_ERR("JSON error: %d", err);
// 		return err;
// 	}
// 	if (get_rx.devType && strcmp(get_rx.devType, dashio_device.device_type) != 0) {
// 		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
// 	}
// 	int screen_number = 1;

// 	config_info_t info;
// 	int rc = get_config_info_from_settings(screen_number, &info);
// 	if (rc) {
// 		return DASHIO_DATA_MESSAGE_ERROR;
// 	}

// 	size_t remaining = info.stored_size % CONFIG_DASHIO_TX_CHUNK_SIZE;
// 	uint16_t number_of_chunks = info.stored_size / CONFIG_DASHIO_TX_CHUNK_SIZE;
// 	if (remaining) {
// 		number_of_chunks++;
// 	}

// 	dashio_data_json_get_tx_t get_tx;
// 	get_tx.appID = get_rx.appID ? get_rx.appID : "";
// 	get_tx.dataType = "CFG";
// 	get_tx.chunkNum = get_rx.chunkNum;
// 	get_tx.numChunks = number_of_chunks;

// 	int ret = encode_data_get_tx(&get_tx, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
// 	if (ret != DASHIO_DATA_CONTINUE) {
// 		return err;
// 	}
// 	ret = get_config_from_settings(screen_number, get_rx.chunkNum - 1, data_control_tx_buffer);

// 	if (ret) {
// 		return DASHIO_DATA_MESSAGE_ERROR;
// 	}

// 	dashio_send_data_cfg_get_msg(dash_connection, json_encoded, data_control_tx_buffer);

// 	return DASHIO_DATA_CONTINUE;
// }

dashio_data_error_code_t parse_cfg(dashio_controls_t data_message_type, const char *json_str, dashio_connection_t *dash_connection)
{
	safe_string_copy(json_to_decode, DASHIO_MAX_JSON_DECODE_LEN, json_str, strlen(json_str));
	dashio_data_error_code_t err = DASHIO_DATA_MESSAGE_ERROR;
	switch (data_message_type) {
	case DASHIO_DATA_MSG_GET:
		LOG_INF("Rx: GET");
		err = dashio_data_cfg_get_handler(dash_connection);
		break;
	case DASHIO_DATA_MSG_REQUEST:
		LOG_INF("Rx: REQUEST");
		break;
	case DASHIO_DATA_MSG_UPDATE:
		LOG_INF("Rx: UPDATE");
		break;
	default:
		break;
	}
	return err;
}


void process_data_message(dashio_rx_msg_t *data_msg)
{
	dashio_data_error_code_t err = DASHIO_DATA_MESSAGE_ERROR;
	switch (data_msg->control_data.dashio_data.data_type) {
#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
	case DASHIO_DATA_TYPE_OTA:
		err = parse_ota(data_msg->control_data.dashio_data.data_message_type, data_msg->control_data.dashio_data.json_str, &data_msg->dashio_from_connection);
		if (err != DASHIO_DATA_CONTINUE && err != DASHIO_DATA_FINISHED) {
			dashio_send_ota_error(&data_msg->dashio_from_connection, err);
		}
		break;
#endif
	case DASHIO_CONTROL_CONFIG:{
		LOG_INF("RX: DATA CFG");
		if (data_msg->control_data.dashio_data.data_message_type == DASHIO_DATA_MSG_GET) {
			err = parse_cfg(data_msg->control_data.dashio_data.data_message_type, data_msg->control_data.dashio_data.json_str, &data_msg->dashio_from_connection);
			if (err != DASHIO_DATA_CONTINUE && err != DASHIO_DATA_FINISHED) {
				dashio_send_ota_error(&data_msg->dashio_from_connection, err);
			}
		}
	} break;
	case DASHIO_DATA_TYPE_MDB:
		break;
	default:
		LOG_INF("data_type: %d, Not yet supported.", data_msg->control_data.dashio_data.data_type);
		break;
	}
}
