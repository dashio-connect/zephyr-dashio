/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/logging/log.h>
#include <dashio_controls.h>
#include <dashio_internals.h>
#include <dashio_rx_msg_parser.h>
#include <dashio_internals.h>
#include <rtc_utils.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>

LOG_MODULE_REGISTER(dashio_rx_msg_parser, CONFIG_DASHIO_RX_MSG_PARSER_LOG_LEVEL);

#define DASHIO_RX_BASE_SIZE 1024
// Message buffer memory slab
#if defined(CONFIG_DASHIO_DATA_OTA)
    // Base message (1024) + base64 encoded OTA chunk
	#define DASHIO_OTA_ENCODED_SIZE ((CONFIG_DASHIO_OTA_CHUNK_SIZE * 4 + 2) / 3)
	// 4-byte align
    #define DASHIO_RX_MESSAGE_BUFFER_SIZE ((DASHIO_RX_BASE_SIZE + DASHIO_OTA_ENCODED_SIZE + 3) & ~3)
#else
    #define DASHIO_RX_MESSAGE_BUFFER_SIZE DASHIO_RX_BASE_SIZE
#endif

// Calculate number of buffers based on enabled transports
#define DASHIO_RX_MESSAGE_BUFFER_COUNT                                                             \
	(IS_ENABLED(CONFIG_DASHIO_BLE) + IS_ENABLED(CONFIG_DASHIO_TCP) +                           \
	 IS_ENABLED(CONFIG_DASHIO_MQTT))


// Manually define slab buffer in SPIRAM
#if defined(CONFIG_ESP_SPIRAM)
static uint8_t dashio_rx_message_slab_buffer[DASHIO_RX_MESSAGE_BUFFER_SIZE * DASHIO_RX_MESSAGE_BUFFER_COUNT]
    __attribute__((section(".ext_ram.bss")))
    __aligned(4);

// Define slab using the SPIRAM buffer
static struct k_mem_slab dashio_rx_message_slab;

// Initialize in your init function
int dashio_rx_message_pool_init(void)
{
    k_mem_slab_init(&dashio_rx_message_slab,
                    dashio_rx_message_slab_buffer,
                    DASHIO_RX_MESSAGE_BUFFER_SIZE,
                    DASHIO_RX_MESSAGE_BUFFER_COUNT);

    LOG_INF("Message slab initialized in SPIRAM: %d buffers of %d bytes",
            DASHIO_RX_MESSAGE_BUFFER_COUNT, DASHIO_RX_MESSAGE_BUFFER_SIZE);

    return 0;
}
#else
// Non-ESP32: use standard static definition
K_MEM_SLAB_DEFINE_STATIC(dashio_rx_message_slab,
                         DASHIO_RX_MESSAGE_BUFFER_SIZE,
                         DASHIO_RX_MESSAGE_BUFFER_COUNT,
                         4);

int dashio_rx_message_pool_init(void)
{
    LOG_INF("Message slab initialized in internal RAM");
    return 0;
}
#endif

// Allocate from pool
void *dashio_rx_message_buffer_alloc(void)
{
    void *buffer;
    int ret = k_mem_slab_alloc(&dashio_rx_message_slab, &buffer, K_NO_WAIT);

    if (ret != 0) {
        LOG_ERR("Message buffer pool exhausted");
        return NULL;
    }

    return buffer;
}

// Free back to pool
void dashio_rx_message_buffer_free(void *buffer)
{
    if (buffer) {
        k_mem_slab_free(&dashio_rx_message_slab, buffer);
    }
}

void dashio_rx_message_buffer_stats(void)
{
    LOG_INF("Message buffer pool: %d blocks of %d bytes (%d KB total)",
            DASHIO_RX_MESSAGE_BUFFER_COUNT,
            DASHIO_RX_MESSAGE_BUFFER_SIZE,
            (DASHIO_RX_MESSAGE_BUFFER_SIZE * DASHIO_RX_MESSAGE_BUFFER_COUNT) / 1024);
}

// Get the completed dashio_rx_msg_t
const dashio_rx_msg_t *dashio_get_completed_rx_msg(const dashio_rx_message_t *dm)
{
	if (!dm || !dm->is_complete || !dm->completed_msg) {
		return NULL;
	}
	return dm->completed_msg;
}

