/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/data/json.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/atomic.h>
#include <string.h>
#include <dashio_internals.h>
#include <zephyr/zbus/zbus.h>
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY_S2)
#include <dashio_ble_keys.h>
#endif

#if IS_ENABLED(CONFIG_DASHIO_CERT)
#include <dashio_cert.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
#include <dashio_installation.h>
#endif

LOG_MODULE_REGISTER(dashio_tx_msg_manager, CONFIG_DASHIO_LOG_LEVEL);
/* Configuration */
#if !IS_ENABLED(CONFIG_DASHIO_BLE) && !IS_ENABLED(CONFIG_DASHIO_TCP) &&                            \
	!IS_ENABLED(CONFIG_DASHIO_DASH_SERVER) && !IS_ENABLED(CONFIG_DASHIO_SERIAL)
#error "At least one DashIO transport (BLE, TCP, MQTT, LTE or serial) must be enabled"
#endif

#ifndef CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH
#define CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH 1024
#endif
#define DASHIO_MSG_SIZE_DATA  (CONFIG_DASHIO_TX_CHUNK_SIZE + 256)
#define DASHIO_MSG_SIZE_SMALL 100 // Most common
/* WHO: the ID, type and name, the layout ID (17), the security level (2), the tabs and newline */
#define DASHIO_MSG_SIZE_WHO                                                                        \
	(DASHIO_MAX_DEVICE_ID_LEN + DASHIO_MAX_DEVICE_TYPE_LEN + DASHIO_MAX_DEVICE_NAME_LEN + 30)

/* The controls placed in Menus and ButtonGroups, and the state buffers the controls need,
 * generated from the application's layouts */
#include "dashio_layout.h"

/* Buffers for the controls' states: Selectors, TextBoxes and AudioVisuals take a long one */
#define DASHIO_SMALL_POOL_SIZE (DASHIO_LAYOUT_SMALL_STATES + CONFIG_DASHIO_EXTRA_STATES)
#define DASHIO_LONG_POOL_SIZE  (DASHIO_LAYOUT_LONG_STATES + CONFIG_DASHIO_EXTRA_LONG_STATES)
#define DASHIO_MSG_SIZE_LONG   ROUND_UP(CONFIG_DASHIO_MAX_STATE_LENGTH, 4)

/* STATUS replies package the controls' states into PKG messages of up to this size */
#define DASHIO_PKG_SIZE CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH

/* How long a sender waits for a free tx buffer */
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
void dashio_send_table_status(const dashio_connection_t *dashio_to_connection);
#endif

#if IS_ENABLED(CONFIG_DASHIO_CHART)
extern dashio_chart_registry_t dashio_charts;
void dashio_send_chart_status(const dashio_connection_t *dashio_to_connection);
#endif

extern dashio_device_t dashio_device; // Declaration from dashio_connection_manager

/*
 * Outbound message buffers, shared by every connection. Message sizes vary from tens of bytes to a
 * data message, so the buffers come from a heap rather than fixed-size blocks.
 */
#ifdef CONFIG_DASHIO_BUFFERS_IN_PSRAM
/* NET_BUF_POOL_VAR_DEFINE(), with the heap the messages come from in PSRAM */
_NET_BUF_ARRAY_DEFINE(dashio_tx_pool, CONFIG_DASHIO_TX_BUF_COUNT, sizeof(struct dashio_tx_meta));
Z_HEAP_DEFINE_IN_SECT(net_buf_mem_pool_dashio_tx_pool, CONFIG_DASHIO_TX_POOL_SIZE,
		      DASHIO_PSRAM_BSS);
static const struct net_buf_data_alloc net_buf_data_alloc_dashio_tx_pool = {
	.cb = &net_buf_var_cb,
	.alloc_data = &net_buf_mem_pool_dashio_tx_pool,
	.max_alloc_size = 0,
};
static STRUCT_SECTION_ITERABLE(net_buf_pool, dashio_tx_pool) = NET_BUF_POOL_INITIALIZER(
	dashio_tx_pool, &net_buf_data_alloc_dashio_tx_pool, _net_buf_dashio_tx_pool,
	CONFIG_DASHIO_TX_BUF_COUNT, sizeof(struct dashio_tx_meta), NULL);
#else
NET_BUF_POOL_VAR_DEFINE(dashio_tx_pool, CONFIG_DASHIO_TX_BUF_COUNT, CONFIG_DASHIO_TX_POOL_SIZE,
			sizeof(struct dashio_tx_meta), NULL);
#endif
BUILD_ASSERT(
	CONFIG_DASHIO_TX_POOL_SIZE > DASHIO_MSG_SIZE_DATA,
	"CONFIG_DASHIO_TX_POOL_SIZE must hold a data message (CONFIG_DASHIO_TX_CHUNK_SIZE + 256)");

/* Outbound messages. Each transport adds a listener with DASHIO_TX_QUEUE_DEFINE. */
ZBUS_CHAN_DEFINE(dashio_outbound_chan, struct net_buf *, NULL, NULL, ZBUS_OBSERVERS_EMPTY,
		 ZBUS_MSG_INIT(0));

/* Control state buffer sizes */
typedef enum {
	MSG_POOL_SMALL,
	MSG_POOL_LONG,
	MSG_POOL_COUNT
} msg_pool_tier_t;

DASHIO_MEM_SLAB_DEFINE_STATIC(small_msg_pool, DASHIO_MSG_SIZE_SMALL, DASHIO_SMALL_POOL_SIZE, 4);
DASHIO_MEM_SLAB_DEFINE_STATIC(long_msg_pool, DASHIO_MSG_SIZE_LONG, DASHIO_LONG_POOL_SIZE, 4);

static const struct {
	struct k_mem_slab *slab;
	size_t size;
} msg_pools[MSG_POOL_COUNT] = {
	[MSG_POOL_SMALL] = {&small_msg_pool, DASHIO_MSG_SIZE_SMALL},
	[MSG_POOL_LONG] = {&long_msg_pool, DASHIO_MSG_SIZE_LONG},
};

/*
 * A control's current state: the message dashio_send_* sends to all connections, kept to reply to
 * STATUS. Slots are only ever added, in the order controls are first used.
 */
struct state_slot {
	uint64_t key;       // Control type and control_id hash
	uint64_t sent_hash; // The message last sent's hash; 0 until sent, or to send it again
	char *message;
	size_t length; // 0 until set, or after the last update failed to format
	msg_pool_tier_t tier;
};

static struct state_slot DASHIO_PSRAM_BSS
	state_slots[MAX(DASHIO_SMALL_POOL_SIZE + DASHIO_LONG_POOL_SIZE, 1)];
static uint16_t state_slot_count;

/* Guards the state slots, from formatting a control's state until it has been copied to send */
static K_MUTEX_DEFINE(pool_lock);

struct layout_child {
	const char *container_type; // MENU or BTGP
	const char *container_id;
	const char *control_type;
	const char *control_id;
	bool menu_only; // Only ever in Menus or ButtonGroups, so left out of STATUS replies
};

static const struct layout_child layout_children[] = {DASHIO_LAYOUT_CHILDREN{0}};

/* Keys of the state slots of menu-only controls, from layout_children */
static uint64_t menu_only_keys[2 * DASHIO_LAYOUT_CHILD_COUNT + 1];
static size_t menu_only_key_count;

static uint64_t control_key(dashio_controls_t control_type, const char *control_id)
{
	return make_combined_key(control_type, fnv1a_hash(control_id, strlen(control_id)));
}

/*
 * The other state slot type a control keeps: a Slider's bar (BAR), a Knob's dial (KBDL) and a
 * TextBox's caption (TXTC) are separate messages with their own slots, as in python-dashio.
 * DASHIO_CONTROL_INVALID for other controls.
 */
