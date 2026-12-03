/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_UTILS_H
#define DASHIO_UTILS_H

#include <dashio.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/settings/settings.h>
#include <zephyr/zbus/zbus.h>
#include <time.h>
#include <dashio_controls.h>

#if defined(CONFIG_DASHIO_DATA_CONTROL)
	#include <dashio_data_manager.h>
#endif

#if defined(CONFIG_DASHIO_APP_SET_WIFI) || defined(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
/* Kept with PSA protected storage (dashio_settings.c): its header's stubs aren't -Wextra clean */

// Define UIDs only when needed
#ifdef CONFIG_DASHIO_APP_SET_WIFI
#define WIFI_SSID_UID     0x1001
#define WIFI_PASSWORD_UID 0x1002
#endif

#ifdef CONFIG_DASHIO_APP_SET_DASH_LOGIN
#define DASH_USERNAME_UID 0x1003
#define DASH_PASSWORD_UID 0x1004
#endif

#endif /* PSA Protected Storage enabled */

#ifdef __cplusplus
extern "C" {
#endif

/* Error codes */
#define DASHIO_OK                0
#define DASHIO_INVALID_PARAM     -EINVAL
#define DASHIO_INVALID_CONN_TYPE -ENOTSUP

/* Invalid connection identifiers */
#define DASHIO_INVALID_SOCKET_FD   -1
#define DASHIO_INVALID_BLE_HANDLE  0
#define DASHIO_INVALID_CLIENT_ID   0
#define DASHIO_INVALID_SERIAL_PORT 0xFF
#define DASHIO_INVALID_GENERIC_ID  0

/* Connection type bitmasks for targeting */
#define DASHIO_TCP_CONN_BIT       (1 << DASHIO_TCP_CONN)
#define DASHIO_BLE_PERIPHERAL_BIT (1 << DASHIO_BLE_PERIPHERAL_CONN)
#define DASHIO_MQTT_CONN_BIT      (1 << DASHIO_MQTT_CONN)
#define DASHIO_LTE_CONN_BIT       (1 << DASHIO_LTE_CONN)
#define DASHIO_SERIAL_CONN_BIT    (1 << DASHIO_SERIAL_CONN)

/* Build DASHIO_ALL_CONN_BIT step by step */
#define DASHIO_ALL_CONN_BIT_BASE 0x00

#if IS_ENABLED(CONFIG_DASHIO_BLE)
#define DASHIO_ALL_CONN_BIT_BLE DASHIO_BLE_PERIPHERAL_BIT
#else
#define DASHIO_ALL_CONN_BIT_BLE 0
#endif

#if IS_ENABLED(CONFIG_DASHIO_TCP)
#define DASHIO_ALL_CONN_BIT_TCP DASHIO_TCP_CONN_BIT
#else
#define DASHIO_ALL_CONN_BIT_TCP 0
#endif

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
#define DASHIO_ALL_CONN_BIT_MQTT DASHIO_MQTT_CONN_BIT
#else
#define DASHIO_ALL_CONN_BIT_MQTT 0
#endif

#if IS_ENABLED(CONFIG_DASHIO_LTE)
#define DASHIO_ALL_CONN_BIT_LTE DASHIO_LTE_CONN_BIT
#else
#define DASHIO_ALL_CONN_BIT_LTE 0
#endif

/* The Dash server's transports: a message to the server goes to whichever is running */
#define DASHIO_DASH_SERVER_BITS (DASHIO_ALL_CONN_BIT_MQTT | DASHIO_ALL_CONN_BIT_LTE)

#if IS_ENABLED(CONFIG_DASHIO_SERIAL)
#define DASHIO_ALL_CONN_BIT_SERIAL DASHIO_SERIAL_CONN_BIT
#else
#define DASHIO_ALL_CONN_BIT_SERIAL 0
#endif

#define DASHIO_ALL_CONN_BIT                                                                        \
	(DASHIO_ALL_CONN_BIT_BASE | DASHIO_ALL_CONN_BIT_BLE | DASHIO_ALL_CONN_BIT_TCP |            \
	 DASHIO_DASH_SERVER_BITS | DASHIO_ALL_CONN_BIT_SERIAL)

#ifndef CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH
#define CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH 1024
#endif

/* ==================================== Data Control Errors ==================================== */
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
	DASHIO_OTA_IMAGE_TOO_BIG = 205,

	/* NVS errors (300-399) */
	DASHIO_NVS_OPEN_ERROR = 300,
	DASHIO_NVS_STORE_ERROR = 301,
	DASHIO_NVS_COMMIT_ERROR = 302
} dashio_data_error_code_t;

/* ================================== DATA Control Transfer Process Structs ==================================== */

typedef enum {
	DASHIO_DATA_TRANSFER_IDLE,
	DASHIO_DATA_TRANSFER_RECEIVING,
	DASHIO_DATA_TRANSFER_SENDING,
	DASHIO_DATA_TRANSFER_ERROR
} dashio_data_transfer_state_t;

typedef struct dashio_data_process_state {
	uint16_t current_chunk_num;
	uint8_t chunk_retry_counter;
	uint16_t total_number_chunks;
	uint32_t fw_bytes_to_download;
	uint32_t fw_bytes_received;
	dashio_data_transfer_state_t transfer_state;
} dashio_data_process_state_t;


