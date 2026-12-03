#include <zephyr/logging/log.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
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



char json_to_decode[DASHIO_MAX_JSON_DECODE_LEN];
char json_encoded[DASHIO_MAX_JSON_ENCODED_LEN];

/* ==================================== The Data Transfer Buffer ==================================== */

dashio_data_process_state_t data_control_process_state;

char data_control_tx_buffer[CONFIG_DASHIO_TX_CHUNK_SIZE+1];

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA) || IS_ENABLED(CONFIG_DASHIO_CERT) ||                   \
	IS_ENABLED(CONFIG_DASHIO_TASKS)
/*
 * What a DATA message carries beyond its strings: an OTA chunk, a CRT message's certificate
 * (struct dashio_crt_msg), an INS message, or a task's JSON (DATA TSK UPDATE). The parser decodes it into a block that goes with the message, freed
 * once the DCM is done with it. One is enough: the app sends the next chunk once the device has
 * acknowledged this one, and a chunk that comes while one is still being written is dropped,
 * which the app's retry covers.
 */
#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
BUILD_ASSERT(CONFIG_DASHIO_OTA_CHUNK_SIZE % 4 == 0, "CONFIG_DASHIO_OTA_CHUNK_SIZE: a multiple of 4");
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
	data_control_process_state.fw_bytes_to_download = 0;
	data_control_process_state.fw_bytes_received = 0;
	data_control_process_state.transfer_state = state;
}


// Base64 lookup table: maps ASCII character to 6-bit value + 1
// Invalid characters remain 0
// We add 1 to all valid values so 'A' maps to 1 instead of 0
static void hash_to_str(uint64_t hash, char *key_buf, size_t buf_size)
{
	uint32_t high = (uint32_t)(hash >> 32);
	uint32_t low = (uint32_t)(hash & 0xFFFFFFFF);

	snprintf(key_buf, buf_size, "%08x%08x", high, low);
}



dashio_data_error_code_t dashio_data_cfg_get_handler(const dashio_connection_t *dash_connection)
{
	dashio_data_json_get_rx_t get_rx;
	LOG_DBG("Get RX Json: %s", json_to_decode);
	dashio_data_error_code_t err = parse_data_get_rx(json_to_decode, &get_rx);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("JSON error: %d", err);
		return err;
	}
	if (get_rx.devType && strcmp(get_rx.devType, dashio_device.device_type) != 0) {
		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
	}
	uint8_t sn = 0;
	if (get_rx.assetID != NULL) {
		sn = (uint8_t)(get_rx.assetID[0] - '0');
	}
	if ((sn < 1) || (sn > 3)) {
		sn = 1;
	}
	uint8_t screen_number = dashio_map_screen_number(sn);

	config_info_t info;
	int rc = get_config_info_from_settings(screen_number, &info);
	if (rc) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	size_t remaining = info.stored_size % CONFIG_DASHIO_TX_CHUNK_SIZE;
	uint16_t number_of_chunks = info.stored_size / CONFIG_DASHIO_TX_CHUNK_SIZE;
	if (remaining) {
		number_of_chunks++;
	}

	char sn_str[3];
	sn_str[0] = '0' + screen_number;
	sn_str[1] = '\0';
	dashio_data_json_get_tx_t get_tx;
	get_tx.appID = "";
	get_tx.assetID = sn_str;
	get_tx.chunkNum = get_rx.chunkNum;
	get_tx.numChunks = number_of_chunks;
	char hash_str[17];

	int ret = get_config_from_settings(screen_number, get_rx.chunkNum - 1, data_control_tx_buffer);
	if (ret< 0) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	uint64_t hash = fnv1a_hash(data_control_tx_buffer, ret);
	hash_to_str(hash, hash_str, 17);

	get_tx.hash = hash_str;
	//get_tx.hash = "";
	ret = encode_data_get_tx(&get_tx, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
	if (ret != DASHIO_DATA_CONTINUE) {
		return err;
	}
	LOG_DBG("GET TX: %s", json_encoded);

	dashio_send_data_cfg_get_msg(dash_connection, json_encoded, data_control_tx_buffer);

	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t parse_cfg(dashio_controls_t data_message_type, const char *json_str, dashio_connection_t *dash_connection)
{
	if (json_str == NULL) {
		json_str = "";
	}
	safe_string_copy(json_to_decode, DASHIO_MAX_JSON_DECODE_LEN, json_str, strlen(json_str));
	dashio_data_error_code_t err = DASHIO_DATA_MESSAGE_ERROR;
	switch (data_message_type) {
	case DASHIO_DATA_MSG_GET:
		LOG_DBG("Rx: GET");
		err = dashio_data_cfg_get_handler(dash_connection);
		break;
	case DASHIO_DATA_MSG_REQUEST:
		LOG_DBG("Rx: REQUEST");
		break;
	case DASHIO_DATA_MSG_UPDATE:
		LOG_DBG("Rx: UPDATE");
		break;
	default:
		break;
	}
	return err;
}


/* DATA: OTA, a layout download, the storage manager's upload to the Dash server, certificates */
static enum dashio_msg_result process_data_message(dashio_rx_msg_t *data_msg)
{
	dashio_data_error_code_t err = DASHIO_DATA_MESSAGE_ERROR;
	switch (data_msg->control_data.dashio_data.data_type) {
#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)
	case DASHIO_DATA_TYPE_OTA:
		err = parse_ota(&data_msg->control_data.dashio_data, &data_msg->dashio_from_connection);
		if (err != DASHIO_DATA_CONTINUE && err != DASHIO_DATA_FINISHED) {
			dashio_send_ota_error(&data_msg->dashio_from_connection, err);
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
		err = dashio_dsm_sdu_message(data_msg->control_data.dashio_data.data_message_type,
					     data_msg->control_data.dashio_data.json_str,
					     &data_msg->dashio_from_connection);
		if (err != DASHIO_DATA_CONTINUE && err != DASHIO_DATA_FINISHED) {
			LOG_WRN("SDU message error: %d", err);
		}
		break;
#endif
	case DASHIO_CONTROL_CONFIG:{
		LOG_DBG("RX: DATA CFG");
		if (data_msg->control_data.dashio_data.data_message_type == DASHIO_DATA_MSG_GET) {
			err = parse_cfg(data_msg->control_data.dashio_data.data_message_type, data_msg->control_data.dashio_data.json_str, &data_msg->dashio_from_connection);
			if (err != DASHIO_DATA_CONTINUE && err != DASHIO_DATA_FINISHED) {
				/* Not an OTA error to send */
				LOG_WRN("Layout download error: %d", err);
			}
		}
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
		/* The Dash server's answer to a chunk of the layout it asked for */
		dashio_controls_t reply = data_msg->control_data.dashio_data.data_message_type;

		if ((reply == DASHIO_DATA_MSG_SVR_ACK || reply == DASHIO_DATA_MSG_SVR_NACK) &&
		    dashio_conn_is_dash_server(&data_msg->dashio_from_connection)) {
			dashio_server_layout_reply(reply == DASHIO_DATA_MSG_SVR_ACK,
						   data_msg->control_data.dashio_data.json_str);
		}
#endif
	} break;
	default:
		LOG_DBG("data_type: %d, Not yet supported.", data_msg->control_data.dashio_data.data_type);
		break;
	}
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(data, DASHIO_CONTROL_DATA, process_data_message);
