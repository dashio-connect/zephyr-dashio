/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <string.h>
#include <dashio_internals.h>
#include <zephyr/zbus/zbus.h>

LOG_MODULE_REGISTER(dashio_tx_msg_manager, CONFIG_DASHIO_LOG_LEVEL);
/* Configuration */
#if !IS_ENABLED(CONFIG_DASHIO_BLE) && !IS_ENABLED(CONFIG_DASHIO_TCP) &&                            \
	!IS_ENABLED(CONFIG_DASHIO_MQTT)
#error "At least one DashIO transport (BLE, TCP, or MQTT) must be enabled"
#endif

#ifndef CONFIG_DASHIO_MAX_NUMBER_CONTROLS
#define CONFIG_DASHIO_MAX_NUMBER_CONTROLS 30
#endif

#ifndef CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH
#define CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH 1024
#endif
#define DASHIO_MSG_SIZE_DATA CONFIG_DASHIO_TX_CHUNK_SIZE + 256
#define DASHIO_MSG_SIZE_SMALL 100 // Most common

#define DASHIO_SMALL_POOL_SIZE 22
#define DASHIO_LONG_POOL_SIZE  11
#define DASHIO_DATA_POOL_SIZE  1

/* Messages in the first slots of message_pool, for messages that aren't a control's state */
#define DASH_SMALL_MSG 0
#define DASH_LARGE_MSG 1
#define DASH_DATA_MSG 2
#define DASHIO_SYSTEM_MSG_COUNT 3

#define DASHIO_TX_TIMEOUT K_MSEC(500)

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_NAME)
#define USE_DASH_REPLY
#endif
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_CLOCK)
#define USE_DASH_REPLY
#endif
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_WIFI)
#define USE_DASH_REPLY
#endif
#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
#define USE_DASH_REPLY
#endif

// First config file
#ifdef CONFIG_DASHIO_CFG_FILE_COLUMN_1
bool has_cfg_1 = true;
#if __has_include("config_1.c64")
const unsigned char config_1[] =
#include "config_1.c64"
	""; // Append newline
#else
#pragma message("Warning: config_1.c64 not found")
const unsigned char config_1[] = "";
#endif
#else
const unsigned char config_1[] = "";
bool has_cfg_1 = false;
#endif

// Second config file
#ifdef CONFIG_DASHIO_CFG_FILE_COLUMN_2
bool has_cfg_2 = true;
#if __has_include("config_2.c64")
const unsigned char config_2[] =
#include "config_2.c64"
	""; // Append newline
#else
#pragma message("Warning: Config file 2 not found")
const unsigned char config_2[] = "";
#endif
#else
const unsigned char config_2[] = "";
bool has_cfg_2 = false;
#endif

// Third config file
#ifdef CONFIG_DASHIO_CFG_FILE_COLUMN_3
bool has_cfg_3 = true;
#if __has_include("config_3.c64")
const unsigned char config_3[] =
#include "config_3.c64"
	""; // Append newline
#else
#pragma message("Warning: Config file 3 not found")
const unsigned char config_3[] = "";
#endif
#else
const unsigned char config_3[] = "";
bool has_cfg_3 = false;
#endif

#if IS_ENABLED(CONFIG_DASHIO_TABLE)
extern dashio_table_registry_t dashio_tables;
void dashio_send_table_status(void);
#endif

#if IS_ENABLED(CONFIG_DASHIO_CHART)
extern dashio_chart_registry_t dashio_charts;
void dashio_send_chart_status(void);
#endif

extern dashio_device_t dashio_device; // Declaration from dashio_connection_manager

// Message structure pool (fixed size)
static uint16_t status_count = 0;
static uint16_t total_allocated_message_count = 0;

/* Message Array and management: the system messages, then one slot per control holding its state */
static dashio_tx_message_t message_pool[DASHIO_SYSTEM_MSG_COUNT + CONFIG_DASHIO_MAX_NUMBER_CONTROLS];
static dashio_tx_message_t
	*status_messages[CONFIG_DASHIO_MAX_NUMBER_CONTROLS]; // Pointers to status messages

// Tiered message buffer pools
K_MEM_SLAB_DEFINE(small_msg_pool, DASHIO_MSG_SIZE_SMALL, DASHIO_SMALL_POOL_SIZE, 4);
K_MEM_SLAB_DEFINE(long_msg_pool, CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, DASHIO_LONG_POOL_SIZE, 4);
K_MEM_SLAB_DEFINE(data_msg_pool, DASHIO_MSG_SIZE_DATA, DASHIO_DATA_POOL_SIZE, 4);

