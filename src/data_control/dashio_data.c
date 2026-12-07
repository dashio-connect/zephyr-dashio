/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * DATA messages: each is handed to the module that owns its type (OTA, certificates,
 * installations, tasks, the storage manager's upload), and layout downloads are answered here. A
 * DATA message's payload (an OTA chunk, a CRT or INS message, a task's JSON) goes in a block that
 * travels with the message.
 */

#include <zephyr/logging/log.h>
#include <string.h>
#include <dashio_data.h>
#include <dashio_internals.h>
#include <zephyr/sys/base64.h>
#include <zephyr/sys/util.h>

#if IS_ENABLED(CONFIG_DASHIO_CERT)
#include <dashio_cert.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
#include <dashio_installation.h>
#endif

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
#include <dashio_ota_flash_manager.h>
#endif

LOG_MODULE_REGISTER(dashio_data, CONFIG_DASHIO_DATA_LOG_LEVEL);

/* JSON received and to send, for this file and OTA: both run on the DCM's work queue */
char json_to_decode[DASHIO_MAX_JSON_DECODE_LEN];
char json_encoded[DASHIO_MAX_JSON_ENCODED_LEN];

/* A chunk of a layout being downloaded, and its NUL */
static char data_control_tx_buffer[CONFIG_DASHIO_TX_CHUNK_SIZE + 1];

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA) || IS_ENABLED(CONFIG_DASHIO_CERT) ||                        \
	IS_ENABLED(CONFIG_DASHIO_TASKS)
/*
 * What a DATA message carries beyond its strings: an OTA chunk, a CRT message's certificate
 * (struct dashio_crt_msg), an INS message, or a task's JSON (DATA TSK UPDATE). The parser decodes
 * it into a block that goes with the message, freed once the DCM is done with it. One is enough:
 * the app sends the next chunk once the device has acknowledged this one, and a chunk that comes
 * while one is still being written is dropped, which the app's retry covers.
 */
#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
BUILD_ASSERT(CONFIG_DASHIO_OTA_CHUNK_SIZE % 4 == 0,
	     "CONFIG_DASHIO_OTA_CHUNK_SIZE: a multiple of 4");
#define OTA_PAYLOAD_SIZE CONFIG_DASHIO_OTA_CHUNK_SIZE
#else
#define OTA_PAYLOAD_SIZE 0
#endif
#if IS_ENABLED(CONFIG_DASHIO_CERT)
#define CRT_PAYLOAD_SIZE sizeof(struct dashio_crt_msg)
#else
#define CRT_PAYLOAD_SIZE 0
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
#define INS_PAYLOAD_SIZE sizeof(struct dashio_ins_msg)
#else
#define INS_PAYLOAD_SIZE 0
#endif
#if IS_ENABLED(CONFIG_DASHIO_TASKS)
#define TSK_PAYLOAD_SIZE (CONFIG_DASHIO_TASK_JSON_SIZE + 1)
#else
#define TSK_PAYLOAD_SIZE 0
#endif
#define DATA_PAYLOAD_SIZE                                                                          \
	ROUND_UP(MAX(MAX(MAX(OTA_PAYLOAD_SIZE, CRT_PAYLOAD_SIZE), INS_PAYLOAD_SIZE),               \
		     TSK_PAYLOAD_SIZE),                                                            \
		 4)

DASHIO_MEM_SLAB_DEFINE_STATIC(data_payload_slab, DATA_PAYLOAD_SIZE, 1, 4);

int dashio_data_payload_alloc(dashio_data_msg_t *data)
{
	if (k_mem_slab_alloc(&data_payload_slab, (void **)&data->payload, K_NO_WAIT) != 0) {
		data->payload = NULL;
		return -ENOMEM; // A chunk is still being written
	}
	return 0;
}