static dashio_controls_t second_state_type(dashio_controls_t control_type)
{
	switch (control_type) {
	case DASHIO_CONTROL_SLIDER:
		return DASHIO_CONTROL_BAR;
	case DASHIO_CONTROL_KNOB:
		return DASHIO_CONTROL_KNOB_DIAL;
	case DASHIO_CONTROL_TEXT:
		return DASHIO_CONTROL_TEXT_CAPTION;
	default:
		return DASHIO_CONTROL_INVALID;
	}
}

static bool is_menu_only(uint64_t key)
{
	for (size_t i = 0; i < menu_only_key_count; i++) {
		if (menu_only_keys[i] == key) {
			return true;
		}
	}
	return false;
}

/*
 * Store and forward (SAF in a layout's deviceSetup): the Dash server keeps the state of these
 * control types from the device's messages on the data topic, so the Dash app can show it while
 * the device is offline. Their states always go to the server, whether or not an app is watching,
 * and all of them each time the device connects (saf_send_states()).
 */
static bool saf_stored(uint64_t key)
{
	if (!DASHIO_LAYOUT_SAF || !IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)) {
		return false;
	}
	switch ((dashio_controls_t)(key >> 56)) { // make_combined_key()
	case DASHIO_CONTROL_AUDIO_VIDEO:
	case DASHIO_CONTROL_BUTTON:
	case DASHIO_CONTROL_TEXT:
	case DASHIO_CONTROL_DIAL:
	case DASHIO_CONTROL_COLOR:
	case DASHIO_CONTROL_KNOB:
	case DASHIO_CONTROL_SELECTOR:
	case DASHIO_CONTROL_SLIDER:
	case DASHIO_CONTROL_DIRECTION:
		return true;
	default:
		return false;
	}
}

// Size of a slot's buffer
static size_t slot_capacity(const struct state_slot *slot)
{
	return msg_pools[slot->tier].size;
}

/* Initialize the message system */
int dashio_message_system_init(void)
{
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

	/* Up to the {0} that ends the table (a count of 0 warns with -Wtype-limits) */
	for (const struct layout_child *child = layout_children; child->control_type != NULL;
	     child++) {

		if (child->menu_only) {
			dashio_controls_t type = parse_dashio_control(child->control_type);

			menu_only_keys[menu_only_key_count++] =
				control_key(type, child->control_id);
			type = second_state_type(type);
			if (type != DASHIO_CONTROL_INVALID) {
				menu_only_keys[menu_only_key_count++] =
					control_key(type, child->control_id);
			}
		}
	}
	return 0;
}

void dashio_tx_queue_put(struct dashio_tx_queue *queue, struct net_buf *buf)
{
	if (!atomic_get(&queue->active) || !(dashio_tx_meta(buf)->target_mask & queue->conn_bit)) {
		return;
	}
	buf = net_buf_ref(buf);
	if (k_msgq_put(queue->msgq, &buf, K_NO_WAIT) != 0) {
		/* Not expected: a queue holds as many messages as the pool has buffers */
		LOG_ERR("tx queue full, message dropped");
		net_buf_unref(buf);
	}
}

void dashio_tx_queue_start(struct dashio_tx_queue *queue)
{
	atomic_set(&queue->active, 1);
}

struct net_buf *dashio_tx_queue_get(struct dashio_tx_queue *queue, k_timeout_t timeout)
{
	struct net_buf *buf;

	if (k_msgq_get(queue->msgq, &buf, timeout) != 0) {
		return NULL;
	}
	if (buf == NULL) {
		k_sem_give(queue->flushed); // A flush's marker: the messages before it are done
	}
	return buf;
}

int dashio_tx_queue_flush(struct dashio_tx_queue *queue, k_timeout_t timeout)
{
	k_timepoint_t end = sys_timepoint_calc(timeout);
	struct net_buf *marker = NULL;

	if (!atomic_get(&queue->active)) {
		return 0;
	}
	k_sem_reset(queue->flushed);
	/* The thread gets back to the queue only once it has sent the message before */
	if (k_msgq_put(queue->msgq, &marker, sys_timepoint_timeout(end)) != 0) {
		return -EAGAIN;
	}
	return k_sem_take(queue->flushed, sys_timepoint_timeout(end));
}

struct net_buf *dashio_tx_queue_peek(struct dashio_tx_queue *queue)
{
	struct net_buf *buf;

	return (k_msgq_peek(queue->msgq, &buf) == 0) ? buf : NULL;
}

/*
 * Address a message to dashio_to_connection, or to all connections when it's NULL. A message to all
 * connections leaves out the Dash server while no Dash app is watching there
 * (CONFIG_DASHIO_MQTT_APP_TIMEOUT), unless tx_alloc_all() allocated it.
 */
static uint32_t tx_all_mask(void)
{
	if (IS_ENABLED(CONFIG_DASHIO_DASH_SERVER) && !dashio_server_app_active()) {
		return DASHIO_ALL_CONN_BIT & ~DASHIO_DASH_SERVER_BITS;
	}
	return DASHIO_ALL_CONN_BIT;
}

static void tx_address(struct dashio_tx_meta *meta, const dashio_connection_t *dashio_to_connection)
{
	if (dashio_to_connection == NULL) {
		meta->target_mask = tx_all_mask();
		dashio_conn_all_init(&meta->to);
	} else {
		/* The Dash server: whichever of its transports is running takes it */
		meta->target_mask = dashio_conn_is_dash_server(dashio_to_connection)
					    ? DASHIO_DASH_SERVER_BITS
					    : BIT(dashio_to_connection->connection);
		dashio_conn_copy(dashio_to_connection, &meta->to);
	}
}

/*
 * A tx buffer with room for size bytes, addressed as tx_address() does. Waits for a buffer to be
 * freed when they're all in use, as when the connections are slow to send. NULL if none is.
 */
static struct net_buf *tx_alloc(size_t size, const dashio_connection_t *dashio_to_connection)
{
	if (dashio_to_connection == NULL && dashio_ota_in_progress()) {
		return NULL; // Broadcasts wait out a firmware update: writing flash is slow
	}
	struct net_buf *buf = net_buf_alloc_len(&dashio_tx_pool, size, DASHIO_TX_TIMEOUT);

	if (buf == NULL) {
		LOG_WRN("No tx buffer for %zu bytes", size);
		return NULL;
	}
	tx_address(dashio_tx_meta(buf), dashio_to_connection);
	return buf;
}

/*
 * A tx buffer for all connections, MQTT included even while no Dash app is watching: for messages
 * the Dash server keeps or acts on: time graph points, event log entries, map points and alarms.
 */
static struct net_buf *tx_alloc_all(size_t size)
{
	struct net_buf *buf = tx_alloc(size, NULL);

	if (buf != NULL) {
		dashio_tx_meta(buf)->target_mask = DASHIO_ALL_CONN_BIT;
	}
	return buf;
}

/*
 * tx_alloc_all() for a time graph point, event log entry or map waypoint: without the Dash server
 * while it's behind on the storage manager's values for that line, log or track
 * (dashio_dsm_hold_from_server()). NULL, with err 0, when no connection is left.
 */