// Pool configuration
static const struct {
	struct k_mem_slab *slab;
	size_t size;
	const char *name;
} msg_pools[MSG_POOL_COUNT] = {
	[MSG_POOL_SMALL] = {&small_msg_pool, DASHIO_MSG_SIZE_SMALL, "small"},
	[MSG_POOL_LONG] = {&long_msg_pool, CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, "long"},
	[MSG_POOL_DATA] = {&data_msg_pool, DASHIO_MSG_SIZE_DATA, "data"}
};

static struct k_mutex pool_lock;
// static uint32_t next_message_id = 1;

/* Connection status tracking */
static atomic_t connection_busy_mask = ATOMIC_INIT(0);

/* Conditionally add each observer */
#if IS_ENABLED(CONFIG_DASHIO_BLE)
#define DASHIO_OBSERVERS_BLE ble_outbound_sub,
#else
#define DASHIO_OBSERVERS_BLE
#endif

#if IS_ENABLED(CONFIG_DASHIO_TCP)
#define DASHIO_OBSERVERS_TCP tcp_outbound_sub,
#else
#define DASHIO_OBSERVERS_TCP
#endif

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
#define DASHIO_OBSERVERS_MQTT mqtt_outbound_sub,
#else
#define DASHIO_OBSERVERS_MQTT
#endif

#if IS_ENABLED(CONFIG_DASHIO_SERIAL)
#define DASHIO_OBSERVERS_SERIAL serial_outbound_sub,
#else
#define DASHIO_OBSERVERS_SERIAL
#endif

#if IS_ENABLED(CONFIG_DASHIO_QUEUE)
#define DASHIO_OBSERVERS_QUEUE queue_outbound_sub,
#else
#define DASHIO_OBSERVERS_QUEUE
#endif

/* Combine all enabled observers - remove the trailing comma with a dummy entry */
#define DASHIO_ALL_OBSERVERS                                                                       \
	DASHIO_OBSERVERS_BLE                                                                       \
	DASHIO_OBSERVERS_TCP                                                                       \
	DASHIO_OBSERVERS_MQTT                                                                      \
	DASHIO_OBSERVERS_SERIAL                                                                    \
	DASHIO_OBSERVERS_QUEUE

/* Helper macro to clean up trailing commas */
#define REMOVE_TRAILING_COMMA(...) __VA_ARGS__

#define DASHIO_CLEAN_OBSERVERS                                                                     \
	REMOVE_TRAILING_COMMA(DASHIO_OBSERVERS_BLE DASHIO_OBSERVERS_TCP DASHIO_OBSERVERS_MQTT      \
				      DASHIO_OBSERVERS_SERIAL DASHIO_OBSERVERS_QUEUE)

/* zbus channel for outbound messages with conditional observers */
ZBUS_CHAN_DEFINE(dashio_outbound_chan, dashio_tx_message_t *, NULL, NULL,
		 ZBUS_OBSERVERS(DASHIO_CLEAN_OBSERVERS), ZBUS_MSG_INIT(0));

// Determine which pool tier to use based on message length
static msg_pool_tier_t get_pool_tier(size_t length)
{
	if (length <= DASHIO_MSG_SIZE_SMALL) {
		return MSG_POOL_SMALL;
	}
	if (length <= CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH) {
		return MSG_POOL_LONG;
	}
	if (length <= DASHIO_MSG_SIZE_DATA) {
		return MSG_POOL_DATA;
	}
	return MSG_POOL_COUNT; // Invalid
}

// Allocate message buffer from appropriate tier
static char *alloc_message_buffer(size_t length, msg_pool_tier_t *tier)
{
	*tier = get_pool_tier(length);
	if (*tier >= MSG_POOL_COUNT) {
		return NULL;
	}

	char *buffer;
	if (k_mem_slab_alloc(msg_pools[*tier].slab, (void **)&buffer, K_NO_WAIT) == 0) {
		return buffer;
	}

	// Try next larger tier if current is full
	for (int t = *tier + 1; t < MSG_POOL_COUNT; t++) {
		if (k_mem_slab_alloc(msg_pools[t].slab, (void **)&buffer, K_NO_WAIT) == 0) {
			*tier = t;
			return buffer;
		}
	}
	return NULL;
}