static int grow_dashio_message_buffer(dashio_rx_message_t *dm, size_t required_size)
{
    if (!dm) {
        return -1;
    }

    if (required_size <= dm->buffer_capacity && dm->message != NULL) {
        return 0;  // Already large enough and allocated
    }

    // Check if requested size exceeds slab block size
    if (required_size > DASHIO_RX_MESSAGE_BUFFER_SIZE) {
        LOG_ERR("Message size %zu exceeds maximum buffer size %d",
                required_size, DASHIO_RX_MESSAGE_BUFFER_SIZE);
        return -EMSGSIZE;
    }

    // If already at max capacity, nothing to do
    if (dm->buffer_capacity >= DASHIO_RX_MESSAGE_BUFFER_SIZE && dm->message != NULL) {
        return 0;
    }

    // Allocate new buffer from slab
    char *new_buffer;
    int ret = k_mem_slab_alloc(&dashio_rx_message_slab, (void **)&new_buffer, K_NO_WAIT);
    if (ret != 0) {
        LOG_ERR("Failed to allocate message buffer from pool");
        return -ENOMEM;
    }

    // Copy existing data if buffer was previously allocated AND has data
    if (dm->buffer_capacity > 0 && dm->message != NULL && dm->message_length > 0) {
        memcpy(new_buffer, dm->message, dm->message_length);

        // Only free if it was from our slab (capacity == DASHIO_RX_MESSAGE_BUFFER_SIZE)
        if (dm->buffer_capacity == DASHIO_RX_MESSAGE_BUFFER_SIZE) {
            k_mem_slab_free(&dashio_rx_message_slab, (void *)dm->message);
        }
    }

    dm->message = new_buffer;
    dm->buffer_capacity = DASHIO_RX_MESSAGE_BUFFER_SIZE;

    return 0;
}

// Helper function to free message buffer
void dashio_free_rx_message_buffer(dashio_rx_message_t *dm)
{
    if (dm && dm->message) {
        k_mem_slab_free(&dashio_rx_message_slab, (void *)dm->message);
        dm->message = NULL;
        dm->buffer_capacity = 0;
        dm->message_length = 0;
    }
}

// Grow tokens array
static int grow_tokens_array(dashio_rx_message_t *dm)
{
	if (!dm) {
		return -1;
	}

	if (dm->token_len < dm->tokens_capacity) {
		return 0;
	}

	size_t new_capacity = dm->tokens_capacity;
	if (new_capacity == 0) {
		new_capacity = 8;
	} else {
		new_capacity *= 2;
	}

	char **new_tokens = k_realloc(dm->msg_tokens, new_capacity * sizeof(char *));
	if (!new_tokens) {
		LOG_ERR("Failed to reallocate tokens array to %zu entries", new_capacity);
		return -1;
	}

	dm->msg_tokens = new_tokens;
	dm->tokens_capacity = new_capacity;
	return 0;
}

