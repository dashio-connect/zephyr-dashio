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
#if defined(CONFIG_DASHIO_CERT)
#include <dashio_cert.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
#include <dashio_installation.h>
#endif
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>

LOG_MODULE_REGISTER(dashio_rx_msg_parser, CONFIG_DASHIO_RX_MSG_PARSER_LOG_LEVEL);

#if defined(CONFIG_DASHIO_CERT)
/* A CRT message carries a certificate and a CA */
#define DASHIO_RX_CRT_SIZE ROUND_UP(DASHIO_CRT_MSG_MAX_LEN, 4)
#else
#define DASHIO_RX_CRT_SIZE 0
#endif
#if defined(CONFIG_DASHIO_TASKS)
/* A DATA TSK UPDATE carries a task's JSON, after the chunk's own JSON */
#define DASHIO_RX_TSK_SIZE ROUND_UP(CONFIG_DASHIO_TASK_JSON_SIZE + 256, 4)
#else
#define DASHIO_RX_TSK_SIZE 0
#endif
#define DASHIO_RX_BASE_SIZE MAX(1024, MAX(DASHIO_RX_CRT_SIZE, DASHIO_RX_TSK_SIZE))
#if defined(CONFIG_DASHIO_DATA_OTA)
/* Base message + base64 encoded OTA chunk, 4-byte aligned */
#define DASHIO_OTA_ENCODED_SIZE ((CONFIG_DASHIO_OTA_CHUNK_SIZE + 2) / 3 * 4)
#define DASHIO_RX_MESSAGE_BUFFER_SIZE ((DASHIO_RX_BASE_SIZE + DASHIO_OTA_ENCODED_SIZE + 3) & ~3)
#else
#define DASHIO_RX_MESSAGE_BUFFER_SIZE DASHIO_RX_BASE_SIZE
#endif

/* Shared by the parsers: each holds one only while a message is part way through */
#define DASHIO_RX_MESSAGE_BUFFER_COUNT CONFIG_DASHIO_RX_BUF_COUNT

DASHIO_MEM_SLAB_DEFINE_STATIC(dashio_rx_message_slab, DASHIO_RX_MESSAGE_BUFFER_SIZE,
			      DASHIO_RX_MESSAGE_BUFFER_COUNT, 4);

/* The control's ID and its hash, which handlers are found by */
static void set_control_id(dashio_rx_msg_t *rx_msg, const char *control_id)
{
	rx_msg->control_id = (char *)control_id; // Copied with the message's other strings
	rx_msg->control_id_hash = fnv1a_hash(control_id, strlen(control_id));
}