// Free message buffer back to appropriate tier
static void free_message_buffer(char *buffer, msg_pool_tier_t tier)
{
	if (tier < MSG_POOL_COUNT && buffer) {
		k_mem_slab_free(msg_pools[tier].slab, buffer);
	}
}

// Size of a message's buffer, which can be from a larger tier than was asked for
static size_t msg_capacity(const dashio_tx_message_t *msg)
{
	return msg_pools[msg->message_pool].size;
}

/* Initialize the message system */
int dashio_message_system_init(void)
{
	static const msg_pool_tier_t system_msg_tiers[DASHIO_SYSTEM_MSG_COUNT] = {
		[DASH_SMALL_MSG] = MSG_POOL_SMALL, // WHO, CONNECT etc
		[DASH_LARGE_MSG] = MSG_POOL_LONG,  // configs and other dashio large internal messages.
		[DASH_DATA_MSG] = MSG_POOL_DATA,   // data messages.
	};

	k_mutex_init(&pool_lock);
	LOG_INF("dashio_init: starting");

	/* load the configs*/
	if (has_cfg_1) {
		save_config1_if_changed(config_1);
	}
	if (has_cfg_2) {
		save_config2_if_changed(config_2);
	}
	if (has_cfg_3) {
		save_config3_if_changed(config_3);
	}

	for (int i = 0; i < DASHIO_SYSTEM_MSG_COUNT; i++) {
		message_pool[i].message = alloc_message_buffer(msg_pools[system_msg_tiers[i]].size,
							       &message_pool[i].message_pool);
		if (message_pool[i].message == NULL) {
			LOG_ERR("No buffer for system message %d", i);
			return -ENOMEM;
		}
	}
	total_allocated_message_count = DASHIO_SYSTEM_MSG_COUNT;
	return 0;
}

/* Wait for all connections to be free*/
int wait_for_all_connections_free(k_timeout_t timeout)
{
	uint32_t busy_connections;
	int64_t end_time = k_uptime_get() + k_ticks_to_ms_floor32(timeout.ticks);

	do {
		busy_connections = atomic_get(&connection_busy_mask);
		if (busy_connections == 0) {
			return 0; /* All connections are free */
		}

		k_sleep(K_MSEC(1)); /* Small delay to avoid busy waiting */

	} while (K_TIMEOUT_EQ(timeout, K_FOREVER) || k_uptime_get() < end_time);
	LOG_INF("all: %d", busy_connections);
	connection_busy_mask = ATOMIC_INIT(0);
	return 0;
}


/* Wait for connections to be free */
int wait_for_connections_free(uint32_t target_mask, k_timeout_t timeout)
{
    bool wait_forever = K_TIMEOUT_EQ(timeout, K_FOREVER);
    int64_t end_time = wait_forever ? 0 : (k_uptime_get() + k_ticks_to_ms_floor32(timeout.ticks));

    do {
        uint32_t busy_connections = atomic_get(&connection_busy_mask) & target_mask;
        if (busy_connections == 0) {
            return 0; /* All target connections are free */
        }

        k_sleep(K_MSEC(1)); /* Small delay to avoid busy waiting */

    } while (wait_forever || k_uptime_get() < end_time);

    uint32_t busy_connections = atomic_get(&connection_busy_mask) & target_mask;
    LOG_INF("Timed out waiting for connections. Still busy: 0x%08x", busy_connections);

    // Don't reset the mask here - other operations might still be using it!
    connection_busy_mask = ATOMIC_INIT(0);

    return 0;
}

/* Mark connections as busy */
static void mark_connections_busy(uint32_t target_mask)
{
	atomic_or(&connection_busy_mask, target_mask);
}

/* Mark connections as free */
void dashio_mark_connections_free(uint32_t target_mask)
{
	atomic_and(&connection_busy_mask, ~target_mask);
}

/* Core send function */
int send_message_internal(dashio_tx_message_t *tx_msg)
{
	/* Publish to zbus */
	int err = zbus_chan_pub(&dashio_outbound_chan, &tx_msg, K_MSEC(10));
	if (err) {
		LOG_ERR("send message zbus err: %d", err);
		dashio_mark_connections_free(tx_msg->target_mask);
		return err;
	}
	return 0;
}