#if IS_ENABLED(CONFIG_DASHIO_TASKS)
void dashio_data_payload_copy(dashio_data_msg_t *data, const char *text, size_t max)
{
	size_t len = strlen(text);

	data->payload = NULL;
	data->payload_len = len;
	if (len > max) {
		return; /* Too long: the handler says so */
	}
	if (dashio_data_payload_alloc(data) != 0) {
		data->payload_len = 0;
		return;
	}
	memcpy(data->payload, text, len);
	data->payload[len] = '\0';
}
#endif

void dashio_rx_msg_release(dashio_rx_msg_t *msg)
{
	dashio_data_msg_t *data = &msg->control_data.dashio_data;

	if (msg->control_type == DASHIO_CONTROL_DATA && data->payload != NULL) {
		k_mem_slab_free(&data_payload_slab, data->payload);
		data->payload = NULL;
	}
}
#else
void dashio_rx_msg_release(dashio_rx_msg_t *msg)
{
	ARG_UNUSED(msg);
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
int dashio_data_payload_decode(dashio_data_msg_t *data, const char *base64)
{
	size_t len;
	int err = dashio_data_payload_alloc(data);

	if (err != 0) {
		return err;
	}
	err = base64_decode(data->payload, CONFIG_DASHIO_OTA_CHUNK_SIZE, &len,
			    (const uint8_t *)base64, strlen(base64));
	if (err != 0) {
		k_mem_slab_free(&data_payload_slab, data->payload);
		data->payload = NULL;
		return err; // -EINVAL not base64, -ENOMEM longer than a chunk
	}
	data->payload_len = len;
	return 0;
}
#else
bool dashio_ota_in_progress(void)
{
	return false;
}

bool dashio_ota_pending(void)
{
	return false;
}

int dashio_ota_confirm(void)
{
	return -ENOTSUP;
}

int dashio_data_payload_decode(dashio_data_msg_t *data, const char *base64)
{
	ARG_UNUSED(data);
	ARG_UNUSED(base64);
	return 0; // Nothing takes it
}
#endif

/*
 * DATA CFG GET: a chunk of a layout, for an app downloading it. The request names the chunk
 * (from 1) and the layout (assetID, its number of columns); the reply carries the chunk, with its
 * number, the number of chunks and the chunk's hash.
 */
static dashio_data_error_code_t layout_get(const char *json_str,
					   const dashio_connection_t *dash_connection)
{
	dashio_data_json_get_rx_t get_rx = {.chunkNum = DASHIO_JSON_OPTIONAL_INT_SENTINEL};

	/* json_obj_parse() writes into the text it parses */
	safe_string_copy(json_to_decode, DASHIO_MAX_JSON_DECODE_LEN, json_str, strlen(json_str));
	if (json_obj_parse(json_to_decode, strlen(json_to_decode), dashio_data_json_get_rx_descr,
			   ARRAY_SIZE(dashio_data_json_get_rx_descr), &get_rx) < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}
	if (get_rx.chunkNum == DASHIO_JSON_OPTIONAL_INT_SENTINEL || get_rx.chunkNum < 1) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	if (get_rx.devType != NULL && strcmp(get_rx.devType, dashio_device.device_type) != 0) {
		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
	}

	uint8_t columns = (get_rx.assetID != NULL) ? (uint8_t)(get_rx.assetID[0] - '0') : 1;
	uint8_t layout = dashio_map_screen_number((columns >= 1 && columns <= 3) ? columns : 1);
	config_info_t info;

	if (get_config_info_from_settings(layout, &info) != 0) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	int len = get_config_from_settings(layout, get_rx.chunkNum - 1, data_control_tx_buffer);

	if (len < 0) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	char asset_id[2] = {'0' + layout, '\0'};
	char hash[17];
	dashio_data_json_get_tx_t get_tx = {
		.appID = "",
		.assetID = asset_id,
		.chunkNum = get_rx.chunkNum,
		.numChunks = DIV_ROUND_UP(info.stored_size, CONFIG_DASHIO_TX_CHUNK_SIZE),
		.hash = hash,
	};

	snprintk(hash, sizeof(hash), "%016llx",
		 (unsigned long long)fnv1a_hash(data_control_tx_buffer, len));
	if (json_obj_encode_buf(dashio_data_json_get_tx_descr,
				ARRAY_SIZE(dashio_data_json_get_tx_descr), &get_tx, json_encoded,
				DASHIO_MAX_JSON_ENCODED_LEN) != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}
	(void)dashio_send_data_cfg_get_msg(dash_connection, json_encoded, data_control_tx_buffer);
	return DASHIO_DATA_CONTINUE;
}

void dashio_data_not_supported(const dashio_connection_t *to, const char *identifier,
			       dashio_controls_t message_type)
{
	char code[4];

	/* The app's requests. SDU is the storage manager's upload: the Dash server sends its REQUEST */
	if ((message_type != DASHIO_DATA_MSG_REQUEST && message_type != DASHIO_DATA_MSG_UPDATE) ||
	    identifier == NULL || identifier[0] == '\0' || strcmp(identifier, "SDU") == 0) {
		return;
	}
	snprintk(code, sizeof(code), "%d", DASHIO_DATA_NOT_SUPPORTED);
	(void)dashio_send_data_msg(to, identifier, "ERR", code, NULL);
}

/* DATA: OTA, a layout download, the storage manager's upload to the Dash server, certificates */
static enum dashio_msg_result process_data_message(dashio_rx_msg_t *data_msg)
{
	dashio_data_msg_t *data = &data_msg->control_data.dashio_data;
	dashio_connection_t *from = &data_msg->dashio_from_connection;
	dashio_data_error_code_t err;

	switch (data->data_type) {
#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
	case DASHIO_DATA_TYPE_OTA:
		err = parse_ota(data, from);
		if (err == DASHIO_DATA_NOT_SUPPORTED) {
			/* An action this firmware doesn't have: an update under way goes on */
			dashio_data_not_supported(from, "OTA", data->data_message_type);
		} else if (err != DASHIO_DATA_CONTINUE && err != DASHIO_DATA_FINISHED) {
			dashio_send_ota_error(from, err);
			dashio_ota_end(-EIO);
		}
		break;
#endif
#if IS_ENABLED(CONFIG_DASHIO_CERT)
	case DASHIO_DATA_TYPE_CRT:
		dashio_crt_message(data_msg);
		break;
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
	case DASHIO_DATA_TYPE_INS:
		dashio_ins_message(data_msg);
		break;
#endif
#if IS_ENABLED(CONFIG_DASHIO_TASKS)
	case DASHIO_DATA_TYPE_TSK:
		dashio_task_data_message(data_msg);
		break;
#endif
#if IS_ENABLED(CONFIG_DASHIO_STORAGE_MANAGER)
	case DASHIO_DATA_TYPE_SDU:
		err = dashio_dsm_sdu_message(data->data_message_type, data->json_str, from);
		if (err != DASHIO_DATA_CONTINUE && err != DASHIO_DATA_FINISHED) {
			LOG_WRN("SDU message error: %d", err);
		}
		break;
#endif
	case DASHIO_CONTROL_CONFIG: {
		if (data->data_message_type == DASHIO_DATA_MSG_GET) {
			err = layout_get((data->json_str != NULL) ? data->json_str : "", from);
			if (err != DASHIO_DATA_CONTINUE) {
				/* Not an OTA error to send */
				LOG_WRN("Layout download error: %d", err);
			}
		}
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
		/* The Dash server's answer to a chunk of the layout it asked for */
		dashio_controls_t reply = data->data_message_type;

		if ((reply == DASHIO_DATA_MSG_SVR_ACK || reply == DASHIO_DATA_MSG_SVR_NACK) &&
		    dashio_conn_is_dash_server(from)) {
			dashio_server_layout_reply(reply == DASHIO_DATA_MSG_SVR_ACK,
						   data->json_str);
		}
#endif
	} break;
	default:
		LOG_INF("DATA %s not supported", data->data_type_str);
		dashio_data_not_supported(from, data->data_type_str, data->data_message_type);
		break;
	}
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(data, DASHIO_CONTROL_DATA, process_data_message);