// Parse tokens into dashio_rx_msg_t structure
static int parse_tokens_to_rx_msg(dashio_rx_message_t *dm)
{
	if (!dm) {
		return -EINVAL;
	}

	/* String fields point at the tokens in dm->message: no copies */
	dashio_rx_msg_t *rx_msg = &dm->completed_msg;

	dashio_rx_msg_init(rx_msg);
	rx_msg->dashio_from_connection = dm->dashio_connection;

	if (dm->token_len == 0) {
		return -EBADMSG;
	}
	// A WHO has one token, "WHO"; the control is otherwise the second token, after the device ID
	rx_msg->control_type = parse_dashio_control(dm->msg_tokens[(dm->token_len == 1) ? 0 : 1]);
	if (rx_msg->control_type == DASHIO_CONTROL_INVALID) {
		return -ENOTSUP;
	}
	/* The Dash app asks for a factory reset with RST FRST */
	if (rx_msg->control_type == DASHIO_CONTROL_RESET && dm->token_len >= 3 &&
	    strcmp(dm->msg_tokens[2], "FRST") == 0) {
		rx_msg->control_type = DASHIO_CONTROL_FACTORY_RESET;
	}

	// Handle WHO message (single token)
	if (dm->token_len == 1 && rx_msg->control_type == DASHIO_CONTROL_WHO) {
		return 0; // WHO message is complete with just control type
	}

	// All other messages need device_id
	if (dm->token_len < 2) {
		return -EBADMSG;
	}

	// First token is device_id (except for WHO)
	if (rx_msg->control_type != DASHIO_CONTROL_WHO) {
		rx_msg->device_id_hash = fnv1a_hash(dm->msg_tokens[0], strlen(dm->msg_tokens[0]));
	}

	// Parse based on control type and token structure
	switch (rx_msg->control_type) {
	case DASHIO_CONTROL_WHO:
		// Already handled above
		break;
	case DASHIO_CONTROL_STATUS:
		// Simple 2-token messages: device_id + control
		break;
	case DASHIO_CONTROL_PROVISIONING:
		// Format: device_id + control when the app opens the provisioning menu. Its "control
		// ID" is PROV, the parent of the controls in the menu. A setting from the menu adds
		// setting + value [+ value2], e.g. PROV GNSS ONE 30.
		set_control_id(rx_msg, "PROV");
		if (dm->token_len >= 4) {
			rx_msg->control_data.prov.setting = dm->msg_tokens[2];
			rx_msg->control_data.prov.value = dm->msg_tokens[3];
			if (dm->token_len >= 5) {
				rx_msg->control_data.prov.value2 = dm->msg_tokens[4];
			}
		}
		break;
	case DASHIO_CONTROL_STORE_AND_FORWARD:
		// Format: device_id + control + END [+ count], from the Dash server after the held
		// commands
		if (dm->token_len >= 3) {
			set_control_id(rx_msg, dm->msg_tokens[2]);
		}
		break;
	case DASHIO_CONTROL_CONNECT:
		// Format: device_id + control [+ nonce + public_key], the BLE security handshake
		if (dm->token_len >= 4) {
			rx_msg->control_data.sec_connect.nonce = dm->msg_tokens[2];
			rx_msg->control_data.sec_connect.public_key = dm->msg_tokens[3];
		}
		break;
	case DASHIO_CONTROL_SECURITY:
		// Format: device_id + control + kind + value, e.g. SEC TAG <tag>, SEC KEY <key>
		if (dm->token_len < 4) {
			return -EBADMSG;
		}
		rx_msg->control_data.sec.kind = dm->msg_tokens[2];
		rx_msg->control_data.sec.value = dm->msg_tokens[3];
		break;
	case DASHIO_CONTROL_ENCRYPTED:
		// Format: device_id + control + counter + gcm_tag + cipher
		if (dm->token_len < 5) {
			return -EBADMSG;
		}
		rx_msg->control_data.enc.counter = dm->msg_tokens[2];
		rx_msg->control_data.enc.gcm_tag = dm->msg_tokens[3];
		rx_msg->control_data.enc.cipher = dm->msg_tokens[4];
		break;
	case DASHIO_CONTROL_LOG:
	case DASHIO_CONTROL_TIME_GRAPH:
	case DASHIO_CONTROL_MAP:
		// Format: device_id + control + control_id + req_id + timestamp
		if (dm->token_len < 5) {
			return -EBADMSG;
		}
		set_control_id(rx_msg, dm->msg_tokens[2]);
		rx_msg->control_data.dsm_request.req_id = dm->msg_tokens[3];
		rx_msg->control_data.dsm_request.from_time =
			parse_iso8601_utc(dm->msg_tokens[4]);
		break;
	case DASHIO_CONTROL_CLOCK:
		// Format: device_id + control + req_id + timestamp, or from the Dash server,
		// device_id + control + epoch seconds
		if (dm->token_len < 3) {
			return -EBADMSG;
		}
		if (dm->token_len >= 4) {
			rx_msg->control_data.dsm_request.req_id = dm->msg_tokens[2];
		}
		if (safe_parse_time(dm->msg_tokens[dm->token_len >= 4 ? 3 : 2],
				    &rx_msg->control_data.dsm_request.from_time) < 0) {
			return -EBADMSG;
		}
		break;
	case DASHIO_CONTROL_CONFIG:
	case DASHIO_CONTROL_CONFIG64:
		// Format: device_id + control + req_id [+ screen_width]
		if (dm->token_len < 3) {
			return -EBADMSG;
		}
		rx_msg->control_data.cfg_request.req_id = dm->msg_tokens[2];
		if (dm->token_len >= 4) {
			(void)safe_parse_uint8(dm->msg_tokens[3],
					       &rx_msg->control_data.cfg_request.screen_width);
		}
		break;
	case DASHIO_CONTROL_DASHIO:
		// Format: device_id + control + credential + password
		if (dm->token_len < 4) {
			return -EBADMSG;
		}
		rx_msg->control_data.credentials.credential =
			dm->msg_tokens[2];
		rx_msg->control_data.credentials.password = dm->msg_tokens[3];
		rx_msg->control_data.credentials.country_code = NULL;
		break;
	case DASHIO_CONTROL_WIFI:
		// Format: device_id + control + country_code + credential + password
		if (dm->token_len < 5) {
			return -EBADMSG;
		}
		rx_msg->control_data.credentials.country_code =
			dm->msg_tokens[2];
		rx_msg->control_data.credentials.credential =
			dm->msg_tokens[3];
		rx_msg->control_data.credentials.password = dm->msg_tokens[4];
		break;
	case DASHIO_CONTROL_BUTTON:
	case DASHIO_CONTROL_MENU:
	case DASHIO_CONTROL_BUTTON_GROUP:
		// Format: device_id + control + control_id
		if (dm->token_len < 3) {
			return -EBADMSG;
		}
		set_control_id(rx_msg, dm->msg_tokens[2]);
		break;
	case DASHIO_CONTROL_KNOB:
	case DASHIO_CONTROL_SLIDER:
		// Format: device_id + control + control_id + value
		if (dm->token_len < 4) {
			return -EBADMSG;
		}
		set_control_id(rx_msg, dm->msg_tokens[2]);
		if (safe_parse_float(dm->msg_tokens[3],
				     &rx_msg->control_data.rx_float_value) < 0) {
			return -EBADMSG;
		}
		break;
	case DASHIO_CONTROL_TEXT:
	case DASHIO_CONTROL_COLOR:
		// Format: device_id + control + control_id + text
		if (dm->token_len < 4) {
			return -EBADMSG;
		}
		set_control_id(rx_msg, dm->msg_tokens[2]);
		rx_msg->control_data.text = dm->msg_tokens[3];
		break;
	case DASHIO_CONTROL_DEVICE_NAME:
		// Format: device_id + control + text
		if (dm->token_len < 3) {
			return -EBADMSG;
		}
		rx_msg->control_data.text = dm->msg_tokens[2];
		break;
	case DASHIO_CONTROL_SELECTOR:
		// Format: device_id + control + control_id + value
		if (dm->token_len < 4) {
			return -EBADMSG;
		}
		set_control_id(rx_msg, dm->msg_tokens[2]);
		if (safe_parse_int(dm->msg_tokens[3], &rx_msg->control_data.rx_int_value) <
		    0) {
			return -EBADMSG;
		}
		break;
	case DASHIO_CONTROL_DATA: {
		//       0              1             2             3            4        5
		// \t DeviceID \t Message_Type \t Data_type \t data_msg_type \t JSON \t data \n
		rx_msg->control_id_hash = 0;
		if (dm->token_len < 4) { // e.g. "\t<id>\tDATA\tSDU\tACK\n" has no JSON
			return -EBADMSG;
		}
		rx_msg->control_data.dashio_data.data_message_type =
			parse_dashio_control(dm->msg_tokens[3]);
		rx_msg->control_data.dashio_data.data_type = parse_dashio_control(dm->msg_tokens[2]);
		if (dm->token_len >= 5) {
			rx_msg->control_data.dashio_data.json_str = dm->msg_tokens[4];
		}
#if defined(CONFIG_DASHIO_CERT)
		if (rx_msg->control_data.dashio_data.data_type == DASHIO_DATA_TYPE_CRT) {
			rx_msg->control_data.dashio_data.json_str = NULL; // Decoded here
			return dashio_crt_msg_decode(&rx_msg->control_data.dashio_data,
						     dm->token_len >= 5 ? dm->msg_tokens[4] : NULL,
						     dm->token_len >= 6 ? dm->msg_tokens[5] : NULL);
		}
#endif
#if defined(CONFIG_DASHIO_INSTALLATION)
		if (rx_msg->control_data.dashio_data.data_type == DASHIO_DATA_TYPE_INS) {
			rx_msg->control_data.dashio_data.json_str = NULL; // Decoded here
			return dashio_ins_msg_decode(&rx_msg->control_data.dashio_data,
						     dm->token_len >= 5 ? dm->msg_tokens[4] : NULL);
		}
#endif
#if defined(CONFIG_DASHIO_TASKS)
		if (rx_msg->control_data.dashio_data.data_type == DASHIO_DATA_TYPE_TSK &&
		    rx_msg->control_data.dashio_data.data_message_type == DASHIO_DATA_MSG_UPDATE &&
		    dm->token_len > 5) {
			dashio_data_payload_copy(&rx_msg->control_data.dashio_data,
						 dm->msg_tokens[5], CONFIG_DASHIO_TASK_JSON_SIZE);
			return 0;
		}
#endif
		if (dm->token_len > 5 &&
		    rx_msg->control_data.dashio_data.data_type == DASHIO_DATA_TYPE_OTA) {
			return dashio_data_payload_decode(&rx_msg->control_data.dashio_data,
							  dm->msg_tokens[5]);
		}
	} break;
	default:
		// Unknown control type - basic parsing only
		break;
	}
	return 0;
}