/* Signal that a connection has completed sending */
void dashio_send_complete(uint32_t conn_mask)
{
	/* Mark this connection type as free */
	atomic_and(&connection_busy_mask, ~conn_mask);
}

/* Address a message to dashio_to_connection, or to all connections when it's NULL */
static void tx_address(dashio_tx_message_t *msg, const dashio_connection_t *dashio_to_connection)
{
	if (dashio_to_connection == NULL) {
		msg->target_mask = DASHIO_ALL_CONN_BIT;
		dashio_conn_all_init(&msg->dashio_to_connection);
	} else {
		msg->target_mask = BIT(dashio_to_connection->connection);
		dashio_conn_copy(dashio_to_connection, &msg->dashio_to_connection);
	}
}

/*
 * Wait until no connection is sending, as a message buffer may be in use by any of them, then get a
 * system message addressed to dashio_to_connection, or to all connections when it's NULL.
 */
static int tx_begin(uint8_t pool_index, const dashio_connection_t *dashio_to_connection,
		    k_timeout_t timeout, dashio_tx_message_t **msg)
{
	int err = wait_for_all_connections_free(timeout);
	if (err) {
		return err;
	}
	*msg = &message_pool[pool_index];
	tx_address(*msg, dashio_to_connection);
	return 0;
}

/* Set a message's length from its formatter's result, which is negative on error */
static int msg_set_length(dashio_tx_message_t *msg, int len)
{
	if (len < 0) {
		LOG_ERR("Message format err: %d", len);
		msg->message_length = 0;
		return len;
	}
	msg->message_length = len;
	return 0;
}

/* Send a message, given its formatter's result */
static int tx_send(dashio_tx_message_t *msg, int len)
{
	int err = msg_set_length(msg, len);
	if (err) {
		return err;
	}
	mark_connections_busy(msg->target_mask);
	return send_message_internal(msg);
}

static dashio_tx_message_t *find_msg_slot(uint64_t id_hash)
{
	for (int i = DASHIO_SYSTEM_MSG_COUNT; i < total_allocated_message_count; i++) {
		if (message_pool[i].control_type_id_hash == id_hash) {
			return &message_pool[i];
		}
	}
	return NULL;
}

/*
 * Get the slot holding a control's state, with room for a message from the tier. A new slot is
 * created, and added to the status messages, the first time a control is used.
 */
static int state_slot_get(dashio_controls_t control_type, const char *control_id,
			  msg_pool_tier_t tier, dashio_tx_message_t **slot)
{
	uint64_t id_hash =
		make_combined_key(control_type, fnv1a_hash(control_id, strlen(control_id)));
	int err = 0;

	k_mutex_lock(&pool_lock, K_FOREVER);
	dashio_tx_message_t *msg = find_msg_slot(id_hash);
	if (msg != NULL) {
		if (msg_capacity(msg) < msg_pools[tier].size) {
			// A longer message than the slot was made for, e.g. a selector's list after
			// its position.
			msg_pool_tier_t new_tier;
			char *buffer = alloc_message_buffer(msg_pools[tier].size, &new_tier);
			if (buffer == NULL) {
				err = -ENOMEM;
				goto unlock;
			}
			free_message_buffer(msg->message, msg->message_pool);
			msg->message = buffer;
			msg->message_pool = new_tier;
			msg->message_length = 0;
		}
	} else {
		if (total_allocated_message_count >= ARRAY_SIZE(message_pool)) {
			err = -ENOMEM;
			goto unlock;
		}
		msg = &message_pool[total_allocated_message_count];
		msg->message = alloc_message_buffer(msg_pools[tier].size, &msg->message_pool);
		if (msg->message == NULL) {
			err = -ENOMEM;
			goto unlock;
		}
		msg->control_type_id_hash = id_hash;
		msg->message_length = 0;
		tx_address(msg, NULL);
		total_allocated_message_count++;
		status_messages[status_count++] = msg;
	}
	*slot = msg;
unlock:
	k_mutex_unlock(&pool_lock);
	return err;
}

/* Get a control's state slot, as state_slot_get(), ready to send its new state to all connections */
static int state_slot_begin_send(dashio_controls_t control_type, const char *control_id,
				 msg_pool_tier_t tier, dashio_tx_message_t **slot)
{
	int err = wait_for_all_connections_free(DASHIO_TX_TIMEOUT);
	if (err) {
		return err;
	}
	err = state_slot_get(control_type, control_id, tier, slot);
	if (err) {
		return err;
	}
	tx_address(*slot, NULL);
	return 0;
}