static struct net_buf *tx_alloc_logged(dashio_controls_t control_type, const char *control_id,
				       const char *sub_id, int *err)
{
	uint32_t mask = DASHIO_ALL_CONN_BIT;

	if (!dashio_control_id_valid(control_id)) {
		*err = -EINVAL;
		return NULL;
	}
	if (dashio_dsm_hold_from_server(control_type, control_id, sub_id)) {
		mask &= ~DASHIO_DASH_SERVER_BITS;
		if (mask == 0) {
			*err = 0; // The Dash server is the only connection: the upload carries it
			return NULL;
		}
	}
	struct net_buf *buf = tx_alloc_all(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH);

	if (buf == NULL) {
		*err = -ENOMEM;
		return NULL;
	}
	dashio_tx_meta(buf)->target_mask = mask;
	return buf;
}

/* Publish a message to the transports, then drop the sender's reference to it */
static int tx_publish(struct net_buf *buf)
{
	int err = zbus_chan_pub(&dashio_outbound_chan, &buf, DASHIO_TX_TIMEOUT);

	if (err) {
		LOG_ERR("send message zbus err: %d", err);
	}
	net_buf_unref(buf);
	return err;
}

/* Send the message a formatter wrote into buf, given the formatter's result */
static int tx_send(struct net_buf *buf, int len)
{
	if (len < 0) {
		LOG_ERR("Message format err: %d", len);
		net_buf_unref(buf);
		return len;
	}
	net_buf_add(buf, len);
	return tx_publish(buf);
}

/* Send a copy of a stored message */
static int tx_send_copy(const char *message, size_t length,
			const dashio_connection_t *dashio_to_connection)
{
	if (dashio_to_connection == NULL && tx_all_mask() == 0) {
		return 0; // Only MQTT in the build, and no Dash app watching
	}
	if (dashio_to_connection == NULL && dashio_ota_in_progress()) {
		return -EBUSY; // A state isn't marked sent, so it goes with the next send
	}
	struct net_buf *buf = tx_alloc(length, dashio_to_connection);

	if (buf == NULL) {
		return -ENOMEM;
	}
	net_buf_add_mem(buf, message, length);
	return tx_publish(buf);
}

int dashio_send_message(const char *message, size_t length,
			const dashio_connection_t *dashio_to_connection)
{
	return tx_send_copy(message, length, dashio_to_connection);
}

#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
int dashio_send_announce(const char *message)
{
	dashio_connection_t conn;

	dashio_conn_dash_server_init(&conn, DASHIO_MQTT_MSG_ANNOUNCE);
	return tx_send_copy(message, strlen(message), &conn);
}
#endif

static struct state_slot *find_state_slot(uint64_t key)
{
	for (int i = 0; i < state_slot_count; i++) {
		if (state_slots[i].key == key) {
			return &state_slots[i];
		}
	}
	return NULL;
}

/*
 * A control ID is 1 to DASHIO_CONTROL_ID_LEN characters, as python-dashio allows. A longer one used
 * to be cut short, so the app never matched its messages to the control.
 */
bool dashio_control_id_valid(const char *control_id)
{
	if (control_id == NULL || control_id[0] == '\0') {
		LOG_ERR("A control ID is missing");
		return false;
	}
	if (strlen(control_id) > DASHIO_CONTROL_ID_LEN) {
		LOG_ERR("Control ID %s is longer than %d characters", control_id,
			DASHIO_CONTROL_ID_LEN);
		return false;
	}
	return true;
}

/*
 * Get the slot holding a control's state, with room for a message from the tier, and lock the
 * slots until state_slot_set(). A new slot is created the first time a control is used.
 */
static int state_slot_get(dashio_controls_t control_type, const char *control_id,
			  msg_pool_tier_t tier, struct state_slot **slot)
{
	if (!dashio_control_id_valid(control_id)) {
		return -EINVAL;
	}
	uint64_t key = control_key(control_type, control_id);

	k_mutex_lock(&pool_lock, K_FOREVER);
	struct state_slot *s = find_state_slot(key);

	if (s == NULL) {
		char *buffer;

		if (state_slot_count >= ARRAY_SIZE(state_slots) ||
		    k_mem_slab_alloc(msg_pools[tier].slab, (void **)&buffer, K_NO_WAIT) != 0) {
			k_mutex_unlock(&pool_lock);
			LOG_ERR("No room for %s's state: it isn't in a layout? See "
				"CONFIG_DASHIO_EXTRA_%sSTATES",
				control_id, tier == MSG_POOL_LONG ? "LONG_" : "");
			return -ENOMEM;
		}
		s = &state_slots[state_slot_count];
		s->message = buffer;
		s->tier = tier;
		s->key = key;
		s->sent_hash = 0;
		s->length = 0;
		state_slot_count++;
	}
	*slot = s;
	return 0;
}

/* Send a control's state to all connections: the Dash server too, for store and forward */
static int tx_send_state(const struct state_slot *slot)
{
	if (!saf_stored(slot->key)) {
		return tx_send_copy(slot->message, slot->length, NULL);
	}
	if (dashio_ota_in_progress()) {
		return -EBUSY;
	}
	struct net_buf *buf = tx_alloc_all(slot->length);

	if (buf == NULL) {
		return -ENOMEM;
	}
	net_buf_add_mem(buf, slot->message, slot->length);
	return tx_publish(buf);
}

/*
 * Store a control's state from its formatter's result, send it to all connections when send is
 * true, and unlock the slots. A state the same as the one last sent isn't sent again
 * (CONFIG_DASHIO_SKIP_UNCHANGED_STATES).
 */
static int state_slot_set(struct state_slot *slot, int len, bool send)
{
	int err = 0;

	if (len < 0) {
		LOG_ERR("Message format err: %d", len);
		slot->length = 0;
		slot->sent_hash = 0;
		err = len;
	} else if (!send) {
		slot->length = len;
		slot->sent_hash = 0;
	} else {
		uint64_t hash = fnv1a_hash(slot->message, len);

		slot->length = len;
		if (!IS_ENABLED(CONFIG_DASHIO_SKIP_UNCHANGED_STATES) || hash != slot->sent_hash) {
			err = tx_send_state(slot);
			slot->sent_hash = (err == 0) ? hash : 0;
#if IS_ENABLED(CONFIG_DASHIO_TASKS)
			if (err == 0) {
				dashio_task_state_sent(slot->key, slot->message, slot->length);
			}
#endif
		}
	}
	k_mutex_unlock(&pool_lock);
	return err;
}

int dashio_state_read(dashio_controls_t control_type, const char *control_id, char *buf,
		      size_t size)
{
	int len = -ENOENT;

	if (control_id == NULL || size == 0) {
		return -EINVAL;
	}
	k_mutex_lock(&pool_lock, K_FOREVER);
	struct state_slot *s = find_state_slot(control_key(control_type, control_id));

	if (s != NULL && s->length > 0) {
		len = MIN(s->length, size - 1);
		memcpy(buf, s->message, len);
		buf[len] = '\0';
	}
	k_mutex_unlock(&pool_lock);
	return len;
}

void dashio_state_set_by_app(dashio_controls_t control_type, uint64_t control_id_hash)
{
	k_mutex_lock(&pool_lock, K_FOREVER);
	struct state_slot *s = find_state_slot(make_combined_key(control_type, control_id_hash));

	if (s != NULL) {
		s->sent_hash = 0;
	}
	k_mutex_unlock(&pool_lock);
}

void dashio_send_who(const dashio_connection_t *dashio_to_connection)
{
	if (dashio_to_connection == NULL) {
		return;
	}
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_WHO, dashio_to_connection);

	if (buf != NULL) {
		tx_send(buf, make_who_msg(dashio_device.device_type, dashio_device.device_name,
					  dashio_device.layout_id,
					  dashio_conn_is_ble(dashio_to_connection), buf->data,
					  net_buf_tailroom(buf)));
	}
}