void dashio_rx_message_init(dashio_rx_message_t *dm)
{
	memset(dm, 0, sizeof(*dm));
}

void dashio_rx_message_reset(dashio_rx_message_t *dm)
{
	dm->message_length = 0;
	dm->token_len = 0;
	dm->last_token_start = 0;
	dm->discarding = false;
}

void dashio_rx_message_free(dashio_rx_message_t *dm)
{
	if (dm->message != NULL) {
		k_mem_slab_free(&dashio_rx_message_slab, dm->message);
		dm->message = NULL;
	}
	dashio_rx_message_reset(dm);
}

/* Drop the message being received, up to its '\n', at ch */
static void discard_message(dashio_rx_message_t *dm, char ch, int err)
{
	LOG_WRN("Received message dropped: %d", err);
	dashio_rx_message_reset(dm);
	dm->discarding = (ch != '\n');
}

/* End the token being received, at the '\t' or '\n' just stored at the end of the buffer */
static int end_token(dashio_rx_message_t *dm)
{
	if (dm->token_len >= DASHIO_RX_MAX_TOKENS) {
		return -EBADMSG; // More tokens than any DashIO message has
	}
	dm->message[dm->message_length - 1] = '\0';
	dm->msg_tokens[dm->token_len++] = dm->message + dm->last_token_start;
	dm->last_token_start = dm->message_length;
	return 0;
}