void dashio_send_who(const dashio_connection_t *dashio_to_connection)
{
	if (dashio_to_connection == NULL) {
		return;
	}
	dashio_tx_message_t *msg;
	if (tx_begin(DASH_SMALL_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg)) {
		return;
	}
	tx_send(msg, make_who_msg(dashio_device.device_type, dashio_device.device_name,
				  dashio_device.config_revision_str, msg->message,
				  msg_capacity(msg)));
}

void dashio_send_connect(const dashio_connection_t *dashio_to_connection)
{
	if (dashio_to_connection == NULL) {
		return;
	}
	dashio_tx_message_t *msg;
	if (tx_begin(DASH_SMALL_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg)) {
		return;
	}
	tx_send(msg, make_connect_msg(msg->message, msg_capacity(msg)));
}

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
void dashio_send_mqtt_on_connect_message(dashio_connection_t *dashio_to_connection)
{
	if (dashio_to_connection == NULL) {
		return;
	}
	dashio_tx_message_t *msg;
	if (tx_begin(DASH_SMALL_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg)) {
		return;
	}
	msg->target_mask = DASHIO_MQTT_CONN_BIT;
	msg->dashio_to_connection.connection_id.dash_msg_type = DASHIO_MQTT_MSG_ANNOUNCE;
	tx_send(msg, make_who_msg(dashio_device.device_type, dashio_device.device_name,
				  dashio_device.config_revision_str, msg->message,
				  msg_capacity(msg)));
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_NAME)
void dashio_set_device_name(const char *device_name)
{
	LOG_INF("Changing name to %s", device_name);
	int err = dashio_save_device_name(device_name, strlen(device_name));
	if (err) {
		return;
	}
	dashio_tx_message_t *msg;
	if (tx_begin(DASH_SMALL_MSG, NULL, DASHIO_TX_TIMEOUT, &msg)) {
		return;
	}
	tx_send(msg, make_name_msg(device_name, msg->message, msg_capacity(msg)));
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_WIFI)
int dashio_set_wifi(const dashio_connection_t *dashio_to_connection, const char *wifi_ssid,
		    const char *wifi_password)
{
	LOG_INF("Setting Wifi");
	int err = dashio_store_wifi_credentials(wifi_ssid, wifi_password);
	if (err) {
		LOG_ERR("Wifi store failed: %d", err);
		return err;
	}
	dashio_tx_message_t *msg;
	err = tx_begin(DASH_SMALL_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	tx_send(msg, make_wifi_msg(msg->message, msg_capacity(msg)));
	return 0;
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
void dashio_set_dash_login(const dashio_connection_t *dashio_to_connection, const char *username,
			   const char *password)
{
	LOG_INF("Setting Dash Login");
	int err = dashio_store_dash_credentials(username, password);
	if (err) {
		LOG_ERR("Dass login store failed: %d", err);
		return;
	}
	dashio_tx_message_t *msg;
	if (tx_begin(DASH_SMALL_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg)) {
		return;
	}
	tx_send(msg, make_dashio_msg(msg->message, msg_capacity(msg)));
}
#endif

void dashio_send_status(const dashio_connection_t *dashio_to_connection)
{
	for (int i = 0; i < status_count; i++) {
		dashio_tx_message_t *msg = status_messages[i];
		if (msg->message_length == 0) {
			continue; // Never set, or its last update failed to format.
		}
		int err = wait_for_all_connections_free(DASHIO_TX_TIMEOUT);
		if (err) {
			return;
		}
		tx_address(msg, dashio_to_connection);
		tx_send(msg, msg->message_length);
	}
#if IS_ENABLED(CONFIG_DASHIO_TABLE)
	dashio_send_table_status();
#endif

#if IS_ENABLED(CONFIG_DASHIO_CHART)
	dashio_send_chart_status();
#endif
}

void dashio_send_config_du(const dashio_connection_t *dashio_to_connection, const char *app_id)
{
	if (dashio_to_connection == NULL) {
		return;
	}
	dashio_tx_message_t *msg;
	if (tx_begin(DASH_SMALL_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg)) {
		LOG_ERR("send message wait for connection timeout");
		return;
	}
	tx_send(msg, make_cfg_du_msg(app_id, msg->message, msg_capacity(msg)));
}

uint8_t dashio_map_screen_number(uint8_t config_number)
{
	switch (config_number) {
	case 1:
		if (has_cfg_1) {
			return 1;
		} else if (has_cfg_2) {
			return 2;
		} else if (has_cfg_3) {
			return 3;
		}
		break;
	case 2:
		if (has_cfg_2) {
			return 2;
		} else if (has_cfg_1) {
			return 1;
		} else if (has_cfg_3) {
			return 3;
		}
		break;
	case 3:
		if (has_cfg_3) {
			return 3;
		} else if (has_cfg_2) {
			return 2;
		} else if (has_cfg_1) {
			return 1;
		}
		break;
	default:
		break;
	}
	return 0;
}

/*
 * Control state messages. Each control's dashio_init_ function sets its state, which is sent in reply
 * to STATUS, and its dashio_send_ function sets its state and sends it to all connections.
 */

int dashio_init_button(const char *control_id, dashio_button_state btn_state)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_button_state(control_id, btn_state, s->message,
						   msg_capacity(s)));
}