// Structure to hold config info
typedef struct {
	uint32_t config_id;
	uint64_t stored_hash;
	size_t stored_size;
	bool has_stored_data;
} config_info_t;

/*
 * The library's large data buffers go in PSRAM on an ESP32 that has it
 * (CONFIG_DASHIO_BUFFERS_IN_PSRAM): zero-initialised data only, never kernel objects or stacks.
 */
#ifdef CONFIG_DASHIO_BUFFERS_IN_PSRAM
#define DASHIO_PSRAM_BSS Z_GENERIC_SECTION(.ext_ram.bss)
#else
#define DASHIO_PSRAM_BSS
#endif

/* A k_mem_slab whose blocks are in PSRAM where DASHIO_PSRAM_BSS is */
#define DASHIO_MEM_SLAB_DEFINE_STATIC(name, block_size, num_blocks, align)                         \
	K_MEM_SLAB_DEFINE_IN_SECT_STATIC(name, DASHIO_PSRAM_BSS, block_size, num_blocks, align)

/*
 * Outbound messages. Each one is a net_buf from the tx pool in dashio_tx_msg_manager.c, holding
 * the message, with where it goes in its user data. The sender publishes it on
 * dashio_outbound_chan, and each transport takes a reference in its queue (DASHIO_TX_QUEUE_DEFINE),
 * sends it from its own thread, then unrefs it. The buffer is freed once every transport is done.
 */
struct dashio_tx_meta {
	dashio_connection_t to; // Target connection, or DASHIO_ALL_CONN
	uint32_t target_mask;   // Connection types to send to
};

static inline struct dashio_tx_meta *dashio_tx_meta(struct net_buf *buf)
{
	return net_buf_user_data(buf);
}

ZBUS_CHAN_DECLARE(dashio_outbound_chan);

/* A transport's queue of outbound messages */
struct dashio_tx_queue {
	struct k_msgq *msgq;
	struct k_sem *flushed; // Given when the transport's thread reaches a flush's marker
	uint32_t conn_bit;     // The transport's DASHIO_*_CONN_BIT
	atomic_t active;       // Set once the transport's thread takes messages
};

/* Queue a published message if the transport is active and the message is for it */
void dashio_tx_queue_put(struct dashio_tx_queue *queue, struct net_buf *buf);

/* Start queueing messages for a transport, once its thread is ready to take them */
void dashio_tx_queue_start(struct dashio_tx_queue *queue);

/*
 * The next message for a transport, or NULL on timeout or at a flush's marker. net_buf_unref() it
 * once sent.
 */
struct net_buf *dashio_tx_queue_get(struct dashio_tx_queue *queue, k_timeout_t timeout);

/*
 * Wait until the transport's thread has finished with every message queued before the call, e.g.
 * before it disconnects on purpose. Not from that thread. 0, or -EAGAIN on timeout.
 */
int dashio_tx_queue_flush(struct dashio_tx_queue *queue, k_timeout_t timeout);

/* The message dashio_tx_queue_get() would return next, left in the queue; NULL if there's none */
struct net_buf *dashio_tx_queue_peek(struct dashio_tx_queue *queue);

/*
 * Define a transport's queue, and a zbus listener that fills it from dashio_outbound_chan. A queue
 * holds as many messages as the tx pool has buffers, so it never overflows.
 */