/* A message has ended: parse it and hand it to the DCM. Returns 1 if it was handed on. */
static int end_message(dashio_rx_message_t *dm)
{
	int err;

	if (dm->message_length == 1) {
		return 0; // A blank line
	}
	err = end_token(dm);
	if (err == 0) {
		err = parse_tokens_to_rx_msg(dm);
	}
	if (err == 0) {
		/* Taking the message, the DCM or deliver() takes what it owns */
		err = (dm->deliver != NULL) ? dm->deliver(&dm->completed_msg)
					    : send_rx_msg_to_dcm(&dm->completed_msg);
		if (err != 0) {
			dashio_rx_msg_release(&dm->completed_msg);
		}
	}
	if (err == -ENOTSUP) {
		/* The control's name is never secret, even in a decrypted message */
		LOG_WRN("Received message for unknown control %s dropped",
			dm->msg_tokens[(dm->token_len == 1) ? 0 : 1]);
		return 0;
	}
	if (err < 0) {
		LOG_WRN("Received message dropped: %d", err);
		return 0;
	}
	return 1;
}

int dashio_rx_feed(dashio_rx_message_t *dm, const char *data, size_t len)
{
	int handed_on = 0;

	for (size_t i = 0; i < len; i++) {
		char ch = data[i];

		if (dm->discarding) {
			if (ch == '\n') {
				dashio_rx_message_reset(dm);
			}
			continue;
		}
		if (dm->message_length == 0 && ch == '\t') {
			continue; // A message starts with a tab: tokens are between tabs
		}
		if (dm->message == NULL &&
		    k_mem_slab_alloc(&dashio_rx_message_slab, (void **)&dm->message, K_NO_WAIT) != 0) {
			LOG_ERR("No rx buffer");
			discard_message(dm, ch, -ENOMEM);
			continue;
		}
		if (dm->message_length >= DASHIO_RX_MESSAGE_BUFFER_SIZE) {
			discard_message(dm, ch, -EMSGSIZE);
			continue;
		}
		dm->message[dm->message_length++] = ch;

		if (ch == '\t') {
			if (end_token(dm) < 0) {
				discard_message(dm, ch, -EBADMSG);
			}
		} else if (ch == '\n') {
			if (dm->message_length >= 2 && dm->message[dm->message_length - 2] == '\r') {
				dm->message[--dm->message_length - 1] = '\n';
			}
			handed_on += end_message(dm);
			dashio_rx_message_reset(dm);
		}
	}
	if (dm->message_length == 0 && dm->message != NULL) {
		/* Between messages: give the buffer back for other connections */
		k_mem_slab_free(&dashio_rx_message_slab, dm->message);
		dm->message = NULL;
	}
	return handed_on;
}
