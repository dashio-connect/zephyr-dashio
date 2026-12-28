/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Writing a connection: what a transport uses to send and receive the Dash protocol.
 *
 * The library's own connections (BLE, TCP, MQTT, LTE, serial, the screen) use this header, and
 * so can one connection from another Zephyr module, the external connection (DASHIO_EXT_CONN).
 * A module's Kconfig selects CONFIG_DASHIO_EXT_CONN, and one of its files defines the connection
 * with DASHIO_EXT_CONN_DEFINE(). docs/api.md, "A connection in another module", has an example.
 *
 * What's here is kept from release to release, apart from the structs' fields. A connection
 * defines the structs with the macros here and uses them through the functions, touching one
 * field only: its parser's dashio_connection, which dashio_conn_ext_init() sets.
 */

#ifndef DASHIO_CONN_H
#define DASHIO_CONN_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/iterable_sections.h>
#include <zephyr/zbus/zbus.h>

#include <dashio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================= The external connection ================================== */

/** The external connection's bit in a message's target mask */
#define DASHIO_EXT_CONN_BIT (1 << DASHIO_EXT_CONN)

/** A connection from another module, as DASHIO_EXT_CONN_DEFINE() defines it */
struct dashio_ext_conn {
	/** Its name in the log and the debug events, e.g. "CAN" */
	const char *name;
	/**
	 * Called once from dashio_init(), after the library's own connections have started. Set up
	 * the connection's parser (dashio_rx_message_init(), dashio_conn_ext_init()) and start its
	 * threads. Return false if it can't start: dashio_init() then logs it and returns false.
	 */
	bool (*init)(void);
	/**
	 * Whether a peer is there, for dashio_connected(DASHIO_EXT_CONN). NULL: always, as for a
	 * bus that can't tell.
	 */
	bool (*connected)(void);
};

/**
 * @brief Define the external connection. At most one per build: a second is a duplicate symbol
 * at link time, and CONFIG_DASHIO_EXT_CONN without one an undefined symbol.
 *
 * @param _name The connection's name, a string
 * @param _init Its init function, bool (*)(void)
 * @param _connected Its connected function, bool (*)(void), or NULL
 */
#define DASHIO_EXT_CONN_DEFINE(_name, _init, _connected)                                           \
	const struct dashio_ext_conn dashio_ext_conn = {                                           \
		.name = (_name), .init = (_init), .connected = (_connected)}

/** The external connection, from DASHIO_EXT_CONN_DEFINE() */
extern const struct dashio_ext_conn dashio_ext_conn;

/** Set @p conn to the external connection, e.g. a parser's (its dashio_connection) */
void dashio_conn_ext_init(dashio_connection_t *conn);

/**
 * @brief The device's ID, as messages to and from the Dash app carry it. Set by dashio_init(), so
 * call this from the connection's init or later.
 */
const char *dashio_device_id(void);

/* ===================================== Sending messages ===================================== */

/*
 * Outbound messages. Each one is a net_buf from the tx pool in dashio_tx_msg_manager.c, holding
 * the message, with where it goes in its user data. The sender publishes it on
 * dashio_outbound_chan, and each transport takes a reference in its queue (DASHIO_TX_QUEUE_DEFINE),
 * sends it from its own thread, then unrefs it. The buffer is freed once every transport is done.
 */