void dashio_send_connect(const dashio_connection_t *dashio_to_connection)
{
	if (dashio_to_connection == NULL) {
		return;
	}
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_SMALL, dashio_to_connection);

	if (buf != NULL) {
		tx_send(buf, make_connect_msg(buf->data, net_buf_tailroom(buf)));
	}
}

/* The name is changed on the DCM thread and read by dashio_device_name() from any */
static struct k_spinlock name_lock;

int dashio_device_name(char *name, size_t size)
{
	k_spinlock_key_t key = k_spin_lock(&name_lock);
	int len = snprintk(name, size, "%s", dashio_device.device_name);

	k_spin_unlock(&name_lock, key);
	return len;
}

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_NAME)
static void copy_device_name(const char *name)
{
	k_spinlock_key_t key = k_spin_lock(&name_lock);

	strcpy(dashio_device.device_name, name); // Checked to fit
	k_spin_unlock(&name_lock, key);
}

/* Tell one connection, or every one (NULL), the device's name */
static void send_device_name(const dashio_connection_t *to)
{
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_SMALL, to);

	if (buf != NULL) {
		tx_send(buf, make_name_msg(dashio_device.device_name, buf->data,
					   net_buf_tailroom(buf)));
	}
}

/*
 * A name from the Dash app, or "?" for the default. A name that's empty, too long or can't be
 * saved leaves the name as it was, and the sender is told what it is.
 */
void dashio_set_device_name(const dashio_connection_t *from, const char *device_name)
{
	size_t len = strlen(device_name);
	int err;

	if (strcmp(device_name, "?") == 0) {
		err = dashio_delete_device_name();
		if (!err) {
			copy_device_name(dashio_device.default_name);
		}
	} else if (len == 0 || len >= sizeof(dashio_device.device_name)) {
		LOG_WRN("Device name must be 1 to %zu bytes, not %zu",
			sizeof(dashio_device.device_name) - 1, len);
		err = -EINVAL;
	} else {
		err = dashio_save_device_name(device_name, len);
		if (!err) {
			copy_device_name(device_name);
		}
	}
	if (err) {
		send_device_name(from);
		return;
	}
	LOG_INF("Device name now %s", dashio_device.device_name);
	send_device_name(NULL);
	dashio_app_event(DASHIO_APP_EVT_DEVICE_NAME_SET, from, 0);
}

static enum dashio_msg_result name_msg(dashio_rx_msg_t *msg)
{
	dashio_set_device_name(&msg->dashio_from_connection, msg->control_data.text);
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(name, DASHIO_CONTROL_DEVICE_NAME, name_msg);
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
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_SMALL, dashio_to_connection);

	if (buf != NULL) {
		tx_send(buf, make_wifi_msg(buf->data, net_buf_tailroom(buf)));
	}
	dashio_app_event(DASHIO_APP_EVT_WIFI_LOGIN_SET, dashio_to_connection, 0);
	return 0;
}

/* WiFi connects with the new login (dashio_network.c) */
static enum dashio_msg_result wifi_msg(dashio_rx_msg_t *msg)
{
	(void)dashio_set_wifi(&msg->dashio_from_connection,
			      msg->control_data.credentials.credential,
			      msg->control_data.credentials.password);
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(wifi, DASHIO_CONTROL_WIFI, wifi_msg);
#endif

#if IS_ENABLED(CONFIG_DASHIO_APP_SET_DASH_LOGIN)
/* Whether username is the account the device uses now: the app's login, or else the built-in one */
static bool is_current_account(const char *username)
{
	char current[64];

	if (dashio_load_dash_username(current, sizeof(current)) != 0) {
		snprintk(current, sizeof(current), "%s", CONFIG_DASHIO_DASH_USERNAME);
	}
	return strcmp(current, username) == 0;
}

/*
 * A new Dash login. For a different account, the S2 BLE keys go too: they belong to the old
 * account, whose owner could keep connecting with them, and the new owner can't fetch them. The
 * device is at S1 until the new account's first server connection confirms a new key.
 */
int dashio_set_dash_login(const dashio_connection_t *dashio_to_connection, const char *username,
			  const char *password)
{
	LOG_INF("Setting Dash Login");
	bool account_changed = !is_current_account(username);
	int err = dashio_store_dash_credentials(username, password);
	if (err) {
		LOG_ERR("Dash login store failed: %d", err);
		return err;
	}
#if IS_ENABLED(CONFIG_DASHIO_CERT)
	/* The owner gave a password to use: the certificate is left until a new one is issued.
	 * Before the event, which reconnects with the new login. */
	(void)dashio_cert_set_state(DASHIO_CERT_STATE_PASSWORD);
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
	dashio_installation_clear(); // A password session can't use an installation's topics
#endif
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY_S2)
	if (account_changed) {
		LOG_INF("New Dash account: S2 BLE keys cleared");
		err = dash_sec_keys_clear();
		if (err) {
			LOG_ERR("S2 BLE keys not cleared: %d", err);
		}
	}
#endif
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_SMALL, dashio_to_connection);

	if (buf != NULL) {
		tx_send(buf, make_dashio_msg(buf->data, net_buf_tailroom(buf)));
	}
	dashio_app_event(DASHIO_APP_EVT_DASH_LOGIN_SET, dashio_to_connection, account_changed);
	return 0;
}

/* The Dash server connection reconnects with the new login (dashio_server.c) */
static enum dashio_msg_result dash_login_msg(dashio_rx_msg_t *msg)
{
	(void)dashio_set_dash_login(&msg->dashio_from_connection,
				    msg->control_data.credentials.credential,
				    msg->control_data.credentials.password);
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(dash_login, DASHIO_CONTROL_DASHIO, dash_login_msg);
#endif

/*
 * PKG messages: several messages for this device packaged into one, which saves sending many
 * separate messages, e.g. for a STATUS reply. As in python-dashio's package.py:
 * "\t<device_id>\tPKG\tJAOS\t<json>\n", where <json> is a JSON array of strings, each a message
 * without its leading "\t<device_id>\t" and trailing newline.
 */

/* Start a PKG message, with its JSON array open */
static struct net_buf *pkg_start(const dashio_connection_t *dashio_to_connection)
{
	struct net_buf *buf = tx_alloc(DASHIO_PKG_SIZE, dashio_to_connection);