int dashio_send_button(const char *control_id, dashio_button_state btn_state)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_button_state(control_id, btn_state, s->message, msg_capacity(s)));
}

int dashio_init_button_icon(const char *control_id, dashio_button_state btn_state, dashio_icon icon)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_button_state_icon(control_id, btn_state, icon, s->message,
							msg_capacity(s)));
}

int dashio_send_button_icon(const char *control_id, dashio_button_state btn_state, dashio_icon icon)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_button_state_icon(control_id, btn_state, icon, s->message,
						 msg_capacity(s)));
}

int dashio_init_button_icon_text(const char *control_id, dashio_button_state btn_state,
				 dashio_icon icon, const char *text)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_button_state_icon_text(control_id, btn_state, icon, text,
							     s->message, msg_capacity(s)));
}

int dashio_send_button_icon_text(const char *control_id, dashio_button_state btn_state,
				 dashio_icon icon, const char *text)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_button_state_icon_text(control_id, btn_state, icon, text,
						      s->message, msg_capacity(s)));
}

int dashio_init_color_picker(const char *control_id, uint8_t red, uint8_t green, uint8_t blue)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_COLOR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_color_picker_rgb(control_id, red, green, blue, s->message,
						       msg_capacity(s)));
}

int dashio_send_color_picker(const char *control_id, uint8_t red, uint8_t green, uint8_t blue)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_COLOR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_color_picker_rgb(control_id, red, green, blue, s->message,
						msg_capacity(s)));
}

int dashio_init_dial_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_dial_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_send_dial_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_dial_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_init_dial(const char *control_id, float dial_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_dial_msg(control_id, dial_value, s->message, msg_capacity(s)));
}

int dashio_send_dial(const char *control_id, float dial_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_dial_msg(control_id, dial_value, s->message, msg_capacity(s)));
}

int dashio_init_direction(const char *control_id, float direction_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_DIRECTION, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_direction_msg(control_id, direction_value, s->message,
						    msg_capacity(s)));
}

int dashio_send_direction(const char *control_id, float direction_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_DIRECTION, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_direction_msg(control_id, direction_value, s->message,
					     msg_capacity(s)));
}

int dashio_init_direction_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_DIRECTION, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_direction_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_send_direction_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_DIRECTION, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_direction_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_init_knob(const char *control_id, float knob_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_knob_msg(control_id, knob_value, s->message, msg_capacity(s)));
}

int dashio_send_knob(const char *control_id, float knob_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_KNOB, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_knob_msg(control_id, knob_value, s->message, msg_capacity(s)));
}

int dashio_init_knob_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_knob_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_send_knob_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_KNOB, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_knob_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_init_knob_dial(const char *control_id, float knob_dial_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_knob_dial_msg(control_id, knob_dial_value, s->message,
						    msg_capacity(s)));
}

int dashio_send_knob_dial(const char *control_id, float knob_dial_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_KNOB_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_knob_dial_msg(control_id, knob_dial_value, s->message,
					     msg_capacity(s)));
}

int dashio_init_knob_dial_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_knob_dial_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_send_knob_dial_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_KNOB_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_knob_dial_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_init_selector(const char *control_id, uint8_t position, const char **selection_list,
			 size_t list_size)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_SELECTOR, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_selector_list_msg(control_id, position, selection_list,
							list_size, s->message, msg_capacity(s)));
}