// Parse tokens into dashio_rx_msg_t structure
static int parse_tokens_to_rx_msg(dashio_rx_message_t *dm)
{
	if (!dm || !dm->completed_msg) {
		return -EINVAL;
	}

	dashio_rx_msg_t *rx_msg = dm->completed_msg;
	rx_msg->control_type = dm->control_type;
	rx_msg->dashio_from_connection = dm->dashio_connection;

	if (dm->token_len == 0) {
		return -EBADMSG;
	}
	// Handle WHO message (single token)
	if (dm->token_len == 1 && dm->control_type == DASHIO_CONTROL_WHO) {
		return 0; // WHO message is complete with just control type
	}

	// All other messages need device_id
	if (dm->token_len < 2) {
		return -EBADMSG;
	}

	// First token is device_id (except for WHO)
	if (dm->control_type != DASHIO_CONTROL_WHO) {
		rx_msg->device_id_hash = fnv1a_hash(dm->msg_tokens[0], strlen(dm->msg_tokens[0]));
	}

	// Parse based on control type and token structure
	switch (dm->control_type) {
	case DASHIO_CONTROL_WHO:
		// Already handled above
		break;
	case DASHIO_CONTROL_CONNECT:
	case DASHIO_CONTROL_STATUS:
		// Simple 2-token messages: device_id + control
		break;
	case DASHIO_CONTROL_LOG:
	case DASHIO_CONTROL_TIME_GRAPH:
	case DASHIO_CONTROL_MAP:
		// Format: device_id + control + control_id + req_id + timestamp
		if (dm->token_len >= 5) {
			rx_msg->control_id_hash =
				fnv1a_hash(dm->msg_tokens[2], strlen(dm->msg_tokens[2]));
			rx_msg->control_data.dsm_request.req_id = safe_strdup(dm->msg_tokens[3]);
			if (!rx_msg->control_data.dsm_request.req_id) {
				return -ENOMEM;
			}
			rx_msg->control_data.dsm_request.from_time =
				parse_iso8601_utc(dm->msg_tokens[4]);
		}
		break;
	case DASHIO_CONTROL_CLOCK:
		// Format: device_id + control + req_id + timestamp
		if (dm->token_len >= 4) {
			rx_msg->control_data.dsm_request.req_id = safe_strdup(dm->msg_tokens[2]);
			if (!rx_msg->control_data.dsm_request.req_id) {
				return -ENOMEM;
			}
			safe_parse_time(dm->msg_tokens[3],
					&rx_msg->control_data.dsm_request.from_time);
		}
		break;
	case DASHIO_CONTROL_CONFIG:
	case DASHIO_CONTROL_CONFIG64:
		// Format: device_id + control + req_id + screen_width
		if (dm->token_len >= 4) {
			rx_msg->control_data.cfg_request.req_id = safe_strdup(dm->msg_tokens[2]);
			if (!rx_msg->control_data.cfg_request.req_id) {
				return -ENOMEM;
			}
			safe_parse_uint8(dm->msg_tokens[3],
					 &rx_msg->control_data.cfg_request.screen_width);
		}
		break;
	case DASHIO_CONTROL_DASHIO:
		// Format: device_id + control + credential + password
		if (dm->token_len >= 4) {
			rx_msg->control_data.credentials.credential =
				safe_strdup(dm->msg_tokens[2]);
			rx_msg->control_data.credentials.password = safe_strdup(dm->msg_tokens[3]);
			rx_msg->control_data.credentials.country_code = NULL;
			if (!rx_msg->control_data.credentials.credential ||
			    !rx_msg->control_data.credentials.password) {
				return -ENOMEM;
			}
		}
		break;
	case DASHIO_CONTROL_WIFI:
		// Format: device_id + control + country_code + credential + password
		if (dm->token_len >= 5) {
			rx_msg->control_data.credentials.country_code =
				safe_strdup(dm->msg_tokens[2]);
			rx_msg->control_data.credentials.credential =
				safe_strdup(dm->msg_tokens[3]);
			rx_msg->control_data.credentials.password = safe_strdup(dm->msg_tokens[4]);
			if (!rx_msg->control_data.credentials.credential ||
			    !rx_msg->control_data.credentials.password ||
			    !rx_msg->control_data.credentials.country_code) {
				return -ENOMEM;
			}
		}
		break;
	case DASHIO_CONTROL_BUTTON:
	case DASHIO_CONTROL_MENU:
	case DASHIO_CONTROL_BUTTON_GROUP:
		// Format: device_id + control + control_id
		if (dm->token_len >= 3) {
			rx_msg->control_id_hash =
				fnv1a_hash(dm->msg_tokens[2], strlen(dm->msg_tokens[2]));
		}
		break;
	case DASHIO_CONTROL_KNOB:
	case DASHIO_CONTROL_SLIDER:
		// Format: device_id + control + control_id + value
		if (dm->token_len >= 4) {
			rx_msg->control_id_hash =
				fnv1a_hash(dm->msg_tokens[2], strlen(dm->msg_tokens[2]));
			if (safe_parse_float(dm->msg_tokens[3],
					     &rx_msg->control_data.rx_float_value) < 0) {
				return -EBADMSG;
			}
		}
		break;
	case DASHIO_CONTROL_TEXT:
	case DASHIO_CONTROL_COLOR:
		// Format: device_id + control + control_id + text
		if (dm->token_len >= 4) {
			rx_msg->control_id_hash =
				fnv1a_hash(dm->msg_tokens[2], strlen(dm->msg_tokens[2]));
			rx_msg->control_data.text = safe_strdup(dm->msg_tokens[3]);
			if (!rx_msg->control_data.text) {
				return -ENOMEM;
			}
		}
		break;
	case DASHIO_CONTROL_DEVICE_NAME:
		// Format: device_id + control + text
		if (dm->token_len >= 3) {
			rx_msg->control_data.text = safe_strdup(dm->msg_tokens[2]);
			if (!rx_msg->control_data.text) {
				return -ENOMEM;
			}
		}
		break;
	case DASHIO_CONTROL_SELECTOR:
		// Format: device_id + control + control_id + value
		if (dm->token_len >= 4) {
			rx_msg->control_id_hash =
				fnv1a_hash(dm->msg_tokens[2], strlen(dm->msg_tokens[2]));
			if (safe_parse_int(dm->msg_tokens[3], &rx_msg->control_data.rx_int_value) <
			    0) {
				return -EBADMSG;
			}
		}
		break;
	case DASHIO_CONTROL_DATA: {
		//       0              1             2             3            4        5
		// \t DeviceID \t Message_Type \t Data_type \t data_msg_type \t JSON \t data \n
		rx_msg->control_id_hash = 0;
		if (dm->token_len >= 5) {
			rx_msg->control_data.dashio_data.json_str = safe_strdup(dm->msg_tokens[4]);
			rx_msg->control_data.dashio_data.data_message_type =
				parse_dashio_control(dm->msg_tokens[3]);
			rx_msg->control_data.dashio_data.data_type =
				parse_dashio_control(dm->msg_tokens[2]);
		}
		if (dm->token_len > 5) {
			if (rx_msg->control_data.dashio_data.data_type == DASHIO_DATA_TYPE_OTA) {
				ssize_t len_added = base64_add_to_data_control_buffer(
				 	dm->msg_tokens[5], strlen(dm->msg_tokens[5]));
			} else {
				add_to_data_control_buffer(dm->msg_tokens[5], strlen(dm->msg_tokens[5]));
			}
		}
	} break;
	default:
		// Unknown control type - basic parsing only
		break;
	}
	return 0;
}