#define DASHIO_TX_QUEUE_DEFINE(_name, _conn_bit)                                                   \
	K_MSGQ_DEFINE(_name##_msgq, sizeof(struct net_buf *), CONFIG_DASHIO_TX_BUF_COUNT, 4);      \
	K_SEM_DEFINE(_name##_flushed, 0, 1);                                                       \
	static struct dashio_tx_queue _name = {                                                    \
		.msgq = &_name##_msgq, .flushed = &_name##_flushed, .conn_bit = (_conn_bit)};      \
	static void _name##_listener_cb(const struct zbus_channel *chan)                           \
	{                                                                                          \
		dashio_tx_queue_put(&_name, *(struct net_buf *const *)zbus_chan_const_msg(chan));  \
	}                                                                                          \
	ZBUS_LISTENER_DEFINE(_name##_listener, _name##_listener_cb);                               \
	ZBUS_CHAN_ADD_OBS(dashio_outbound_chan, _name##_listener, 0)

/* Most tokens in a received message, e.g. "\t<id>\tWIFI\t<country>\t<ssid>\t<password>\n" has 5 */
#define DASHIO_RX_MAX_TOKENS 12

/*
 * A transport's parser for received messages, one per connection. dashio_rx_feed() collects a
 * message's characters in a buffer from the rx slab (CONFIG_DASHIO_RX_BUF_COUNT, shared), splitting
 * it into null-terminated tokens in place, then parses it into completed_msg, whose strings point at
 * the tokens, and hands it to the DCM. The buffer goes back to the slab between messages.
 */
typedef struct {
	char *message;                          // From the rx slab, while a message is part received
	size_t message_length;                  // Characters in message
	char *msg_tokens[DASHIO_RX_MAX_TOKENS]; // The message's tokens, in message
	size_t token_len;                       // Number of tokens
	size_t last_token_start;                // Where the token being received starts
	bool discarding;                        // Dropping a bad message, up to its '\n'
	dashio_rx_msg_t completed_msg;          // The parsed message, while it's handed to the DCM
	dashio_connection_t dashio_connection;  // The connection the parser receives from
	int (*deliver)(const dashio_rx_msg_t *msg); // Takes each message; NULL: the DCM's queue
} dashio_rx_message_t;

typedef struct {
	char device_id[DASHIO_MAX_DEVICE_ID_LEN];
	uint64_t device_id_hash;
	char device_type[DASHIO_MAX_DEVICE_TYPE_LEN];
	char layout_id[DASHIO_MAX_LAYOUT_ID_LEN]; // WHO's: #<16 hex digits>, or nnn,nnn,nnn
	char device_name[DASHIO_MAX_DEVICE_NAME_LEN];
	char default_name[DASHIO_MAX_DEVICE_NAME_LEN]; // dashio_init()'s, for a NAME of "?"
} dashio_device_t;

int dashio_save_username(const char *new_addr, const size_t new_addr_len);
ssize_t dashio_load_username(char *addr, size_t addr_len);
int dashio_save_password(const char *new_addr, const size_t new_addr_len);
ssize_t dashio_load_password(char *addr, size_t addr_len);
int dashio_save_device_name(const char *new_name, const size_t new_name_len);
ssize_t dashio_load_device_name(char *name, size_t name_len);
int dashio_delete_device_name(void);
int dashio_save_device_type(const char *new_device_type, const size_t new_device_type_len);
ssize_t dashio_load_device_type(char *device_type, size_t device_type_len);

// Switch-based hasher
uint64_t fnv1a_hash(const char *str, size_t len);

// get the device_id from hwinfo
int get_hardware_device_id(char *dashio_device_id, ssize_t dashio_device_id_len);

// Helper function to safely copy string data with null termination
void safe_string_copy(char *dest, size_t dest_size, const char *src, size_t src_len);

// Helper function to safely parse integer
int safe_parse_int(const char *str, int *result);

// Helper function to safely parse float
int safe_parse_float(const char *str, float *result);

// Helper function to safely parse uint8_t
int safe_parse_uint8(const char *str, uint8_t *result);

// Helper function to safely parse time_t (assuming Unix timestamp)
int safe_parse_time(const char *str, time_t *result);

// Initialize a dashio_rx_msg_t structure
void dashio_rx_msg_init(dashio_rx_msg_t *msg);

// Copy a dashio_rx_msg_t, with the strings it points to copied into strings[strings_size]
int dashio_rx_msg_copy(const dashio_rx_msg_t *src, dashio_rx_msg_t *dst, char *strings,
		       size_t strings_size);

// Set up a parser, with no buffer until it receives
void dashio_rx_message_init(dashio_rx_message_t *dm);

// Release a parser's buffer, e.g. when its connection closes
void dashio_rx_message_free(dashio_rx_message_t *dm);

// Drop any partly received message
void dashio_rx_message_reset(dashio_rx_message_t *dm);

/*
 * Feed received bytes to a parser. Each complete message is handed to the DCM as it ends, so data
 * may hold several messages, or part of one. A message that's too long, malformed or can't be
 * queued is logged and dropped, up to its '\n'. Returns the number of messages handed on.
 */
int dashio_rx_feed(dashio_rx_message_t *dm, const char *data, size_t len);

/*
 * Queue a received message for the DCM, which then owns it. -ENOMEM if DCM_RX_QUEUE_SIZE are
 * already waiting; the message is still the caller's.
 */
int send_rx_msg_to_dcm(const dashio_rx_msg_t *dashio_message);

/*
 * A DATA message's chunk (OTA), decoded from base64 into a block of its own that goes with the
 * message. -ENOMEM while another chunk is still being written. Without OTA, the chunk is ignored.
 */
int dashio_data_payload_decode(dashio_data_msg_t *data, const char *base64);

/* A block for a DATA message's payload (OTA, CERT), in data->payload. -ENOMEM while one is in use */
int dashio_data_payload_alloc(dashio_data_msg_t *data);

/* Free what a received message owns (its OTA chunk or CRT payload), once whoever took it is done */
void dashio_rx_msg_release(dashio_rx_msg_t *msg);

/*
 * A DATA message's text payload (a task's JSON, DATA TSK UPDATE) copied into a block that goes
 * with the message. When it's longer than max, or no block is free, data->payload is NULL, with
 * payload_len its length (too long) or 0.
 */
void dashio_data_payload_copy(dashio_data_msg_t *data, const char *text, size_t max);

/* Significant digits in a control's value and in a table's, as python-dashio sends them */
#define DASHIO_FLOAT_DIGITS       5
#define DASHIO_TABLE_FLOAT_DIGITS 6

/* Whether a control ID can be sent (1 to DASHIO_CONTROL_ID_LEN characters); logs why not */
bool dashio_control_id_valid(const char *control_id);

void format_float(char *buffer, size_t buffer_len, float value);
void format_float_digits(char *buffer, size_t buffer_len, float value, int digits);

/* with_security: end with the BLE security level (S1, S2), for a BLE connection */
int make_who_msg(const char *device_type, const char *device_name, const char *revision,
		 bool with_security, char *result_msg, ssize_t result_msg_len);
/* control_id NULL: the bare form, "\t<device_id>\tSTE\t<control_type>\n" (STE SAF) */
int make_ste_msg(const char *control_type, const char *control_id, char *result_msg,
		 ssize_t result_msg_len);

int make_clk_request_msg(char *result_msg, ssize_t result_msg_len);

int make_connect_msg(char *result_msg, ssize_t result_msg_len);

int make_name_msg(const char *device_name, char *result_msg, ssize_t result_msg_len);
int make_wifi_msg(char *result_msg, ssize_t result_msg_len);
int make_dashio_msg(char *result_msg, ssize_t result_msg_len);

int make_cfg_msg_hdr(const char *app_id, char *result_msg, ssize_t result_msg_len);

int make_cfg_du_msg(const char *app_id, char *result_msg, ssize_t result_msg_len);

int dashio_set_wifi(const dashio_connection_t *dashio_to_connection, const char *wifi_ssid,
		    const char *wifi_password);

int make_alarm_msg(const char *alarm_id, const char *header, const char *body, char *result_msg,
		   ssize_t result_msg_len);

int make_event_log_msg(const char *control_id, dashio_color_t color, const char *const *lines,
		       size_t line_count, char *result_msg, ssize_t result_msg_len);
int make_map_waypoint_msg(const char *control_id, const char *track_id, double latitude,
			  double longitude, char *result_msg, ssize_t result_msg_len);
int make_audio_visual_display_msg(const char *control_id, const char *url, char *result_msg,
				  ssize_t result_msg_len);

int make_button_state(const char *control_id, dashio_button_state btn_state, char *result_msg,
		      ssize_t result_msg_len);

int make_button_state_icon_text(const char *control_id, const dashio_button_state btn_state,
				const dashio_icon icon, const char *text, char *result_msg,
				ssize_t result_msg_len);

int make_button_state_icon(const char *control_id, dashio_button_state btn_state, dashio_icon icon,
			   char *result_msg, ssize_t result_msg_len);

int make_color_picker_rgb(const char *control_id, uint8_t red, uint8_t green, uint8_t blue,
			  char *result_msg, ssize_t result_msg_len);

int make_dial_msg(const char *control_id, float dial_value, char *result_msg,
		  ssize_t result_msg_len);

int make_dial_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len);

int make_direction_msg(const char *control_id, float direction_value, const char *text,
		       char *result_msg, ssize_t result_msg_len);

int make_direction_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len);

int make_knob_msg(const char *control_id, float knob_value, char *result_msg,
		  ssize_t result_msg_len);

int make_knob_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len);

int make_knob_dial_msg(const char *control_id, float knob_dial_value, char *result_msg,
		       ssize_t result_msg_len);

int make_knob_dial_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len);

int make_selector_position_msg(const char *control_id, uint8_t position, char *result_msg,
			       ssize_t result_msg_len);

int make_selector_list_msg(const char *control_id, uint8_t position, const char **selection_list,
			   size_t list_size, char *result_msg, ssize_t result_msg_len);

int make_slider_msg(const char *control_id, float slider_value, char *result_msg,
		    ssize_t result_msg_len);

int make_slider_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len);