struct dashio_tx_meta {
	dashio_connection_t to; // Target connection, or DASHIO_ALL_CONN
	uint32_t target_mask;   // Connection types to send to
	/*
	 * Tasks between devices (CONFIG_DASHIO_TASK_REMOTE): the message's hop count, 0 for one the
	 * firmware sent, for a connection that carries it to other devices
	 */
	uint8_t hops;
	/*
	 * A command for another device, from a task's send output: "\t<its ID>\t<type>\t<control
	 * ID>[\t<value>]\n", as the app would send it. Only to DASHIO_EXT_CONN. Everything else the
	 * device sends is its own, with its own ID.
	 */
	bool command;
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

/* ==================================== Receiving messages ==================================== */

/* Most tokens in a received message, e.g. "\t<id>\tWIFI\t<country>\t<ssid>\t<password>\n" has 5 */
#define DASHIO_RX_MAX_TOKENS 12

/*
 * A transport's parser for received messages, one per connection. dashio_rx_feed() collects a
 * message's characters in a buffer from the rx slab (CONFIG_DASHIO_RX_BUF_COUNT, shared), splitting
 * it into null-terminated tokens in place, then parses it into completed_msg, whose strings point
 * at the tokens, and hands it to the DCM. The buffer goes back to the slab between messages.
 */
typedef struct {
	char *message;         // From the rx slab, while a message is part received
	size_t message_length; // Characters in message
	char *msg_tokens[DASHIO_RX_MAX_TOKENS]; // The message's tokens, in message
	size_t token_len;                       // Number of tokens
	size_t last_token_start;                // Where the token being received starts
	bool discarding;                        // Dropping a bad message, up to its '\n'
	dashio_rx_msg_t completed_msg;          // The parsed message, while it's handed to the DCM
	dashio_connection_t dashio_connection;  // The connection the parser receives from
	int (*deliver)(const dashio_rx_msg_t *msg); // Takes each message; NULL: the DCM's queue
	bool remote;                                // While dashio_rx_feed_remote() feeds it
	uint8_t hops;                               // Its hop count
	bool encrypted; // Its messages were decrypted: set by the library's BLE and TCP only
} dashio_rx_message_t;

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

/* ======================================= BUS messages ======================================= */

/*
 * The Dash app sets up a secure bus of devices with BUS messages, over the device's usual
 * connections. The connection that runs the bus handles them:
 * "\t<id>\tBUS[\t<subcommand>[\t<argument>...]]\n", the subcommand in msg->control_id (NULL for
 * a bare BUS) and up to DASHIO_BUS_MAX_ARGS arguments in msg->control_data.bus. A message with
 * more is dropped as malformed.
 *
 * The handler runs on the DCM's work queue, and only for a BUS message that came in an ENC
 * message (BLE or TCP with security) or from the Dash server. One in plain text (BLE or TCP
 * without security, serial), or from the external connection itself, is logged and dropped.
 * Without a handler, the device doesn't answer BUS. It replies with dashio_send_to(), to
 * msg->dashio_from_connection, which it can keep for a reply that comes later.
 */

/** A BUS message's handler, as DASHIO_BUS_HANDLER_DEFINE() registers it */
struct dashio_bus_handler {
	void (*handle)(const dashio_rx_msg_t *msg);
};

/**
 * @brief Handle BUS messages. At most one per build: the first is used.
 *
 * @param _name A name for it, unique in the build
 * @param _handle Its function, void (*)(const dashio_rx_msg_t *msg)
 */
#define DASHIO_BUS_HANDLER_DEFINE(_name, _handle)                                                  \
	static const STRUCT_SECTION_ITERABLE(dashio_bus_handler,                                   \
					     dashio_bus_##_name) = {.handle = (_handle)}

/**
 * @brief Send a message to one connection only, e.g. a reply to the one a request came from. Not
 * a broadcast: the device's own messages, "\t<its ID>\t...\n", copied into a buffer from the tx
 * pool. A connection that has closed since drops it.
 *
 * @return 0, -EINVAL without a connection or a message, -ENOMEM with no buffer free
 */
int dashio_send_to(const dashio_connection_t *to, const char *message, size_t length);

/* ================================== Other devices' messages ================================= */

/*
 * Tasks between devices (docs/tasks.md): a connection that carries other devices' messages, such
 * as a bus of Dash devices, passes in their commands and states with their hop counts, and sends
 * the tasks' commands for them (struct dashio_tx_meta's command).
 */

/**
 * @brief As dashio_rx_feed(), for another device's commands to this device's controls, with their
 * hop count: a message's dashio_rx_msg_t says remote and hops, a task's source node gives "remote",
 * and anything but a control's command (BTTN, SLDR, KNOB, TEXT, SLCTR, CLR) is dropped.
 */
int dashio_rx_feed_remote(dashio_rx_message_t *dm, const char *data, size_t len, uint8_t hops);

/** The longest device ID a task can name */
#define DASHIO_REMOTE_DEVICE_ID_LEN 16

/** A control on another device that the tasks want: a remote trigger */
struct dashio_remote_ctrl {
	char device_id[DASHIO_REMOTE_DEVICE_ID_LEN + 1];
	dashio_controls_t control_type;
	char control_id[DASHIO_CONTROL_ID_LEN + 1];
};

#if IS_ENABLED(CONFIG_DASHIO_TASK_REMOTE) || defined(__DOXYGEN__)
/**
 * @brief Another device's state, as it sent it: "\t<its ID>\t<type>\t<control ID>\t<fields>\n",
 * from any thread. A remote trigger's task runs when the state changed and hops is below 4.
 *
 * @return 0, -ENOENT if no task wants it, -EINVAL for a malformed message
 */
int dashio_remote_state(const char *message, size_t len, uint8_t hops);

/**
 * @brief The remote controls the tasks want, so the connection can ask for their states, e.g.
 * when DASHIO_APP_EVT_TASKS_LOADED says the tasks changed.
 *
 * @return How many there are; at most max are written to out
 */
size_t dashio_remote_wanted(struct dashio_remote_ctrl *out, size_t max);
#else
static inline int dashio_remote_state(const char *message, size_t len, uint8_t hops)
{
	ARG_UNUSED(message);
	ARG_UNUSED(len);
	ARG_UNUSED(hops);
	return -ENOTSUP;
}

static inline size_t dashio_remote_wanted(struct dashio_remote_ctrl *out, size_t max)
{
	ARG_UNUSED(out);
	ARG_UNUSED(max);
	return 0;
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_CONN_H */