int dashio_send_selector(const char *control_id, uint8_t position, const char **selection_list,
			 size_t list_size)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_SELECTOR, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_selector_list_msg(control_id, position, selection_list, list_size,
						 s->message, msg_capacity(s)));
}

int dashio_init_selector_position(const char *control_id, uint8_t position)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_SELECTOR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_selector_position_msg(control_id, position, s->message,
							    msg_capacity(s)));
}

int dashio_send_selector_position(const char *control_id, uint8_t position)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_SELECTOR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_selector_position_msg(control_id, position, s->message,
						     msg_capacity(s)));
}

int dashio_init_slider(const char *control_id, float slider_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_SLIDER, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_slider_msg(control_id, slider_value, s->message,
						 msg_capacity(s)));
}

int dashio_send_slider(const char *control_id, float slider_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_SLIDER, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_slider_msg(control_id, slider_value, s->message, msg_capacity(s)));
}

int dashio_init_slider_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_SLIDER, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_slider_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_send_slider_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_SLIDER, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_slider_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_init_single_bar(const char *control_id, float bar_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_single_bar_msg(control_id, bar_value, s->message,
						     msg_capacity(s)));
}

int dashio_send_single_bar(const char *control_id, float bar_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_single_bar_msg(control_id, bar_value, s->message, msg_capacity(s)));
}

int dashio_init_single_bar_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_single_bar_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_send_single_bar_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_single_bar_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_init_double_bar(const char *control_id, float bar1_value, float bar2_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_double_bar_msg(control_id, bar1_value, bar2_value,
						     s->message, msg_capacity(s)));
}

int dashio_send_double_bar(const char *control_id, float bar1_value, float bar2_value)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_double_bar_msg(control_id, bar1_value, bar2_value, s->message,
					      msg_capacity(s)));
}

int dashio_init_double_bar_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_double_bar_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_send_double_bar_na(const char *control_id)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_double_bar_msg_na(control_id, s->message, msg_capacity(s)));
}

int dashio_init_text_box(const char *control_id, char *textbox_text, dashio_color_t text_color)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_TEXT, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_text_box_msg(control_id, textbox_text, text_color,
						   s->message, msg_capacity(s)));
}

int dashio_send_text_box(const char *control_id, char *textbox_text, dashio_color_t text_color)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_TEXT, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return tx_send(s, make_text_box_msg(control_id, textbox_text, text_color, s->message,
					    msg_capacity(s)));
}

int dashio_init_text_box_caption(const char *control_id, char *textbox_caption,
				 dashio_color_t text_color)
{
	dashio_tx_message_t *s;
	int err = state_slot_get(DASHIO_CONTROL_TEXT_CAPTION, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return msg_set_length(s, make_text_box_caption_msg(control_id, textbox_caption,
							   text_color, s->message,
							   msg_capacity(s)));
}

int dashio_send_text_box_caption(const char *control_id, char *textbox_caption,
				 dashio_color_t text_color)
{
	dashio_tx_message_t *s;
	int err = state_slot_begin_send(DASHIO_CONTROL_TEXT_CAPTION, control_id, MSG_POOL_SMALL,
					&s);
	if (err) {
		return err;
	}
	return tx_send(s, make_text_box_caption_msg(control_id, textbox_caption, text_color,
						    s->message, msg_capacity(s)));
}

int dashio_send_time_graph_bar(const char *control_id, const char *line_id, const char *line_name,
			       dashio_color_t text_color, char axis_side, float value)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, NULL, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_time_graph_bar_send_msg(control_id, line_id, line_name,
							 text_color, axis_side, value,
							 msg->message, msg_capacity(msg)));
}

int dashio_send_time_graph_bool(const char *control_id, const char *line_id, const char *line_name,
				dashio_color_t text_color, char axis_side, bool value)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, NULL, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_time_graph_bool_send_msg(control_id, line_id, line_name,
							  text_color, axis_side, value,
							  msg->message, msg_capacity(msg)));
}

int dashio_send_time_graph_line(const char *control_id, const char *line_id, const char *line_name,
				dashio_color_t text_color, char axis_side, float value)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, NULL, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_time_graph_line_send_msg(control_id, line_id, line_name,
							  text_color, axis_side, value,
							  msg->message, msg_capacity(msg)));
}