int make_single_bar_msg(const char *control_id, float bar_value, char *result_msg,
			ssize_t result_msg_len);
int make_single_bar_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len);

int make_double_bar_msg(const char *control_id, float bar1_value, float bar2_value,
			char *result_msg, ssize_t result_msg_len);
int make_double_bar_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len);

int make_text_box_msg(const char *control_id, char *textbox_text, dashio_color_t text_color,
		      char *result_msg, ssize_t result_msg_len);

int make_text_box_caption_msg(const char *control_id, const char *caption,
			      dashio_color_t text_color, char *result_msg, ssize_t result_msg_len);

int make_time_graph_bar_send_msg(const char *control_id, const char *line_id, const char *line_name,
				 dashio_color_t text_color, char axis_side, float value,
				 char *result_msg, ssize_t result_msg_len);

int make_time_graph_bool_send_msg(const char *control_id, const char *line_id,
				  const char *line_name, dashio_color_t text_color, char axis_side,
				  bool value, char *result_msg, ssize_t result_msg_len);

int make_time_graph_line_send_msg(const char *control_id, const char *line_id,
				  const char *line_name, dashio_color_t text_color, char axis_side,
				  float value, char *result_msg, ssize_t result_msg_len);

int make_time_graph_delete_send_msg(const char *control_id, const char *line_id,
				    const char *line_name, char *result_msg,
				    ssize_t result_msg_len);

int make_ota_err_msg(dashio_data_error_code_t err, char *result_msg, ssize_t result_msg_len);

int make_cfg_get_msg(const char *json, const char *data, char *result_msg, ssize_t result_msg_len);

int make_ota_status_msg(const char *msg, char *result_msg, ssize_t result_msg_len);

int make_ota_status_percent_msg(float percent, char *result_msg, ssize_t result_msg_len);

int make_ota_svr_upd_msg(const char *json, char *result_msg, ssize_t result_msg_len);

int make_ota_svr_info_msg(const char *json, char *result_msg, ssize_t result_msg_len);