	if (buf != NULL) {
		net_buf_add(buf, snprintk(buf->data, net_buf_tailroom(buf), "\t%.12s\tPKG\tJAOS\t[",
					  dashio_device.device_id));
	}
	return buf;
}

static bool pkg_is_empty(const struct net_buf *buf)
{
	return buf->data[buf->len - 1] == '[';
}

/* Close a PKG message's JSON array and send it */
static int pkg_send(struct net_buf *buf)
{
	net_buf_add_mem(buf, "]\n", 2);
	return tx_publish(buf);
}

/*
 * Add a message to a PKG message. Returns -ENOSPC, leaving the package unchanged, if it doesn't
 * fit with room left to close the package.
 */
static int pkg_add(struct net_buf *buf, const char *message, size_t length)
{
	/* Skip "\t<device_id>\t" and drop the newline */
	const char *item = (length > 1) ? memchr(message + 1, '\t', length - 1) : NULL;

	if (item == NULL) {
		return -EINVAL;
	}
	item++;
	size_t item_len = (message + length) - item;

	if (item_len > 0 && item[item_len - 1] == '\n') {
		item_len--;
	}

	/* [,]"<escaped item>" then "]\n" to close the package */
	bool first = pkg_is_empty(buf);
	size_t needed = (first ? 1 : 2) + json_calc_escaped_len(item, item_len) + 3;

	if (needed >= net_buf_tailroom(buf)) { // >=: json_escape() also writes a terminating NUL
		return -ENOSPC;
	}
	if (!first) {
		net_buf_add_u8(buf, ',');
	}
	net_buf_add_u8(buf, '"');
	char *str = net_buf_tail(buf);
	size_t str_len = item_len;

	memcpy(str, item, item_len);
	(void)json_escape(str, &str_len, net_buf_tailroom(buf)); // Fits, checked above
	net_buf_add(buf, str_len);
	net_buf_add_u8(buf, '"');
	return 0;
}

/*
 * Add a control's state to a STATUS reply's package, sending the package and starting another when
 * it's full. A state too long for a package of its own is sent as it is.
 */
static int status_add(struct net_buf **pkg, const struct state_slot *slot,
		      const dashio_connection_t *dashio_to_connection)
{
	if (*pkg == NULL) {
		*pkg = pkg_start(dashio_to_connection);
		if (*pkg == NULL) {
			return -ENOMEM;
		}
	}
	int err = pkg_add(*pkg, slot->message, slot->length);

	if (err == -EINVAL) {
		LOG_WRN("Control state not packaged: no device_id");
		return 0;
	}
	if (err != -ENOSPC) {
		return err;
	}
	if (pkg_is_empty(*pkg)) {
		return tx_send_copy(slot->message, slot->length, dashio_to_connection);
	}
	err = pkg_send(*pkg);
	*pkg = NULL;
	if (err) {
		return err;
	}
	return status_add(pkg, slot, dashio_to_connection);
}

/* Send a STATUS reply's last package, if anything was added to it */
static int pkg_finish(struct net_buf *pkg)
{
	if (pkg == NULL) {
		return 0;
	}
	if (pkg_is_empty(pkg)) {
		net_buf_unref(pkg);
		return 0;
	}
	return pkg_send(pkg);
}

#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
/*
 * Send the store and forward controls' states to the Dash server on its data topic, in PKG
 * messages, then the tables' rows, so its store catches up with changes made while the device was
 * off the server
 */
static void saf_send_states(const dashio_connection_t *server)
{
	dashio_connection_t data = *server;
	struct net_buf *pkg = NULL;

	data.connection_id.dash_msg_type = DASHIO_MQTT_MSG_DATA;

	/* Lock per control, as STATUS replies do */
	for (int i = 0;; i++) {
		k_mutex_lock(&pool_lock, K_FOREVER);
		if (i >= state_slot_count) {
			k_mutex_unlock(&pool_lock);
			break;
		}
		const struct state_slot *s = &state_slots[i];
		int err = 0;

		if (s->length > 0 && saf_stored(s->key)) {
			err = status_add(&pkg, s, &data);
		}
		k_mutex_unlock(&pool_lock);
		if (err) {
			if (pkg != NULL) {
				net_buf_unref(pkg);
			}
			return;
		}
	}
	(void)pkg_finish(pkg);
#if IS_ENABLED(CONFIG_DASHIO_TABLE)
	/* The server keeps tables too, row by row */
	dashio_send_table_status(&data);
#endif
}

void dashio_send_mqtt_on_connect_message(dashio_connection_t *dashio_to_connection)
{
	if (dashio_to_connection == NULL) {
		return;
	}
	/* ONLINE on the data topic, so the Dash app shows the device as online; the will is OFFLINE */
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_SMALL, dashio_to_connection);

	if (buf != NULL) {
		dashio_tx_meta(buf)->to.connection_id.dash_msg_type = DASHIO_MQTT_MSG_DATA;
		tx_send(buf, snprintk(buf->data, net_buf_tailroom(buf), "\t%s\tONLINE\n",
				      dashio_device.device_id));
	}
	buf = tx_alloc(DASHIO_MSG_SIZE_WHO, dashio_to_connection);
	if (buf == NULL) {
		return;
	}
	struct dashio_tx_meta *meta = dashio_tx_meta(buf);

	meta->to.connection_id.dash_msg_type = DASHIO_MQTT_MSG_ANNOUNCE;
	tx_send(buf,
		make_who_msg(dashio_device.device_type, dashio_device.device_name,
			     dashio_device.layout_id, false, buf->data, net_buf_tailroom(buf)));

	/*
	 * After WHO, the server sends the app's stored commands; the device handles them after
	 * these, on this work queue, so its replies are the last states the store gets
	 */
	if (DASHIO_LAYOUT_SAF) {
		saf_send_states(dashio_to_connection);
	}
}
#endif

/* Reply to STATUS with the device name, then the controls' states in PKG messages */
void dashio_send_status(const dashio_connection_t *dashio_to_connection)
{
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_SMALL, dashio_to_connection);

	if (buf == NULL || tx_send(buf, make_name_msg(dashio_device.device_name, buf->data,
						      net_buf_tailroom(buf)))) {
		return;
	}

	struct net_buf *pkg = NULL;

	/* Lock per control, so the application can still update controls during a long reply */
	for (int i = 0;; i++) {
		k_mutex_lock(&pool_lock, K_FOREVER);
		if (i >= state_slot_count) {
			k_mutex_unlock(&pool_lock);
			break;
		}
		struct state_slot *s = &state_slots[i];
		int err = 0;

		// Not set, or its last update failed to format, or sent when its Menu is tapped
		if (s->length > 0 && !is_menu_only(s->key)) {
			err = status_add(&pkg, s, dashio_to_connection);
		}
		k_mutex_unlock(&pool_lock);
		if (err) {
			if (pkg != NULL) {
				net_buf_unref(pkg);
			}
			return;
		}
	}
	if (pkg_finish(pkg)) {
		return;
	}
#if IS_ENABLED(CONFIG_DASHIO_TABLE)
	dashio_send_table_status(dashio_to_connection);
#endif

#if IS_ENABLED(CONFIG_DASHIO_CHART)
	dashio_send_chart_status(dashio_to_connection);
#endif
}

/* Add a control's state, if it has one, to a reply's package. Call with pool_lock held. */
static int container_add(struct net_buf **pkg, dashio_controls_t control_type,
			 const char *control_id, const dashio_connection_t *dashio_to_connection)
{
	if (control_type == DASHIO_CONTROL_INVALID) {
		return 0;
	}
	const struct state_slot *s = find_state_slot(control_key(control_type, control_id));

	return (s != NULL && s->length > 0) ? status_add(pkg, s, dashio_to_connection) : 0;
}

/*
 * Reply to a Menu or ButtonGroup tap with the states of the controls in it, in PKG messages, as
 * python-dashio does. Nothing is sent when none of them has a state.
 */
void dashio_send_container_states(const dashio_connection_t *dashio_to_connection,
				  dashio_controls_t container_type, uint64_t container_id_hash)
{
	uint64_t container_key = make_combined_key(container_type, container_id_hash);
	struct net_buf *pkg = NULL;

	/* Up to the {0} that ends the table (a count of 0 warns with -Wtype-limits) */
	for (const struct layout_child *child = layout_children; child->control_type != NULL;
	     child++) {

		if (control_key(parse_dashio_control(child->container_type), child->container_id) !=
		    container_key) {
			continue;
		}
		dashio_controls_t type = parse_dashio_control(child->control_type);

		k_mutex_lock(&pool_lock, K_FOREVER);
		int err = container_add(&pkg, type, child->control_id, dashio_to_connection);

		if (err == 0) {
			err = container_add(&pkg, second_state_type(type), child->control_id,
					    dashio_to_connection);
		}
		k_mutex_unlock(&pool_lock);
		if (err) {
			if (pkg != NULL) {
				net_buf_unref(pkg);
			}
			return;
		}
	}
	(void)pkg_finish(pkg);
}