int dashio_send_time_graph_delete(const char *control_id, const char *line_id,
				  const char *line_name)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, NULL, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_time_graph_delete_send_msg(control_id, line_id, line_name,
							    msg->message, msg_capacity(msg)));
}

#if IS_ENABLED(CONFIG_DASHIO_MQTT)
int dashio_send_alarm(const char *control_id, const char *header, const char *body)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, NULL, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	dashio_conn_mqtt_init(&msg->dashio_to_connection, DASHIO_MQTT_MSG_ALARM);
	return tx_send(msg, make_alarm_msg(control_id, header, body, msg->message,
					   msg_capacity(msg)));
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_TABLE)
int dashio_send_table_data(dashio_table_control_t *table)
{
	for (uint8_t i = 0; i < table->row_count; i++) {
		dashio_tx_message_t *msg;
		int err = tx_begin(DASH_LARGE_MSG, NULL, DASHIO_TX_TIMEOUT, &msg);
		if (err) {
			return err;
		}
		err = tx_send(msg, make_table_send_row_msg(table, i, msg->message,
							   msg_capacity(msg)));
		if (err != 0) {
			return err;
		}
		k_sleep(K_MSEC(10)); /* Small delay - may not be necessary */
	}
	return 0;
}

void dashio_send_table_status(void)
{
	for (uint8_t i = 0; i < dashio_tables.count; i++) {
		if (dashio_tables.count && dashio_tables.tables[i]->row_count) {
			dashio_send_table_data(dashio_tables.tables[i]);
		}
	}
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_CHART)
int dashio_send_chart_data(dashio_chart_control_t *chart)
{
	for (uint8_t i = 0; i < chart->line_count; i++) {
		dashio_tx_message_t *msg;
		int err = tx_begin(DASH_LARGE_MSG, NULL, DASHIO_TX_TIMEOUT, &msg);
		if (err) {
			return err;
		}
		err = tx_send(msg, make_chart_send_line_msg(chart, i, msg->message,
							    msg_capacity(msg)));
		if (err != 0) {
			return err;
		}
		k_sleep(K_MSEC(10)); /* Small delay - may not be necessary */
	}
	return 0;
}

void dashio_send_chart_status(void)
{
	for (uint8_t i = 0; i < dashio_charts.count; i++) {
		if (dashio_charts.count && dashio_charts.charts[i]->line_count) {
			dashio_send_chart_data(dashio_charts.charts[i]);
		}
	}
}
#endif

int dashio_send_data_cfg_get_msg(const dashio_connection_t *dashio_to_connection, const char *json, const char *data)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_DATA_MSG, dashio_to_connection, K_MSEC(1000), &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_cfg_get_msg(json, data, msg->message, msg_capacity(msg)));
}

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)

int dashio_send_ota_status_percent(const dashio_connection_t *dashio_to_connection, float percent)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_ota_status_percent_msg(percent, msg->message, msg_capacity(msg)));
}

int dashio_send_ota_status_msg(const dashio_connection_t *dashio_to_connection, const char *status)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_ota_status_msg(status, msg->message, msg_capacity(msg)));
}

int dashio_send_ota_error(const dashio_connection_t *dashio_to_connection, dashio_data_error_code_t ddm_err)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_ota_err_msg(ddm_err, msg->message, msg_capacity(msg)));
}

int dashio_send_ota_svr_upd(const dashio_connection_t *dashio_to_connection, const char *json)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_ota_svr_upd_msg(json, msg->message, msg_capacity(msg)));
}

int dashio_send_ota_svr_info(const dashio_connection_t *dashio_to_connection, const char *json)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_ota_svr_info_msg(json, msg->message, msg_capacity(msg)));
}

int dashio_send_ota_request(const dashio_connection_t *dashio_to_connection, const char *json)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_ota_request_msg(json, msg->message, msg_capacity(msg)));
}

int dashio_send_ota_update(const dashio_connection_t *dashio_to_connection, const char *json)
{
	dashio_tx_message_t *msg;
	int err = tx_begin(DASH_LARGE_MSG, dashio_to_connection, DASHIO_TX_TIMEOUT, &msg);
	if (err) {
		return err;
	}
	return tx_send(msg, make_ota_update_msg(json, msg->message, msg_capacity(msg)));
}

#endif