int make_ota_request_msg(const char *json, char *result_msg, ssize_t result_msg_len);

int make_ota_update_msg(const char *json, char *result_msg, ssize_t result_msg_len);

#if IS_ENABLED(CONFIG_DASHIO_TABLE)
int make_table_send_row_msg(dashio_table_control_t *table, uint8_t row_indx, char *buffer,
			    size_t buffer_size);
#endif
#if IS_ENABLED(CONFIG_DASHIO_CHART)
int make_chart_send_line_msg(dashio_chart_control_t *chart, int line_indx, char *buffer,
			     size_t buffer_size);
#endif

/*
 * Keep layout config_id (its number of columns) in settings, if it differs from the one stored.
 * 1 when saved, 0 when unchanged, or a negative error.
 */
int save_config_if_changed(uint32_t config_id, const char *data, size_t len);

inline uint64_t make_combined_key(dashio_controls_t control_type, uint64_t control_id_hash)
{
	return ((uint64_t)control_type << 56) | (control_id_hash & 0x00FFFFFFFFFFFFFF);
}

/****************************/

void dashio_send_who(const dashio_connection_t *dashio_to_connection);
void dashio_set_device_name(const dashio_connection_t *from, const char *device_name);
void dashio_send_connect(const dashio_connection_t *dashio_to_connection);
void dashio_send_status(const dashio_connection_t *dashio_to_connection);

uint8_t dashio_map_screen_number(uint8_t config_number);

/* The built-in layout (config_N.c64) for a number of columns, or NULL if there's none */
const char *dashio_layout_c64(uint8_t column);

void dashio_send_config_du(const dashio_connection_t *dashio_to_connection, const char *app_id);

/* The ID the Dash server asks for a layout with (CFG), where an app puts its dashboard ID */
#define DASHIO_SERVER_CFG_ID "DASH"

/* Reply to the Dash server's CFG with the layout for that many columns, on the announce topic:
 * whole, or in DATA CFG SVR_UPD chunks when it's longer than the connection takes (#35) */
void dashio_send_config_to_server(uint8_t columns);

/* The layout as the CFG reply an app gets, whole, to conn */
int dashio_send_config_c64(const dashio_connection_t *conn, const char *app_id, const char *c64);

/* WHO's layout field: "#<hash>" for one layout, else the layouts' cfgRev list */
int dashio_layout_id(char *buffer, size_t buffer_size);

/* The Dash server's SVR_ACK or SVR_NACK for a chunk of the layout (DATA CFG) */
void dashio_server_layout_reply(bool ack, const char *json);

/* Send a ready-made message, e.g. from the storage manager */
int dashio_send_message(const char *message, size_t length,
			const dashio_connection_t *dashio_to_connection);

#ifdef CONFIG_DASHIO_DASH_SERVER
/* Send a ready-made message to the Dash server, on MQTT's announce topic */
int dashio_send_announce(const char *message);
#endif

extern dashio_device_t dashio_device;

/* Earlier clock readings mean the clock hasn't been set: 2023-11-14 */
#define DASHIO_VALID_TIME 1700000000

/* Erase a flash partition, e.g. PARTITION_ID(storage_partition) */
int erase_nvs_partition(int partition_id);

/* Publish an event for the application on dashio_app_event_chan; conn NULL for none */
void dashio_app_event(enum dashio_app_event event, const dashio_connection_t *conn, int64_t value);

/* Sets the clock from the board's RTC, if it has one with the time (dashio_clock.c) */
void dashio_clock_init(void);

/*
 * The DCM (dashio_connection_manager.c) handles received messages and the library's reactions to
 * events, one at a time, on its work queue. Modules add what they handle with
 * DASHIO_MSG_HANDLER_DEFINE() and DASHIO_EVENT_HANDLER_DEFINE(), so the DCM doesn't know about them.
 */
extern struct k_work_q dashio_dcm_work_q;

/*
 * The library's work goes on the DCM's queue, not the system work queue: its stack is small (1 KB
 * on the ESP32), and events published from work run the application's listeners on it too.
 */
static inline int dashio_work_submit(struct k_work *work)
{
	return k_work_submit_to_queue(&dashio_dcm_work_q, work);
}

static inline int dashio_work_schedule(struct k_work_delayable *dwork, k_timeout_t delay)
{
	return k_work_schedule_for_queue(&dashio_dcm_work_q, dwork, delay);
}

static inline int dashio_work_reschedule(struct k_work_delayable *dwork, k_timeout_t delay)
{
	return k_work_reschedule_for_queue(&dashio_dcm_work_q, dwork, delay);
}

/* The DCM's handling of a received message. Decrypted ones come from an ENC message over BLE. */
void dashio_dcm_process(dashio_rx_msg_t *msg, bool decrypted);

/* What a library message handler leaves for the application's handler */
enum dashio_msg_result {
	DASHIO_MSG_DONE,
	DASHIO_MSG_TO_APP,
};

struct dashio_msg_handler {
	dashio_controls_t control_type;
	enum dashio_msg_result (*handle)(dashio_rx_msg_t *msg);
};

/*
 * The library's handling of a type of message from the Dash app. Several handlers may take one
 * type. The application's handler gets the message if one of them returns DASHIO_MSG_TO_APP, or
 * if none takes the type and it's a message for a control, not for the device (WHO, STATUS...).
 */