void dashio_send_config_du(const dashio_connection_t *dashio_to_connection, const char *app_id)
{
	if (dashio_to_connection == NULL) {
		return;
	}
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_SMALL, dashio_to_connection);

	if (buf != NULL) {
		tx_send(buf, make_cfg_du_msg(app_id, buf->data, net_buf_tailroom(buf)));
	}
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

const char *dashio_layout_c64(uint8_t column)
{
	static const unsigned char *const layouts[] = {config_1, config_2, config_3};
	const bool present[] = {has_cfg_1, has_cfg_2, has_cfg_3};

	if (column < 1 || column > ARRAY_SIZE(layouts) || !present[column - 1] ||
	    layouts[column - 1][0] == '\0') {
		return NULL;
	}
	return (const char *)layouts[column - 1];
}

#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
int dashio_send_config_c64(const dashio_connection_t *conn, const char *app_id, const char *c64)
{
	size_t len = strlen(c64);
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_SMALL + len, conn);

	if (buf == NULL) {
		LOG_WRN("No room to send the layout");
		return -ENOMEM;
	}
	int ret = make_cfg_msg_hdr(app_id, buf->data, net_buf_tailroom(buf));

	if (ret > 0) {
		memcpy(buf->data + ret, c64, len);
		buf->data[ret + len] = '\n';
		ret += len + 1;
	}
	return tx_send(buf, ret);
}
#endif

/*
 * Control state messages. Each control's dashio_init_ function sets its state, which is sent in
 * reply to STATUS, and its dashio_send_ function sets its state and sends it to all connections.
 */

int dashio_init_button(const char *control_id, dashio_button_state btn_state)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_button_state(control_id, btn_state, s->message, slot_capacity(s)), false);
}

int dashio_send_button(const char *control_id, dashio_button_state btn_state)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_button_state(control_id, btn_state, s->message, slot_capacity(s)), true);
}

int dashio_init_button_icon(const char *control_id, dashio_button_state btn_state, dashio_icon icon)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s,
		make_button_state_icon(control_id, btn_state, icon, s->message, slot_capacity(s)),
		false);
}

int dashio_send_button_icon(const char *control_id, dashio_button_state btn_state, dashio_icon icon)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s,
		make_button_state_icon(control_id, btn_state, icon, s->message, slot_capacity(s)),
		true);
}

int dashio_init_button_icon_text(const char *control_id, dashio_button_state btn_state,
				 dashio_icon icon, const char *text)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s,
			      make_button_state_icon_text(control_id, btn_state, icon, text,
							  s->message, slot_capacity(s)),
			      false);
}

int dashio_send_button_icon_text(const char *control_id, dashio_button_state btn_state,
				 dashio_icon icon, const char *text)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BUTTON, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s,
			      make_button_state_icon_text(control_id, btn_state, icon, text,
							  s->message, slot_capacity(s)),
			      true);
}

int dashio_init_color_picker(const char *control_id, uint8_t red, uint8_t green, uint8_t blue)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_COLOR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s,
		make_color_picker_rgb(control_id, red, green, blue, s->message, slot_capacity(s)),
		false);
}

int dashio_send_color_picker(const char *control_id, uint8_t red, uint8_t green, uint8_t blue)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_COLOR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s,
		make_color_picker_rgb(control_id, red, green, blue, s->message, slot_capacity(s)),
		true);
}

int dashio_init_dial_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_dial_msg_na(control_id, s->message, slot_capacity(s)), false);
}

int dashio_send_dial_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_dial_msg_na(control_id, s->message, slot_capacity(s)), true);
}

int dashio_init_dial(const char *control_id, float dial_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_dial_msg(control_id, dial_value, s->message, slot_capacity(s)), false);
}

int dashio_send_dial(const char *control_id, float dial_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_dial_msg(control_id, dial_value, s->message, slot_capacity(s)), true);
}

static int set_direction(const char *control_id, float direction_value, const char *text,
			 bool send)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_DIRECTION, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_direction_msg(control_id, direction_value, text, s->message, slot_capacity(s)),
		send);
}

int dashio_init_direction(const char *control_id, float direction_value)
{
	return set_direction(control_id, direction_value, NULL, false);
}

int dashio_send_direction(const char *control_id, float direction_value)
{
	return set_direction(control_id, direction_value, NULL, true);
}

int dashio_init_direction_text(const char *control_id, float direction_value, const char *text)
{
	return set_direction(control_id, direction_value, text, false);
}

int dashio_send_direction_text(const char *control_id, float direction_value, const char *text)
{
	return set_direction(control_id, direction_value, text, true);
}

int dashio_init_direction_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_DIRECTION, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_direction_msg_na(control_id, s->message, slot_capacity(s)),
			      false);
}

int dashio_send_direction_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_DIRECTION, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_direction_msg_na(control_id, s->message, slot_capacity(s)),
			      true);
}

int dashio_init_knob(const char *control_id, float knob_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_knob_msg(control_id, knob_value, s->message, slot_capacity(s)), false);
}

int dashio_send_knob(const char *control_id, float knob_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_knob_msg(control_id, knob_value, s->message, slot_capacity(s)), true);
}

int dashio_init_knob_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_knob_msg_na(control_id, s->message, slot_capacity(s)), false);
}

int dashio_send_knob_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_knob_msg_na(control_id, s->message, slot_capacity(s)), true);
}

int dashio_init_knob_dial(const char *control_id, float knob_dial_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_knob_dial_msg(control_id, knob_dial_value, s->message, slot_capacity(s)),
		false);
}

int dashio_send_knob_dial(const char *control_id, float knob_dial_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_knob_dial_msg(control_id, knob_dial_value, s->message, slot_capacity(s)),
		true);
}

int dashio_init_knob_dial_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_knob_dial_msg_na(control_id, s->message, slot_capacity(s)),
			      false);
}

int dashio_send_knob_dial_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_KNOB_DIAL, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_knob_dial_msg_na(control_id, s->message, slot_capacity(s)),
			      true);
}

int dashio_init_selector(const char *control_id, uint8_t position, const char **selection_list,
			 size_t list_size)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_SELECTOR, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s,
			      make_selector_list_msg(control_id, position, selection_list,
						     list_size, s->message, slot_capacity(s)),
			      false);
}

int dashio_send_selector(const char *control_id, uint8_t position, const char **selection_list,
			 size_t list_size)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_SELECTOR, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s,
			      make_selector_list_msg(control_id, position, selection_list,
						     list_size, s->message, slot_capacity(s)),
			      true);
}

int dashio_init_selector_position(const char *control_id, uint8_t position)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_SELECTOR, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_selector_position_msg(control_id, position, s->message, slot_capacity(s)),
		false);
}

int dashio_send_selector_position(const char *control_id, uint8_t position)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_SELECTOR, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_selector_position_msg(control_id, position, s->message, slot_capacity(s)),
		true);
}

int dashio_init_slider(const char *control_id, float slider_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_SLIDER, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_slider_msg(control_id, slider_value, s->message, slot_capacity(s)), false);
}

int dashio_send_slider(const char *control_id, float slider_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_SLIDER, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_slider_msg(control_id, slider_value, s->message, slot_capacity(s)), true);
}

int dashio_init_slider_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_SLIDER, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_slider_msg_na(control_id, s->message, slot_capacity(s)),
			      false);
}

int dashio_send_slider_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_SLIDER, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_slider_msg_na(control_id, s->message, slot_capacity(s)),
			      true);
}

int dashio_init_single_bar(const char *control_id, float bar_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_single_bar_msg(control_id, bar_value, s->message, slot_capacity(s)), false);
}

int dashio_send_single_bar(const char *control_id, float bar_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_single_bar_msg(control_id, bar_value, s->message, slot_capacity(s)), true);
}

