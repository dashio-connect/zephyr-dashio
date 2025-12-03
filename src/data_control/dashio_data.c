#include <zephyr/logging/log.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <dashio_data_manager.h>
#include <dashio_internals.h>

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
	#include <dash_ota_flash_manager.h>
#endif

LOG_MODULE_REGISTER(dashio_data, CONFIG_DASHIO_DDM_LOG_LEVEL);

#define DDM_MESSAGE_BUFFER  256
// FNV-1a 64-bit parameters
#define FNV_PRIME_64        0x100000001b3ULL
#define FNV_OFFSET_BASIS_64 0xcbf29ce484222325ULL

char json_to_decode[DASHIO_MAX_JSON_DECODE_LEN];
char json_encoded[DASHIO_MAX_JSON_ENCODED_LEN];

void ddm_task_function(void *p1, void *p2, void *p3);

/* ==================================== The Data Transfer Buffer ==================================== */

dashio_data_process_state_t data_control_process_state;
char data_control_buffer[CONFIG_DASHIO_OTA_CHUNK_SIZE];

static size_t data_control_buffer_offset = 0;

extern dashio_device_t dashio_device; // Declaration from dashio_connection_manager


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

void process_ddm_message(dashio_rx_msg_t *data_msg)
{
	dashio_data_error_code_t err = DASHIO_DATA_MESSAGE_ERROR;
	switch (ddm_msg->data_type) {
#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
	case DASHIO_DATA_TYPE_OTA:
		err = parse_ota(data_msg->ontrol_data.data_message_type, data_msg->ontrol_data.son_str, &data_msg->dashio_from_connection);
		if (err != DASHIO_DATA_CONTINUE && err != DASHIO_DATA_FINISHED) {
			dashio_send_ota_error(&data_msg->dashio_from_connection, err);
		}
		break;
#endif
	case DASHIO_DATA_TYPE_CGF:
		LOG_INF("RX: DATA CFG")
		break;
	case DASHIO_DATA_TYPE_MDB:
		break;
	default:
		LOG_INF("data_type: %d, Not yet supported.", data_msg->control_data.data_type);
		break;
	}
}