#define DASHIO_MSG_HANDLER_DEFINE(_name, _type, _handle)                                           \
	static const STRUCT_SECTION_ITERABLE(dashio_msg_handler, dashio_msg_##_name) = {           \
		.control_type = (_type), .handle = (_handle)}

struct dashio_event_handler {
	void (*handle)(const struct dashio_app_event_msg *evt);
};

/*
 * The library's reaction to the events on dashio_app_event_chan, run on the DCM's work queue,
 * in order of _prio (a digit, lowest first).
 */
#define DASHIO_EVENT_HANDLER_DEFINE(_name, _prio, _handle)                                         \
	static const STRUCT_SECTION_ITERABLE(dashio_event_handler,                                 \
					     dashio_evt_##_prio##_##_name) = {.handle = (_handle)}

#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
/*
 * The Dash server (dashio_server.c). Start connecting, with the login the app set or the built-in
 * one: LTE now, WiFi MQTT when the network comes up.
 */
void dashio_server_start(void);

/* Enable or disable a transport, DASHIO_MQTT_CONN or DASHIO_LTE_CONN: -EBUSY while the other's on */
int dashio_server_enable(dashio_connection_type transport, bool enable);

/* Stop the enabled transport, or let it run again: flight mode */
void dashio_server_suspend(bool suspend);

/* Connected to the Dash server, over either transport */
bool dashio_server_connected(void);

#if IS_ENABLED(CONFIG_DASHIO_CONNECT_ON_ALARM)
/* Connected, and ONLINE and WHO sent: alarms can go now */
bool dashio_server_alarm_ready(void);
/* Hold an alarm until the server is ready, and connect for it (CONFIG_DASHIO_CONNECT_ON_ALARM) */
int dashio_server_hold_alarm(const char *control_id, const char *header, const char *body);
#endif
/* Send an alarm now, whether or not the server is ready */
int dashio_send_alarm_now(const char *control_id, const char *header, const char *body);

/* The owner's Dash username, which topics go under outside an installation */
#define DASHIO_SERVER_USERNAME_LEN 64
int dashio_server_username(char *out, size_t size);
#endif

#ifdef CONFIG_DASHIO_BLE_SECURITY
/* BLE security, in src/ble/dashio_ble_secure_link.c */

/* The security level WHO reports: "S1", or "S2" once the Dash server has confirmed a key */
const char *dashio_ble_sec_level(void);

/*
 * Handle a message from BLE in the DCM: the handshake (CONNECT, SEC TAG), ENC, and holding back
 * everything else until the connection has authenticated. True if it took the message.
 */
bool dashio_ble_sec_handle(const dashio_rx_msg_t *msg, bool decrypted);

/* True for the replies that go to BLE encrypted: NAME, WIFI, DASHIO and TCP */
bool dashio_ble_sec_is_private(const char *message, size_t len);

/* A BLE connection's security session, or NULL; in dashio_ble_peripheral.c */
struct dash_sec_session *dashio_ble_session(uint16_t handle);
#endif

#ifdef CONFIG_DASHIO_STORAGE_MANAGER
/* The storage manager, in src/dsm/dashio_dsm_port.c */
bool dashio_dsm_start(void);
dashio_data_error_code_t dashio_dsm_sdu_message(dashio_controls_t data_message_type,
						const char *json_str,
						dashio_connection_t *dash_connection);
/* The upload to the Dash server is over: dashio_store_uploading() false, then the event */
void dashio_dsm_upload_ended(const dashio_connection_t *conn, int err);
/*
 * Whether a live point for this time graph line, map track (sub_id) or event log must not go to
 * the Dash server: it's stored, and the server hasn't had everything stored yet
 */
bool dashio_dsm_hold_from_server(dashio_controls_t control_type, const char *control_id,
				 const char *sub_id);
#else
static inline bool dashio_dsm_hold_from_server(dashio_controls_t control_type,
					       const char *control_id, const char *sub_id)
{
	ARG_UNUSED(control_type);
	ARG_UNUSED(control_id);
	ARG_UNUSED(sub_id);
	return false;
}
#endif

/* The app has set a control: send its state next time even if it hasn't changed, to set it right */
void dashio_state_set_by_app(dashio_controls_t control_type, uint64_t control_id_hash);

/* Reply to a Menu or ButtonGroup tap with the states of the controls in it */
void dashio_send_container_states(const dashio_connection_t *dashio_to_connection,
				  dashio_controls_t container_type, uint64_t container_id_hash);

/* Helper function prototypes */
/**
 * @brief Copy dashio_connection
 * @param from_conn Pointer to connection structure to copy from
 * @param to_conn Pointer to connection structure to copy to
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_copy(const dashio_connection_t *from_conn, dashio_connection_t *to_conn);

/**
 * @brief Initialize a TCP connection structure
 * @param conn Pointer to connection structure to initialize
 * @param socket_fd TCP socket file descriptor
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_tcp_init(dashio_connection_t *conn, int socket_fd);

/**
 * @brief Initialize a BLE peripheral connection structure
 * @param conn Pointer to connection structure to initialize
 * @param handle BLE connection handle
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_ble_peripheral_init(dashio_connection_t *conn, uint16_t handle);

/**
 * @brief Initialize an MQTT connection structure
 * @param conn Pointer to connection structure to initialize
 * @param dash_msg_type Type of mqtt msg
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_mqtt_init(dashio_connection_t *conn, dashio_dash_msg_type dash_msg_type);

/**
 * @brief Initialize an LTE connection structure
 * @param conn Pointer to connection structure to initialize
 * @param dash_msg_type Type of mqtt msg
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_lte_init(dashio_connection_t *conn, dashio_dash_msg_type dash_msg_type);

/**
 * @brief Initialize a connection structure for the Dash server, over whichever transport is enabled
 * @param conn Pointer to connection structure to initialize
 * @param dash_msg_type Type of mqtt msg
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_dash_server_init(dashio_connection_t *conn, dashio_dash_msg_type dash_msg_type);

/* The Dash server transport that's enabled, DASHIO_MQTT_CONN or DASHIO_LTE_CONN */
dashio_connection_type dashio_server_transport(void);

/**
 * @brief Initialize a serial connection structure
 * @param conn Pointer to connection structure to initialize
 * @param port Serial port number
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_serial_init(dashio_connection_t *conn, uint8_t port);

/**
 * @brief Initialize an "all connections" structure
 * @param conn Pointer to connection structure to initialize
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_all_init(dashio_connection_t *conn);

/* Connection type checker functions */

/**
 * @brief Check if connection is TCP type
 * @param conn Pointer to connection structure
 * @return true if TCP connection, false otherwise
 */
bool dashio_conn_is_tcp(const dashio_connection_t *conn);

/**
 * @brief Check if connection is BLE type
 * @param conn Pointer to connection structure
 * @return true if BLE connection, false otherwise
 */
bool dashio_conn_is_ble(const dashio_connection_t *conn);

/**
 * @brief Check if connection is MQTT type
 * @param conn Pointer to connection structure
 * @return true if MQTT connection, false otherwise
 */
bool dashio_conn_is_mqtt(const dashio_connection_t *conn);

/**
 * @brief Check if connection is the Dash server, over WiFi MQTT or LTE
 * @param conn Pointer to connection structure
 * @return true if a Dash server connection, false otherwise
 */
bool dashio_conn_is_dash_server(const dashio_connection_t *conn);

/* The longest message the connection takes in one go (an LTE modem's publish limit), or 0 for
 * no limit below the library's own */
size_t dashio_conn_max_message_len(const dashio_connection_t *conn);

/**
 * @brief Check if connection is serial type
 * @param conn Pointer to connection structure
 * @return true if serial connection, false otherwise
 */
bool dashio_conn_is_serial(const dashio_connection_t *conn);

/**
 * @brief Check if connection is "all connections" type
 * @param conn Pointer to connection structure
 * @return true if all connection, false otherwise
 */
bool dashio_conn_is_all(const dashio_connection_t *conn);

/* Connection ID getter functions with error handling */

/**
 * @brief Get TCP socket file descriptor
 * @param conn Pointer to connection structure
 * @param socket_fd Pointer to store the socket FD
 * @return DASHIO_OK on success, negative error code on failure
 */
int dashio_conn_get_tcp_fd(const dashio_connection_t *conn, int *socket_fd);

/**
 * @brief Get BLE connection handle
 * @param conn Pointer to connection structure
 * @param handle Pointer to store the BLE handle
 * @return DASHIO_OK on success, negative error code on failure
 */
int dashio_conn_get_ble_handle(const dashio_connection_t *conn, uint16_t *handle);

/**
 * @brief Get MQTT client ID
 * @param conn Pointer to connection structure
 * @param client_id Pointer to store the client ID
 * @return DASHIO_OK on success, negative error code on failure
 */
int dashio_conn_get_mqtt_id(const dashio_connection_t *conn, uint32_t *client_id);

/**
 * @brief Get serial port number
 * @param conn Pointer to connection structure
 * @param port Pointer to store the port number
 * @return DASHIO_OK on success, negative error code on failure
 */
int dashio_conn_get_serial_port(const dashio_connection_t *conn, uint8_t *port);

/**
 * @brief Get generic connection ID
 * @param conn Pointer to connection structure
 * @param generic_id Pointer to store the generic ID
 * @return DASHIO_OK on success, negative error code on failure
 */
int dashio_conn_get_generic_id(const dashio_connection_t *conn, uint32_t *generic_id);

/**
 * @brief Get connection type as string (for logging/debugging)
 * @param conn_type Connection type enum value
 * @return String representation of connection type
 */
const char *dashio_conn_type_to_str(dashio_connection_type conn_type);

int dashio_message_system_init(void);

int get_config_info_from_settings(uint8_t config_id, config_info_t *info);

int get_config_from_settings(uint32_t config_id, uint16_t chunk_number, char *buffer);

int config_settings_init(void);
/*
 * For the library's settings handlers: read a stored value of exactly `size` bytes (another size
 * is ignored), or a string of up to size - 1 bytes, NUL-terminated.
 */
int dashio_settings_read_value(size_t len, settings_read_cb read_cb, void *cb_arg, void *value,
			       size_t size);
int dashio_settings_read_string(size_t len, settings_read_cb read_cb, void *cb_arg, char *value,
				size_t size);
int dashio_save_username(const char *new_addr, const size_t new_addr_len);
ssize_t dashio_load_username(char *addr, size_t addr_len);
int dashio_save_password(const char *new_addr, const size_t new_addr_len);
ssize_t dashio_load_password(char *addr, size_t addr_len);
int dashio_save_device_name(const char *new_name, const size_t new_name_len);
ssize_t dashio_load_device_name(char *name, size_t name_len);
int dashio_save_device_type(const char *new_device_type, const size_t new_device_type_len);
ssize_t dashio_load_device_type(char *device_type, size_t device_type_len);

/* Provisioning settings from the Dash app (dashio_prov.c) */
void dashio_prov_load(void);

/* The board's ble-sw button (dashio_button.c): before BLE starts, BLE Button Enable keeps it off */
#if IS_ENABLED(CONFIG_DASHIO_BUTTON)
void dashio_button_init(void);
#else
static inline void dashio_button_init(void)
{
}
#endif

/**
 * Parse an ISO 8601 UTC timestamp string into a time_t value
 * Format: "YYYY-MM-DDTHH:MM:SSZ"
 *
 * @param iso_str The ISO 8601 formatted string
 * @return time_t value representing seconds since Unix epoch, or -1 on error
 *
 * Note sscanf free version as sscanf crashes the nrf5340
 */
time_t parse_iso8601_utc(const char *iso_str);
void safe_reset();

/**
 * @brief Get the string representation of a color enum value
 *
 * @param color The color enum value
 * @return const char* String containing the numeric value of the color
 */
const char *dashio_color_to_str(dashio_color_t color);

int sanitize_string(char *dest, const char *src, size_t max_len);
uint64_t hex_string_to_uint64(char *hex_str);

// Conditional function definitions
#ifdef CONFIG_DASHIO_APP_SET_WIFI
int dashio_store_wifi_credentials(const char *ssid, const char *password);
int dashio_load_wifi_credentials(char *ssid_buf, size_t ssid_size, char *pwd_buf, size_t pwd_size);
bool dashio_wifi_credentials_stored(void);
#endif

#ifdef CONFIG_DASHIO_APP_SET_DASH_LOGIN
int dashio_store_dash_credentials(const char *username, const char *password);
int dashio_load_dash_credentials(char *user_buf, size_t user_size, char *pwd_buf, size_t pwd_size);
int dashio_load_dash_username(char *user_buf, size_t user_size);
/* Erase the stored Dash password, keeping the username: a certificate login has worked */
int dashio_erase_dash_password(void);
#endif

#ifdef CONFIG_DASHIO_DASH_SERVER
void dashio_send_mqtt_on_connect_message(dashio_connection_t *dashio_to_connection);
#endif

#ifdef CONFIG_DASHIO_APP_SET_DASH_LOGIN
int dashio_set_dash_login(const dashio_connection_t *dashio_to_connection, const char *username,
			  const char *password);
#endif

int dashio_send_data_cfg_get_msg(const dashio_connection_t *dashio_to_connection, const char *json, const char *data);

/* As dashio_send_data_msg(), with data_len bytes of data (not a string) */
int dashio_send_data_msg_n(const dashio_connection_t *dashio_to_connection, const char *data_type,
			   const char *message_type, const char *json, const char *data,
			   size_t data_len);

/* \t<id>\tDATA\t<data_type>\t<message_type>\t<json>[\t<data>]\n, in a buffer of its size */
int dashio_send_data_msg(const dashio_connection_t *dashio_to_connection, const char *data_type,
			 const char *message_type, const char *json, const char *data);

/* A copy of a control's current state message into buf: its length, or -ENOENT */
int dashio_state_read(dashio_controls_t control_type, const char *control_id, char *buf,
		      size_t size);

#if IS_ENABLED(CONFIG_DASHIO_TASKS)
/* Tasks (src/tasks/dashio_tasks.c) */
void dashio_tasks_init(void);
/* The tx manager sent a control's state (its slot's key): run its task, if it has one */
void dashio_task_state_sent(uint64_t key, const char *message, size_t len);
/* A message for a control from the app, after its handler: run its task, if it has one */
void dashio_task_app_message(const dashio_rx_msg_t *msg);
void dashio_task_data_message(const dashio_rx_msg_t *msg);
#endif

#ifdef CONFIG_DASHIO_DATA_OTA

int dashio_send_ota_status_percent(const dashio_connection_t *dashio_to_connection, float percent);
int dashio_send_ota_status_msg(const dashio_connection_t *dashio_to_connection, const char *msg);
int dashio_send_ota_error(const dashio_connection_t *dashio_to_connection,
			  dashio_data_error_code_t ddm_err);
int dashio_send_ota_svr_upd(const dashio_connection_t *dashio_to_connection, const char *json);
int dashio_send_ota_svr_info(const dashio_connection_t *dashio_to_connection, const char *json);
int dashio_send_ota_request(const dashio_connection_t *dashio_to_connection, const char *json);
int dashio_send_ota_update(const dashio_connection_t *dashio_to_connection, const char *json);

#endif

void set_data_transfer_state(dashio_data_transfer_state_t state);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_UTILS_H */