int dashio_init_single_bar_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_single_bar_msg_na(control_id, s->message, slot_capacity(s)),
			      false);
}

int dashio_send_single_bar_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_single_bar_msg_na(control_id, s->message, slot_capacity(s)),
			      true);
}

int dashio_init_double_bar(const char *control_id, float bar1_value, float bar2_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s,
			      make_double_bar_msg(control_id, bar1_value, bar2_value, s->message,
						  slot_capacity(s)),
			      false);
}

int dashio_send_double_bar(const char *control_id, float bar1_value, float bar2_value)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s,
			      make_double_bar_msg(control_id, bar1_value, bar2_value, s->message,
						  slot_capacity(s)),
			      true);
}

int dashio_init_double_bar_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_double_bar_msg_na(control_id, s->message, slot_capacity(s)),
			      false);
}

int dashio_send_double_bar_na(const char *control_id)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_BAR, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s, make_double_bar_msg_na(control_id, s->message, slot_capacity(s)),
			      true);
}

int dashio_init_text_box(const char *control_id, char *textbox_text, dashio_color_t text_color)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_TEXT, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s,
			      make_text_box_msg(control_id, textbox_text, text_color, s->message,
						slot_capacity(s)),
			      false);
}

int dashio_send_text_box(const char *control_id, char *textbox_text, dashio_color_t text_color)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_TEXT, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s,
			      make_text_box_msg(control_id, textbox_text, text_color, s->message,
						slot_capacity(s)),
			      true);
}

int dashio_init_text_box_caption(const char *control_id, char *textbox_caption,
				 dashio_color_t text_color)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_TEXT_CAPTION, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s,
			      make_text_box_caption_msg(control_id, textbox_caption, text_color,
							s->message, slot_capacity(s)),
			      false);
}

int dashio_send_text_box_caption(const char *control_id, char *textbox_caption,
				 dashio_color_t text_color)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_TEXT_CAPTION, control_id, MSG_POOL_SMALL, &s);
	if (err) {
		return err;
	}
	return state_slot_set(s,
			      make_text_box_caption_msg(control_id, textbox_caption, text_color,
							s->message, slot_capacity(s)),
			      true);
}

int dashio_send_time_graph_bar(const char *control_id, const char *line_id, const char *line_name,
			       dashio_color_t text_color, char axis_side, float value)
{
	int err;
	struct net_buf *buf = tx_alloc_logged(DASHIO_CONTROL_TIME_GRAPH, control_id, line_id, &err);

	if (buf == NULL) {
		return err;
	}
	return tx_send(buf, make_time_graph_bar_send_msg(control_id, line_id, line_name, text_color,
							 axis_side, value, buf->data,
							 net_buf_tailroom(buf)));
}

int dashio_send_time_graph_bool(const char *control_id, const char *line_id, const char *line_name,
				dashio_color_t text_color, char axis_side, bool value)
{
	int err;
	struct net_buf *buf = tx_alloc_logged(DASHIO_CONTROL_TIME_GRAPH, control_id, line_id, &err);

	if (buf == NULL) {
		return err;
	}
	return tx_send(buf, make_time_graph_bool_send_msg(control_id, line_id, line_name,
							  text_color, axis_side, value, buf->data,
							  net_buf_tailroom(buf)));
}

int dashio_send_time_graph_line(const char *control_id, const char *line_id, const char *line_name,
				dashio_color_t text_color, char axis_side, float value)
{
	int err;
	struct net_buf *buf = tx_alloc_logged(DASHIO_CONTROL_TIME_GRAPH, control_id, line_id, &err);

	if (buf == NULL) {
		return err;
	}
	return tx_send(buf, make_time_graph_line_send_msg(control_id, line_id, line_name,
							  text_color, axis_side, value, buf->data,
							  net_buf_tailroom(buf)));
}

int dashio_send_time_graph_delete(const char *control_id, const char *line_id,
				  const char *line_name)
{
	if (!dashio_control_id_valid(control_id)) {
		return -EINVAL;
	}
	struct net_buf *buf = tx_alloc_all(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH);

	if (buf == NULL) {
		return -ENOMEM;
	}
	return tx_send(buf, make_time_graph_delete_send_msg(control_id, line_id, line_name,
							    buf->data, net_buf_tailroom(buf)));
}

#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
int dashio_send_alarm(const char *control_id, const char *header, const char *body)
{
	if (!dashio_control_id_valid(control_id)) {
		return -EINVAL;
	}
#if IS_ENABLED(CONFIG_DASHIO_CONNECT_ON_ALARM)
	if (!dashio_server_alarm_ready()) {
		return dashio_server_hold_alarm(control_id, header, body);
	}
#endif
	return dashio_send_alarm_now(control_id, header, body);
}

int dashio_send_alarm_now(const char *control_id, const char *header, const char *body)
{
	struct net_buf *buf = tx_alloc_all(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH);

	if (buf == NULL) {
		return -ENOMEM;
	}
	dashio_conn_dash_server_init(&dashio_tx_meta(buf)->to, DASHIO_MQTT_MSG_ALARM);
	return tx_send(buf,
		       make_alarm_msg(control_id, header, body, buf->data, net_buf_tailroom(buf)));
}
#endif

int dashio_send_event_log(const char *control_id, dashio_color_t color, const char *const *lines,
			  size_t line_count)
{
	int err;
	struct net_buf *buf = tx_alloc_logged(DASHIO_CONTROL_LOG, control_id, NULL, &err);

	if (buf == NULL) {
		return err;
	}
	return tx_send(buf, make_event_log_msg(control_id, color, lines, line_count, buf->data,
					       net_buf_tailroom(buf)));
}

int dashio_send_map_waypoint(const char *control_id, const char *track_id, double latitude,
			     double longitude)
{
	int err;
	struct net_buf *buf = tx_alloc_logged(DASHIO_CONTROL_MAP, control_id, track_id, &err);

	if (buf == NULL) {
		return err;
	}
	return tx_send(buf, make_map_waypoint_msg(control_id, track_id, latitude, longitude,
						  buf->data, net_buf_tailroom(buf)));
}

#if IS_ENABLED(CONFIG_DASHIO_DEBUG_LOG)
int dashio_send_debug_log(dashio_color_t color, const char *format, ...)
{
	if (tx_all_mask() == 0) {
		return 0; // Only MQTT in the build, and no Dash app watching
	}
	if (dashio_ota_in_progress()) {
		return -EBUSY;
	}
	struct net_buf *buf = tx_alloc(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, NULL);

	if (buf == NULL) {
		return -ENOMEM;
	}

	/* \t<device ID>\tTEXT\tDASH_DBG\t<text>\t<color>\n, formatted in place */
	char *msg = buf->data;
	size_t size = net_buf_tailroom(buf);
	const char *color_name = dashio_color_to_str(color);
	size_t ending = strlen(color_name) + 2;
	int len = snprintk(msg, size, "\t%.12s\tTEXT\t" DASHIO_DEBUG_LOG_ID "\t",
			   dashio_device.device_id);

	if (len < 0 || len + ending >= size) {
		net_buf_unref(buf);
		return -ENOMEM;
	}

	size_t text_room = size - len - ending; // Including vsnprintk's NUL
	va_list args;

	va_start(args, format);
	int text_len = vsnprintk(msg + len, text_room, format, args);
	va_end(args);

	if (text_len < 0) {
		net_buf_unref(buf);
		return text_len;
	}
	text_len = MIN((size_t)text_len, text_room - 1); // Cut short if it didn't fit
	for (int i = len; i < len + text_len; i++) {
		if (msg[i] == '\t' || msg[i] == '\n' || msg[i] == '\r') {
			msg[i] = ' ';
		}
	}
	len += text_len;
	len += snprintk(msg + len, size - len, "\t%s\n", color_name);

	return tx_send(buf, len);
}
#endif