// Process incoming fragment and update message parsing
// Returns: pointer to next unprocessed part of fragment if message complete,
//          NULL if fragment completely processed but message incomplete,
//          NULL on error (check dm->error_state and errno)
const char *dashio_message_append_fragment(dashio_rx_message_t *dm, const char *fragment,
					   size_t fragment_len)
{
	if (!dm || !fragment) {
		if (dm) {
			dm->error_state = EINVAL;
		}
		return NULL;
	}

	// Clear error states at start
	dm->error_state = 0;

	if (fragment_len == 0) {
		return dm->is_complete ? fragment : NULL;
	}

	// Process each character in the fragment
	for (size_t i = 0; i < fragment_len; i++) {
		char ch = fragment[i];
		// If we have a completed message, we shouldn't be processing more characters
		// This handles the case where multiple messages are in one fragment
		if (dm->is_complete) {
			// Return pointer to remaining unprocessed data
			return fragment + i;
		}

		// Ensure we have enough space in message buffer
		if (grow_dashio_message_buffer(dm, dm->message_length) < 0) {
			dm->error_state = ENOMEM;
			return NULL;
		}

		// Handle start of message - must begin with \t
		if (!dm->started) {
			if (ch != '\t') {
				dm->error_state = EBADMSG;
				return NULL; // Invalid format - must start with tab
			}
			dm->started = 1;
			continue;
		}

		// TODO: Deal with DATA from the data control.
		// Need to check if control type is data
		// and if we are at the data part of the
		// message.

		// Add character to buffer
		dm->message[dm->message_length++] = ch;

		// Process special characters
		if (ch == '\t') {
			// Complete current token
			dm->message[dm->message_length - 1] =
				'\0'; // Replace \t with null terminator

			// Ensure tokens array has space
			if (grow_tokens_array(dm) < 0) {
				dm->error_state = ENOMEM;
				return NULL;
			}

			// Add pointer to completed token
			dm->msg_tokens[dm->token_len++] = dm->message + dm->last_token_start;

			// Start next token
			dm->last_token_start = dm->message_length;

		} else if (ch == '\n') {
			// Message is complete
			dm->message[dm->message_length - 1] =
				'\0'; // Replace \n with null terminator
			dm->is_complete = 1;

			// Add final token if there's content
			if (dm->message_length > dm->last_token_start) {
				if (grow_tokens_array(dm) < 0) {
					dm->error_state = ENOMEM;
					return NULL;
				}
				dm->msg_tokens[dm->token_len++] =
					dm->message + dm->last_token_start;
				if (dm->token_len == 1) {
					// Only one token so it should be a WHO
					dm->control_type = parse_dashio_control(dm->msg_tokens[0]);
				} else if (dm->token_len > 1) {
					// Second token should be the control
					dm->control_type = parse_dashio_control(dm->msg_tokens[1]);
				}
				// Parse tokens into dashio_rx_msg_t structure
				if (parse_tokens_to_rx_msg(dm) < 0) {
					dm->error_state = EBADMSG;
					return NULL;
				}
			}
			// Return pointer to next character in fragment (or end of string)
			return fragment + i + 1;
		}
	}

	// Null-terminate current message buffer
	if (dm->message && dm->message_length < dm->buffer_capacity) {
		dm->message[dm->message_length] = '\0';
	}

	// Fragment completely processed but message incomplete
	return NULL;
}