int dashio_init_audio_visual(const char *control_id, const char *url)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_AUDIO_VIDEO, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_audio_visual_display_msg(control_id, url, s->message, slot_capacity(s)),
		false);
}

int dashio_send_audio_visual(const char *control_id, const char *url)
{
	struct state_slot *s;
	int err = state_slot_get(DASHIO_CONTROL_AUDIO_VIDEO, control_id, MSG_POOL_LONG, &s);
	if (err) {
		return err;
	}
	return state_slot_set(
		s, make_audio_visual_display_msg(control_id, url, s->message, slot_capacity(s)),
		true);
}

#if IS_ENABLED(CONFIG_DASHIO_TABLE)
/*
 * Send a table to dashio_to_connection, or to all connections when it's NULL. With store and
 * forward, all connections include the Dash server whether or not an app is watching: it keeps
 * each row (dashio-connect/dash#77).
 */
static int send_table_to(dashio_table_control_t *table,
			 const dashio_connection_t *dashio_to_connection)
{
	bool to_server = dashio_to_connection == NULL && DASHIO_LAYOUT_SAF &&
			 IS_ENABLED(CONFIG_DASHIO_DASH_SERVER);

	for (uint8_t i = 0; i < table->row_count; i++) {
		struct net_buf *buf =
			to_server ? tx_alloc_all(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH)
				  : tx_alloc(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, dashio_to_connection);

		if (buf == NULL) {
			return -ENOMEM;
		}
		int err = tx_send(
			buf, make_table_send_row_msg(table, i, buf->data, net_buf_tailroom(buf)));
		if (err != 0) {
			return err;
		}
	}
	return 0;
}

int dashio_send_table(dashio_table_control_t *table)
{
	return send_table_to(table, NULL);
}

void dashio_send_table_status(const dashio_connection_t *dashio_to_connection)
{
	for (uint8_t i = 0; i < dashio_tables.count; i++) {
		if (dashio_tables.count && dashio_tables.tables[i]->row_count) {
			send_table_to(dashio_tables.tables[i], dashio_to_connection);
		}
	}
}
#endif

#if IS_ENABLED(CONFIG_DASHIO_CHART)
/* Send a chart to dashio_to_connection, or to all connections when it's NULL */
static int send_chart_to(dashio_chart_control_t *chart,
			 const dashio_connection_t *dashio_to_connection)
{
	for (uint8_t i = 0; i < chart->line_count; i++) {
		struct net_buf *buf =
			tx_alloc(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, dashio_to_connection);

		if (buf == NULL) {
			return -ENOMEM;
		}
		int err = tx_send(
			buf, make_chart_send_line_msg(chart, i, buf->data, net_buf_tailroom(buf)));
		if (err != 0) {
			return err;
		}
	}
	return 0;
}

int dashio_send_chart(dashio_chart_control_t *chart)
{
	return send_chart_to(chart, NULL);
}

void dashio_send_chart_status(const dashio_connection_t *dashio_to_connection)
{
	for (uint8_t i = 0; i < dashio_charts.count; i++) {
		if (dashio_charts.count && dashio_charts.charts[i]->line_count) {
			send_chart_to(dashio_charts.charts[i], dashio_to_connection);
		}
	}
}
#endif

int dashio_send_data_msg_n(const dashio_connection_t *dashio_to_connection, const char *data_type,
			   const char *message_type, const char *json, const char *data,
			   size_t data_len)
{
	size_t size = strlen(dashio_device.device_id) + strlen(data_type) + strlen(message_type) +
		      strlen(json) + (data != NULL ? data_len + 1 : 0) + 16;
	struct net_buf *buf = tx_alloc(size, dashio_to_connection);

	if (buf == NULL) {
		return -ENOMEM;
	}
	int len = snprintk(buf->data, net_buf_tailroom(buf), "\t%s\tDATA\t%s\t%s\t%s%s%.*s\n",
			   dashio_device.device_id, data_type, message_type, json,
			   data != NULL ? "\t" : "", data != NULL ? (int)data_len : 0,
			   data != NULL ? data : "");

	return tx_send(buf, (len < 0 || (size_t)len >= net_buf_tailroom(buf)) ? -ENOMEM : len);
}

int dashio_send_data_msg(const dashio_connection_t *dashio_to_connection, const char *data_type,
			 const char *message_type, const char *json, const char *data)
{
	return dashio_send_data_msg_n(dashio_to_connection, data_type, message_type, json, data,
				      data != NULL ? strlen(data) : 0);
}

int dashio_send_data_cfg_get_msg(const dashio_connection_t *dashio_to_connection, const char *json,
				 const char *data)
{
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_DATA, dashio_to_connection);

	if (buf == NULL) {
		return -ENOMEM;
	}
	return tx_send(buf, make_cfg_get_msg(json, data, buf->data, net_buf_tailroom(buf)));
}

#if IS_ENABLED(CONFIG_DASHIO_DATA_OTA)

int dashio_send_ota_status_percent(const dashio_connection_t *dashio_to_connection, float percent)
{
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_SMALL, dashio_to_connection);

	if (buf == NULL) {
		return -ENOMEM;
	}
	return tx_send(buf, make_ota_status_percent_msg(percent, buf->data, net_buf_tailroom(buf)));
}

int dashio_send_ota_status_msg(const dashio_connection_t *dashio_to_connection, const char *status)
{
	struct net_buf *buf = tx_alloc(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, dashio_to_connection);

	if (buf == NULL) {
		return -ENOMEM;
	}
	return tx_send(buf, make_ota_status_msg(status, buf->data, net_buf_tailroom(buf)));
}

int dashio_send_ota_error(const dashio_connection_t *dashio_to_connection,
			  dashio_data_error_code_t ddm_err)
{
	struct net_buf *buf = tx_alloc(DASHIO_MSG_SIZE_SMALL, dashio_to_connection);

	if (buf == NULL) {
		return -ENOMEM;
	}
	return tx_send(buf, make_ota_err_msg(ddm_err, buf->data, net_buf_tailroom(buf)));
}

int dashio_send_ota_svr_upd(const dashio_connection_t *dashio_to_connection, const char *json)
{
	struct net_buf *buf = tx_alloc(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, dashio_to_connection);

	if (buf == NULL) {
		return -ENOMEM;
	}
	return tx_send(buf, make_ota_svr_upd_msg(json, buf->data, net_buf_tailroom(buf)));
}

int dashio_send_ota_svr_info(const dashio_connection_t *dashio_to_connection, const char *json)
{
	struct net_buf *buf = tx_alloc(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, dashio_to_connection);

	if (buf == NULL) {
		return -ENOMEM;
	}
	return tx_send(buf, make_ota_svr_info_msg(json, buf->data, net_buf_tailroom(buf)));
}

int dashio_send_ota_request(const dashio_connection_t *dashio_to_connection, const char *json)
{
	struct net_buf *buf = tx_alloc(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, dashio_to_connection);

	if (buf == NULL) {
		return -ENOMEM;
	}
	return tx_send(buf, make_ota_request_msg(json, buf->data, net_buf_tailroom(buf)));
}

int dashio_send_ota_update(const dashio_connection_t *dashio_to_connection, const char *json)
{
	struct net_buf *buf = tx_alloc(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH, dashio_to_connection);

	if (buf == NULL) {
		return -ENOMEM;
	}
	return tx_send(buf, make_ota_update_msg(json, buf->data, net_buf_tailroom(buf)));
}

#endif
