/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_H
#define DASHIO_H

#pragma once
#define LIBDASHIO_VERSION "1.0"
#include <dashio_defines.h>
#include <stdbool.h>
#include <dashio_controls.h>
#include <dashio_color.h>

#include <time.h>
#include <stdint.h>
#include <stddef.h>
#ifdef __ZEPHYR__
#include <zephyr/sys/iterable_sections.h>
#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DASHIO_CONTROL_ID_LEN 8 /* The longest control ID, in characters */

#ifdef CONFIG_DASHIO_CHART

#define DASHIO_CHART_MAX_LINE_NAME_LEN 12

typedef enum {
	DASHIO_CHART_LINE_TYPE_DELETE,
	DASHIO_CHART_LINE_TYPE_LINE,
	DASHIO_CHART_LINE_TYPE_BAR,
	DASHIO_CHART_LINE_TYPE_SEGBAR,
	DASHIO_CHART_LINE_TYPE_PEAKBAR
} dashio_chart_line_type_t;

typedef struct {
	char name[DASHIO_CHART_MAX_LINE_NAME_LEN];
	char line_id[DASHIO_CONTROL_ID_LEN + 1];
	dashio_chart_line_type_t line_type;
	dashio_color_t color;
	float data[CONFIG_DASHIO_MAX_NUMBER_CHART_DATA_POINTS];
	uint16_t data_count;
	char axis_side; // 'L' or 'R'
} dashio_chart_line_t;

typedef struct {
	char control_id[DASHIO_CONTROL_ID_LEN + 1];
	dashio_chart_line_t lines[CONFIG_DASHIO_MAX_NUMBER_CHART_LINES];
	uint8_t line_count;
} dashio_chart_control_t;

typedef struct {
	dashio_chart_control_t *charts[CONFIG_DASHIO_CHART_COUNT];
	uint8_t count;
} dashio_chart_registry_t;

/**
 * @brief Initialize a chart control
 *
 * @param chart Pointer to chart control structure
 * @param control_id Control identifier string
 */
void dashio_chart_init(dashio_chart_control_t *chart, const char *control_id);

/**
 * @brief Add a line to the chart
 *
 * @param chart Pointer to chart control structure
 * @param line_id Unique line identifier
 * @param name Line name for display
 * @param line_type Type of line (LINE, BAR, SCATTER)
 * @param color Line color
 * @param axis_side 'L' for left side, 'R' for right side
 * @return int 0 on success, -1 on failure
 */
int dashio_chart_add_line(dashio_chart_control_t *chart, const char *line_id, const char *name,
			  dashio_chart_line_type_t line_type, dashio_color_t color, char axis_side);

/**
 * @brief Add data points to a specific line
 *
 * @param chart Pointer to chart control structure
 * @param line_id Line identifier
 * @param data Array of data points
 * @param count Number of data points
 * @return int 0 on success, -1 on failure
 */
int dashio_chart_add_data(dashio_chart_control_t *chart, const char *line_id, const float *data,
			  uint16_t count);

/**
 * @brief Clear all data from a specific line
 *
 * @param chart Pointer to chart control structure
 * @param line_id Line identifier
 * @return 0 on success, -EINVAL if the chart has no such line
 */
int dashio_chart_clear_line_data(dashio_chart_control_t *chart, const char *line_id);

/**
 * @brief Send a chart's lines to every connection
 *
 * A chart is also sent whenever a Dash app asks for the device's status, so call this after
 * changing its data, for the apps that are already showing it.
 *
 * @param chart Pointer to chart control structure
 * @return 0 on success, negative error code otherwise
 */
int dashio_send_chart(dashio_chart_control_t *chart);

#endif

#ifdef CONFIG_DASHIO_TABLE

#define DASHIO_TABLE_MAX_RAW_NAME_LEN 12
#define DASHIO_TABLE_MAX_ITEM_LEN     16

typedef struct {
	char str_data[DASHIO_TABLE_MAX_ITEM_LEN];
} dashio_row_data_t;

typedef struct {
	char label[DASHIO_TABLE_MAX_RAW_NAME_LEN];
	char units[DASHIO_TABLE_MAX_RAW_NAME_LEN];
	dashio_row_data_t row_data[CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS];
} dashio_table_row_t;

typedef struct {
	char control_id[DASHIO_CONTROL_ID_LEN + 1];
	dashio_table_row_t rows[CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS];
	uint8_t row_count;
	uint8_t number_data_columns;
} dashio_table_control_t;

typedef struct {
	dashio_table_control_t *tables[CONFIG_DASHIO_TABLE_COUNT];
	uint8_t count;
} dashio_table_registry_t;

/**
 * @brief Add a row definition to the table
 *
 * Adds a new row with optional label and units. This defines the row structure
 * but does not add data. Use dashio_table_add_data() to populate row data.
 *
 * @param table Pointer to the table control
 * @param label Row label (optional, can be NULL)
 * @param units Units for this row (optional, can be NULL)
 *
 * @return The row index of the inserted row on success
 * @return -error if table is NULL or maximum row count exceeded
 *
 * @note Maximum rows limited by CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS
 * @note label and units are truncated to DASHIO_TABLE_MAX_RAW_NAME_LEN
 */
int dashio_table_add_row(dashio_table_control_t *table, const char *label, const char *units);

/**
 * @brief Initialize a table control
 *
 * Initializes a table control with the specified control ID and registers it
 * with the DashIO library. The table must be statically allocated and will be
 * zero-initialized by the compiler.
 *
 * @param table Pointer to the table control structure
 * @param control_id Unique identifier for this table control (max DASHIO_CONTROL_ID_LEN chars)
 * @param number_data_columns The number of data columns
 *
 * @note control_id will be sanitized to remove invalid characters
 * @note Table must be statically or globally allocated
 * @note number_data_columns is at most CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS
 */
void dashio_table_init(dashio_table_control_t *table, const char *control_id,
		       uint8_t number_data_columns);

/**
 * @brief Add data to a specific table cell
 *
 * Sets the data for a specific cell in the table at the given row and column index.
 *
 * @param table Pointer to the table control
 * @param row_indx Row index (0-based)
 * @param column_index Column index (0-based)
 * @param data Data string to copy into the cell
 *
 * @return 0 on success
 * @return -EINVAL if table or data is NULL, or the row or column is out of range
 *
 * @note data is truncated to DASHIO_TABLE_MAX_ITEM_LEN bytes
 * @note A row past the table's last is added, without a label
 */
int dashio_table_add_data(dashio_table_control_t *table, uint8_t row_indx, uint8_t column_index,
			  const char *data);

/**
 * @brief Add integer data to a specific table cell
 *
 * Convenience function that converts an integer to a string and adds it to
 * the specified table cell.
 *
 * @param table Pointer to the table control
 * @param row_indx Row index (0-based)
 * @param column_index Column index (0-based)
 * @param data Integer value to add to the cell
 *
 * @return 0 on success
 * @return -EINVAL if table is NULL or the row or column is out of range
 *
 * @note Integer is converted to string format before storage
 * @note Result is truncated to DASHIO_TABLE_MAX_ITEM_LEN bytes
 */
int dashio_table_add_data_int(dashio_table_control_t *table, uint8_t row_indx, uint8_t column_index,
			      int data);

/**
 * @brief Add floating-point data to a specific table cell
 *
 * Convenience function that converts a float to a string and adds it to
 * the specified table cell.
 *
 * @param table Pointer to the table control
 * @param row_indx Row index (0-based)
 * @param column_index Column index (0-based)
 * @param data Float value to add to the cell
 *
 * @return 0 on success
 * @return -EINVAL if table is NULL or the row or column is out of range
 *
 * @note Float is converted to string format before storage
 * @note Default formatting is used for float-to-string conversion
 * @note Result is truncated to DASHIO_TABLE_MAX_ITEM_LEN bytes
 */
int dashio_table_add_data_float(dashio_table_control_t *table, uint8_t row_indx,
				uint8_t column_index, float data);

/**
 * @brief Clear all data from a specific row
 *
 * Removes all column data from the specified row while preserving the row
 * definition (label and units).
 *
 * @param table Pointer to the table control
 * @param row_indx Row index to clear (0-based)
 *
 * @return 0 on success, -EINVAL if table is NULL or the row is out of range
 *
 * @note Row label and units are preserved
 */
int dashio_table_clear_row_data(dashio_table_control_t *table, uint8_t row_indx);

/**
 * @brief Clear every row's cells
 *
 * Empties the cells of every row, keeping the rows, their labels and units.
 *
 * @param table Pointer to the table control
 * @param row_indx Unused
 *
 * @return 0 on success, -EINVAL if table is NULL
 */
int dashio_table_clear_all_data(dashio_table_control_t *table, uint8_t row_indx);

/**
 * @brief Send a table's rows to every connection
 *
 * A table is also sent whenever a Dash app asks for the device's status, so call this after
 * changing its data, for the apps that are already showing it.
 *
 * @param table Pointer to the table control
 * @return 0 on success, negative error code otherwise
 */
int dashio_send_table(dashio_table_control_t *table);

#endif

typedef enum {
	DASHIO_TCP_CONN,
	DASHIO_BLE_PERIPHERAL_CONN,
	DASHIO_MQTT_CONN, /**< The Dash server, over WiFi (or Ethernet) */
	DASHIO_LTE_CONN,  /**< The Dash server, through an LTE modem */
	DASHIO_SERIAL_CONN,
	DASHIO_DISPLAY_CONN, /**< The device's own screen (CONFIG_DASHIO_DISPLAY) */
	DASHIO_EXT_CONN,     /**< A connection from another module (CONFIG_DASHIO_EXT_CONN) */
	DASHIO_ALL_CONN
} dashio_connection_type;

typedef enum {
	DASHIO_MQTT_MSG_NONE,
	DASHIO_MQTT_MSG_DATA,
	DASHIO_MQTT_MSG_ALARM,
	DASHIO_MQTT_MSG_ANNOUNCE
} dashio_dash_msg_type;

typedef enum {
	DASHIO_BUTTON_ON,
	DASHIO_BUTTON_OFF,
	DASHIO_BUTTON_FLASH
} dashio_button_state;

typedef enum {
	DASHIO_ICON_NONE,
	DASHIO_ICON_DOT,
	DASHIO_ICON_UP,
	DASHIO_ICON_DOWN,
	DASHIO_ICON_LEFT,
	DASHIO_ICON_RIGHT,
	DASHIO_ICON_UP_LEFT,
	DASHIO_ICON_DOWN_LEFT,
	DASHIO_ICON_DOWN_RIGHT,
	DASHIO_ICON_UP_RIGHT,
	DASHIO_ICON_LEFT_DOUBLE,
	DASHIO_ICON_RIGHT_DOUBLE,
	DASHIO_ICON_BEGINNING,
	DASHIO_ICON_END,
	DASHIO_ICON_PAUSE,
	DASHIO_ICON_STOP,
	DASHIO_ICON_PLAY,
	DASHIO_ICON_COG,
	DASHIO_ICON_LIGHT_BULB,
	DASHIO_ICON_SPOTLIGHT,
	DASHIO_ICON_ON_OFF,
	DASHIO_ICON_REFRESH,
	DASHIO_ICON_TRASH,
	DASHIO_ICON_MUSIC,
	DASHIO_ICON_SOUND,
	DASHIO_ICON_SOUND_OFF,
	DASHIO_ICON_BELL,
	DASHIO_ICON_BELL_OFF,
	DASHIO_ICON_ATTENTION_1,
	DASHIO_ICON_ATTENTION_2,
	DASHIO_ICON_CIRCLE,
	DASHIO_ICON_SQUARE,
	DASHIO_ICON_TRIANGLE,
	DASHIO_ICON_TICK,
	DASHIO_ICON_CROSS,
	DASHIO_ICON_MAIL,
	DASHIO_ICON_BOAT,
	DASHIO_ICON_SAILBOAT,
	DASHIO_ICON_CAR,
	DASHIO_ICON_BRIGHTNESS,
	DASHIO_ICON_TEMPERATURE,
	DASHIO_ICON_CLOUD,
	DASHIO_ICON_WEATHER,
	DASHIO_ICON_LIGHTNING,
	DASHIO_ICON_DOOR_OPEN,
	DASHIO_ICON_DOOR_CLOSED,
	DASHIO_ICON_BEDROOM,
	DASHIO_ICON_GARAGE,
	DASHIO_ICON_HOUSE,
	DASHIO_ICON_LED,
	DASHIO_ICON_PADLOCK,
	DASHIO_ICON_PROPELLER_1,
	DASHIO_ICON_PROPELLER_2,
	DASHIO_ICON_FAN,
	DASHIO_ICON_MENU,
	DASHIO_ICON_ZOOM_IN,
	DASHIO_ICON_ZOOM_OUT,
	DASHIO_ICON_RIGHT_DOUBLE_2,
	DASHIO_ICON_LOCATION,
	DASHIO_ICON_DIRECTION,
	DASHIO_ICON_SWITCH,
	DASHIO_ICON_GROUP,
	DASHIO_ICON_EVENT_LOG
} dashio_icon;

typedef struct {
	dashio_connection_type connection;
	union {
		uint16_t ble_connection_handle;     // BLE connections
		int tcp_socket_fd;                  // TCP connections
		dashio_dash_msg_type dash_msg_type; // DASH MQTT connections
		uint8_t serial_port;                // serial connections
		uint32_t generic_id;                // Generic fallback
	} connection_id;
} dashio_connection_t;

typedef struct {
	char *req_id;
	time_t from_time;
} dashio_dsm_request_msg_t;

typedef struct {
	char *req_id;
	uint8_t screen_width;
} dashio_cfg_request_msg_t;

typedef struct {
	char *credential;
	char *password;
	char *country_code; // only used for wifi
} dashio_credentials_t;

typedef struct dashio_data_msg {
	dashio_controls_t data_type;
	char *data_type_str; // The identifier as received, e.g. "CRT", for one the device doesn't know
	dashio_controls_t data_message_type;
	char *json_str;
	dashio_connection_t dash_connection;
	uint8_t *payload;   // OTA: the decoded chunk; CRT: struct dashio_crt_msg. Owned by the
	                    // message (dashio_rx_msg_release())
	size_t payload_len; // Its length in bytes
} dashio_data_msg_t;

/* BLE security (CONFIG_DASHIO_BLE_SECURITY) */
typedef struct {
	char *nonce;      // The app's nonce, base64; NULL for a plain CONNECT
	char *public_key; // The app's X25519 public key, base64
} dashio_sec_connect_msg_t;

typedef struct {
	char *kind;  // "TAG" from the app, "KEY" from the Dash server
	char *value; // The confirmation tag, or the S2 key
} dashio_sec_msg_t;

typedef struct {
	char *counter;
	char *gcm_tag;
	char *cipher; // Base64, empty for an empty message
} dashio_enc_msg_t;

/** The most arguments a BUS message has after its subcommand */
#define DASHIO_BUS_MAX_ARGS 3

/* BUS [<subcommand> [<argument>...]]: the subcommand is the message's control_id, NULL for none */
typedef struct {
	char *args[DASHIO_BUS_MAX_ARGS]; // e.g. ADMIT's device ID and password
	uint8_t argc;                    // How many there are
} dashio_bus_msg_t;

/** The most arguments a TMR message has after its subcommand */
#define DASHIO_TMR_MAX_ARGS 4

/* TMR [<subcommand> [<argument>...]]: the clock's entries; the subcommand is the control_id */
typedef struct {
	char *args[DASHIO_TMR_MAX_ARGS]; // e.g. SET's entry, AT, time and days
	uint8_t argc;
} dashio_tmr_msg_t;

/* A provisioning setting from the Dash app, e.g. PROV GNSS ONE 30; all NULL when it opens the menu */
typedef struct {
	char *setting; // BBE, PLMN, APN, GNSS or FLMD
	char *value;
	char *value2; // GNSS's interval; NULL otherwise
} dashio_prov_msg_t;

typedef struct {
	uint64_t device_id_hash;  // Device_id hash
	uint64_t control_id_hash; // control_id hash
	char *control_id;         // The control's ID, e.g. "SLDR"; NULL for messages without one
	dashio_controls_t control_type;
	dashio_connection_t dashio_from_connection;
	bool remote;  // From another Dash device, not an app (tasks between devices)
	uint8_t hops; // Its hop count; 0 from an app
	bool encrypted; // It came in an ENC message, over BLE or TCP with security
	union {
		dashio_dsm_request_msg_t dsm_request; // LOG, TGRPH, MAP, CLK
		dashio_cfg_request_msg_t cfg_request; // CFG
		dashio_credentials_t credentials;     // DASHIO, WIFI
		dashio_data_msg_t dashio_data;        // DATA
		float rx_float_value;                 // KNOB, SLDR
		char *text;                           // TEXT, CLR, NAME; BTTN: ON, OFF, NULL
		int rx_int_value;                     // SLCTR
		dashio_sec_connect_msg_t sec_connect; // CONNECT
		dashio_sec_msg_t sec;                 // SEC
		dashio_enc_msg_t enc;                 // ENC
		dashio_prov_msg_t prov;               // PROV
		dashio_bus_msg_t bus;                 // BUS
		dashio_tmr_msg_t tmr;                 // TMR
	} control_data;
} dashio_rx_msg_t;

/**
 * @brief Events for the application, published on the zbus channel dashio_app_event_chan.
 *
 * Observe the channel to follow connections and changes the Dash app makes, e.g.
 * @code
 * static void dashio_events(const struct zbus_channel *chan)
 * {
 *	const struct dashio_app_event_msg *evt = zbus_chan_const_msg(chan);
 *
 *	if (evt->event == DASHIO_APP_EVT_MQTT_CONNECTED) { ... }
 * }
 * ZBUS_LISTENER_DEFINE(dashio_events_listener, dashio_events);
 * ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, dashio_events_listener, 0);
 * @endcode
 * A listener runs in the thread that publishes the event, which may be the Bluetooth stack's, so
 * it must be quick and must not block. Use a ZBUS_SUBSCRIBER or ZBUS_MSG_SUBSCRIBER with a thread
 * of its own for anything longer.
 */
enum dashio_app_event {
	DASHIO_APP_EVT_BLE_CONNECTED,     /**< A phone connected over BLE; conn says which */
	DASHIO_APP_EVT_BLE_DISCONNECTED,  /**< It disconnected */
	DASHIO_APP_EVT_BLE_AUTHENTICATED, /**< It completed the BLE security handshake */
	DASHIO_APP_EVT_TCP_CONNECTED,     /**< An app connected over TCP; conn says which */
	DASHIO_APP_EVT_TCP_DISCONNECTED,  /**< It disconnected */
	DASHIO_APP_EVT_TCP_AUTHENTICATED, /**< It completed the TCP security handshake */
	DASHIO_APP_EVT_NETWORK_UP,        /**< The device has an IP address */
	DASHIO_APP_EVT_NETWORK_DOWN,      /**< It lost its network connection */
	DASHIO_APP_EVT_WIFI_CONNECT_FAILED, /**< A WiFi connection attempt failed; value: enum
					     *   wifi_conn_status, e.g. WIFI_STATUS_CONN_WRONG_PASSWORD,
					     *   or a negative error if the request was refused */
	DASHIO_APP_EVT_MQTT_CONNECTED,    /**< Connected to the Dash server over WiFi (MQTT) */
	DASHIO_APP_EVT_MQTT_DISCONNECTED, /**< Disconnected from it */
	DASHIO_APP_EVT_LTE_CONNECTED,     /**< Connected to the Dash server over LTE */
	DASHIO_APP_EVT_LTE_DISCONNECTED,  /**< Disconnected from it; value: 0 powered down, -ENETDOWN,
					    *   -ECONNRESET */
	DASHIO_APP_EVT_LTE_REGISTERED,    /**< The modem registered on the network; value: RSSI in dBm, 0 unknown */
	DASHIO_APP_EVT_LTE_REGISTRATION_LOST, /**< It lost the network */
	DASHIO_APP_EVT_LTE_POWERED_DOWN,  /**< The modem powered down; value: 0, -EACCES (a permanent
					    *   reject), or another negative error */
	DASHIO_APP_EVT_LTE_ERROR,         /**< LTE can't run; value: -ENODEV no modem, or the wrong one */
	DASHIO_APP_EVT_LTE_SIGNAL_POOR,   /**< Poor signal holds back the connection to the Dash
					    *   server, staying registered; value: seconds until the
					    *   next check */
	DASHIO_APP_EVT_LTE_PSM,           /**< LTE turned off has left the modem asleep in PSM, still
					    *   registered, in place of powering it down
					    *   (dashio_lte_set_off_time()); value: the TAU the network
					    *   granted, in seconds */
	DASHIO_APP_EVT_SERVER_APP_ACTIVE, /**< A Dash app is watching through the Dash server; conn: the transport */
	DASHIO_APP_EVT_SERVER_APP_INACTIVE, /**< None has been, for CONFIG_DASHIO_MQTT_APP_TIMEOUT */
	DASHIO_APP_EVT_SERVER_LOGIN_REFUSED, /**< The Dash server refused the login; conn: the
					      *   transport; value: the CONNACK code, 0 unknown */
	DASHIO_APP_EVT_SAF_ENDED,         /**< Store and forward: the Dash server's held commands
					    *   have been handled, one per connection to it with SAF in
					    *   a layout; conn: the transport; value: 0, -ETIMEDOUT or
					    *   -ENOTCONN */
	DASHIO_APP_EVT_CLOCK_SET,         /**< The clock was set; value: UTC seconds; conn: from where */
	DASHIO_APP_EVT_DEVICE_NAME_SET,   /**< The Dash app renamed the device: see dashio_device_name() */
	DASHIO_APP_EVT_WIFI_LOGIN_SET,    /**< The Dash app set the WiFi credentials */
	DASHIO_APP_EVT_DASH_LOGIN_SET,    /**< The Dash app set the Dash server credentials; value: 1 for a different account */
	DASHIO_APP_EVT_PROV_SET,          /**< The Dash app changed a setting; value: enum dashio_prov_setting */
	DASHIO_APP_EVT_GNSS_FIX,          /**< A GNSS fix (CONFIG_DASHIO_LTE): see dashio_gnss_last_fix() */
	DASHIO_APP_EVT_GNSS_FIX_FAILED,   /**< A fix from dashio_gnss_fix_request() didn't come;
					    *   value: -ETIMEDOUT */
	DASHIO_APP_EVT_BLE_KEY_CONFIRMED, /**< The Dash server confirmed a new S2 key (BLE and TCP) */
	DASHIO_APP_EVT_OTA_STARTED,       /**< A firmware update started downloading */
	DASHIO_APP_EVT_OTA_ENDED,         /**< It stopped without installing; value: -ETIMEDOUT, -ECANCELED or -EIO */
	DASHIO_APP_EVT_OTA_CONFIRMED,     /**< A new firmware was confirmed: MCUboot keeps it */
	DASHIO_APP_EVT_STORE_UPLOAD_ENDED, /**< An upload of stored values ended: one per connection
					    *   to the Dash server, and one per upload while it stays
					    *   connected; value: 0, or a negative error */
	DASHIO_APP_EVT_STORE_DATA_LOST,   /**< Stored values not yet uploaded were overwritten;
					    *   value: the first one's UTC seconds */
	DASHIO_APP_EVT_STORE_CLOCK_BEHIND, /**< Values are refused: the clock is before the newest
					    *   stored; value: its UTC seconds */
	DASHIO_APP_EVT_REBOOTING,         /**< About to reboot; value: enum dashio_reboot_reason */
	DASHIO_APP_EVT_CERT_INSTALLED,    /**< A certificate for the Dash server was installed;
					    *   value: the state now (enum dashio_cert_state) */
	DASHIO_APP_EVT_CERT_REFUSED,      /**< The Dash server wouldn't sign the device's request;
					    *   value: the error code (410 to 413) */
	DASHIO_APP_EVT_INSTALLATION_SET,  /**< The device joined, moved, went back or left an
					    *   installation; value: enum dashio_ins_change. It
					    *   reconnects under the new prefix. */
	DASHIO_APP_EVT_INSTALLATION_STATUS, /**< The Dash server answered the role report; value:
					      *   enum dashio_ins_status */
	DASHIO_APP_EVT_NFC_READ,          /**< A phone read the NFC tag (CONFIG_DASHIO_NFC): one
					    *   is held to the device */
	DASHIO_APP_EVT_SCREEN_OFF,        /**< The device's screen went off, untouched for
					    *   CONFIG_DASHIO_DISPLAY_OFF_SECONDS; conn: the display */
	DASHIO_APP_EVT_SCREEN_ON,         /**< A touch woke it; conn: the display */
	DASHIO_APP_EVT_TASKS_LOADED,      /**< The device's tasks were loaded, at start or from
					   *   the app (CONFIG_DASHIO_TASKS); a connection to other
					   *   devices asks dashio_remote_wanted() again */
};

/**
 * @brief Whether a firmware update is downloading.
 *
 * From DASHIO_APP_EVT_OTA_STARTED until the device reboots into the new firmware, or
 * DASHIO_APP_EVT_OTA_ENDED. Writing flash is slow, so meanwhile nothing is sent to all
 * connections: a control's dashio_send_*() stores its state and returns -EBUSY (the next send
 * goes, even if unchanged), and other sends (time graphs, logs, tables...) fail. Replies to the
 * Dash app still go. The application should pause its own work too.
 *
 * An update from the Dash server whose chunks stop, as when the connection drops, is still in
 * progress for 5 minutes or more while the device waits to carry on; sends go as usual meanwhile.
 */
bool dashio_ota_in_progress(void);

/**
 * @brief Whether the running firmware is a new one MCUboot hasn't been told to keep.
 *
 * Until it's confirmed, the next restart puts the old firmware back. The library confirms it in
 * dashio_init(), or CONFIG_DASHIO_OTA_CONFIRM_DELAY seconds after boot, or leaves it to
 * dashio_ota_confirm() with CONFIG_DASHIO_OTA_CONFIRM_BY_APP.
 */
bool dashio_ota_pending(void);

/**
 * @brief Keep the running firmware, e.g. once the application's checks pass.
 *
 * Publishes DASHIO_APP_EVT_OTA_CONFIRMED when it confirms a new firmware.
 *
 * @return 0 (also when there's nothing to confirm), -EIO if MCUboot's flag couldn't be written,
 *         or -ENOTSUP without CONFIG_DASHIO_DATA_OTA
 */
int dashio_ota_confirm(void);

/** Why the device is about to reboot, in DASHIO_APP_EVT_REBOOTING's value */
enum dashio_reboot_reason {
	DASHIO_REBOOT_APP_REQUEST, /**< The Dash app asked for a reset (CONFIG_DASHIO_APP_RESET) */
	DASHIO_REBOOT_OTA,         /**< To install a firmware update */
	DASHIO_REBOOT_FACTORY_RESET, /**< After erasing everything stored (dashio_factory_reset())
				      */
};

/** An event for the application */
struct dashio_app_event_msg {
	enum dashio_app_event event;
	dashio_connection_t conn; /**< The connection it concerns, or DASHIO_ALL_CONN */
	int64_t value;            /**< Depends on the event; 0 if it has none */
};

#ifdef __ZEPHYR__
#include <zephyr/zbus/zbus.h>
ZBUS_CHAN_DECLARE(dashio_app_event_chan);
#endif

/**
 * @brief Turn BLE on or off.
 *
 * Off stops advertising and disconnects every phone; on starts advertising again. BLE is on after
 * dashio_init(). The Bluetooth stack stays enabled.
 *
 * @return 0, or a negative error; -ENOTSUP without CONFIG_DASHIO_BLE
 */
int dashio_ble_enable(bool enable);

/**
 * @brief Turn the TCP server on or off.
 *
 * Off closes the listening socket and every client within a second; on opens it again. TCP is
 * on after dashio_init().
 *
 * @return 0, or -ENOTSUP without CONFIG_DASHIO_TCP
 */
int dashio_tcp_enable(bool enable);

/**
 * @brief Turn the serial connection on or off.
 *
 * Off ignores what the host sends and sends it nothing; on takes it up again. Serial is on after
 * dashio_init(), and isn't a radio, so flight mode leaves it on.
 *
 * @return 0, or -ENOTSUP without CONFIG_DASHIO_SERIAL
 */
int dashio_serial_enable(bool enable);

/**
 * @brief Turn the connection to the Dash server over WiFi (MQTT) on or off.
 *
 * Off disconnects within a second and stays disconnected; on connects again once the network is
 * up. Messages sent while it's off aren't sent to the server. Only one Dash server connection,
 * MQTT or LTE, is on at a time: dashio_init() turns on CONFIG_DASHIO_DASH_SERVER_DEFAULT's.
 *
 * @return 0, -EBUSY while LTE is on or still disconnecting, or -ENOTSUP without
 *         CONFIG_DASHIO_MQTT
 */
int dashio_mqtt_enable(bool enable);

/**
 * @brief Turn the connection to the Dash server over LTE on or off.
 *
 * Off says OFFLINE, disconnects and powers the modem down; on powers it up, registers and
 * connects. Only one Dash server connection, MQTT or LTE, is on at a time: dashio_init() turns on
 * CONFIG_DASHIO_DASH_SERVER_DEFAULT's.
 *
 * @return 0, -EBUSY while MQTT is on or still disconnecting, or -ENOTSUP without
 *         CONFIG_DASHIO_LTE
 */
int dashio_lte_enable(bool enable);

/**
 * @brief Say how long LTE stays off between connections, so the modem can sleep in between.
 *
 * For a device that turns LTE on now and then (dashio_lte_enable()). With an EG800G and
 * CONFIG_DASHIO_EG800G_PSM, an off time above 0 and below CONFIG_DASHIO_EG800G_PSM_MAX_OFF_S asks
 * the network for power save (PSM) with a periodic TAU of the off time plus 2 minutes. Turning LTE
 * off then leaves the modem asleep and still registered, in place of powering it down
 * (DASHIO_APP_EVT_LTE_PSM), when MQTT connected this time and the network granted a TAU that long.
 * The next dashio_lte_enable(true) wakes it, and it connects without attaching again. Otherwise it
 * powers down as before. A SIM7672 always powers down.
 *
 * The request goes with the attach, so call this before dashio_init() or straight after it (e.g.
 * once it has loaded your settings): the modem asks a few seconds into its start-up. A change
 * later is sent once the modem is registered, and used from the next TAU.
 *
 * @param max_off_s The longest LTE stays off between connections, in seconds, with any random
 *                  delay in your schedule included; 0 (the default) for no power save.
 * @return 0, or -ENOTSUP without CONFIG_DASHIO_LTE
 */
int dashio_lte_set_off_time(uint32_t max_off_s);

/**
 * @brief Try LTE again now, after the network refused the SIM, subscription, APN or PLMN.
 *
 * After such a refusal the modem powers down (DASHIO_APP_EVT_LTE_POWERED_DOWN with -EACCES) and
 * waits about a day before trying again; a new APN or PLMN from the Dash app ends the wait. This
 * ends it too, e.g. from an installer's button once the SIM is sorted, and starts the modem if
 * LTE is on (dashio_lte_enable()).
 *
 * @return 0, or -ENOTSUP without CONFIG_DASHIO_LTE
 */
int dashio_lte_retry_now(void);

/**
 * @brief Turn WiFi on or off.
 *
 * Off disconnects and stops reconnecting; on connects with the credentials the Dash app stored,
 * and reconnects if the connection drops. WiFi is on after dashio_init().
 *
 * @return 0, or a negative error; -ENOTSUP without CONFIG_DASHIO_WIFI
 */
int dashio_wifi_enable(bool enable);

/**
 * @brief Whether WiFi credentials are stored, e.g. to show that the device needs setting up.
 *
 * The Dash app stores them (CONFIG_DASHIO_APP_SET_WIFI). Says nothing about whether they work:
 * see DASHIO_APP_EVT_WIFI_CONNECT_FAILED.
 *
 * @return true if an SSID and password are stored; false without CONFIG_DASHIO_APP_SET_WIFI
 */
bool dashio_wifi_configured(void);

/**
 * @brief The WiFi signal strength.
 *
 * @param rssi_dbm Set to the RSSI in dBm
 *
 * @return 0, -ENOTCONN while not connected to an access point, -ENODEV or -EIO if the interface
 *         can't say, or -ENOTSUP without CONFIG_DASHIO_WIFI
 */
int dashio_wifi_rssi(int *rssi_dbm);

/**
 * @brief Erase everything the device has stored, and reboot.
 *
 * Erases the settings partition (the device name, layouts, the WiFi and Dash credentials, S2 BLE
 * keys and Bluetooth bonds) and the storage manager's data, then reboots. The Dash app can ask for
 * this with CONFIG_DASHIO_APP_FACTORY_RESET; an application can call it, e.g. on a long button
 * press. DASHIO_APP_EVT_REBOOTING is published first.
 *
 * @return Only if the erase fails; the device still reboots
 */
int dashio_factory_reset(void);

/**
 * @brief Whether the clock has the time
 *
 * True once it's been set: by the Dash server (each time MQTT connects), by the Dash app, by
 * dashio_clock_set(), or at startup from the board's hardware RTC (CONFIG_DASHIO_RTC). Time graph
 * points, the time on event log entries, and the storage manager need it.
 */
bool dashio_clock_valid(void);

/**
 * @brief Set the clock, e.g. from GNSS or the application's own RTC
 *
 * Sets the system clock (SYS_CLOCK_REALTIME) and the board's hardware RTC (CONFIG_DASHIO_RTC),
 * and publishes DASHIO_APP_EVT_CLOCK_SET. The Dash server still sets it each time MQTT connects.
 *
 * @param utc Seconds since 1970-01-01 UTC
 *
 * @return 0, -EINVAL for a time before November 2023, or the error setting the system clock
 */
int dashio_clock_set(time_t utc);

/**
 * @brief Where the clock's time came from, from the worst to the best
 *
 * A connection that shares the time between devices (a bus) ranks it by its source. It sets the
 * clock from another device with DASHIO_CLOCK_SOURCE_DEVICE, the lowest, which it serves only when
 * no device has the time first-hand.
 */
enum dashio_clock_source {
	DASHIO_CLOCK_SOURCE_NONE = 0, /**< Not set */
	DASHIO_CLOCK_SOURCE_DEVICE,   /**< Another device, e.g. over a bus */
	DASHIO_CLOCK_SOURCE_RTC,      /**< The board's hardware RTC, read at startup */
	DASHIO_CLOCK_SOURCE_FIRMWARE, /**< The application, from a source it doesn't name */
	DASHIO_CLOCK_SOURCE_APP,      /**< The Dash app (CLK, the phone's time) */
	DASHIO_CLOCK_SOURCE_SERVER,   /**< The Dash server (CLK, each time MQTT connects) */
	DASHIO_CLOCK_SOURCE_GNSS,     /**< GNSS */
};

/**
 * @brief Set the clock, to a fraction of a second, saying where the time came from
 *
 * As dashio_clock_set(), which is this with DASHIO_CLOCK_SOURCE_FIRMWARE and no fraction.
 *
 * @param utc    The time since 1970-01-01 UTC; tv_nsec from 0 to 999999999
 * @param source Where it came from, not DASHIO_CLOCK_SOURCE_NONE
 *
 * @return 0, -EINVAL for a time before November 2023, a bad tv_nsec or no source, or the error
 *         setting the system clock
 */
int dashio_clock_set_from(const struct timespec *utc, enum dashio_clock_source source);

/** @brief Where the clock's time last came from: DASHIO_CLOCK_SOURCE_NONE until it's set */
enum dashio_clock_source dashio_clock_source(void);

/** @brief Whether the device has a usable IP connection, on any interface */
bool dashio_network_up(void);

/**
 * @brief Whether anything is connected over a connection type.
 *
 * @param type DASHIO_BLE_PERIPHERAL_CONN: a phone over BLE; DASHIO_TCP_CONN: an app over TCP;
 *             DASHIO_MQTT_CONN: the Dash server over WiFi; DASHIO_LTE_CONN: the Dash server over
 *             LTE; DASHIO_SERIAL_CONN: the serial connection is on (a UART can't tell whether a
 *             host is there); DASHIO_EXT_CONN: as the module's connection says.
 */
bool dashio_connected(dashio_connection_type type);

/**
 * @brief Whether a Dash app is watching the device through the Dash server.
 *
 * True from a CONNECT or WHO received from the Dash server (over MQTT or LTE) until
 * CONFIG_DASHIO_MQTT_APP_TIMEOUT seconds pass without another, or the server connection drops.
 * While it's false, control updates sent to all connections aren't sent to the server. With the
 * timeout 0, true whenever connected to the Dash server.
 */
bool dashio_server_app_active(void);

/** A setting the Dash app changes in its provisioning menu, in DASHIO_APP_EVT_PROV_SET's value */
enum dashio_prov_setting {
	DASHIO_PROV_BLE_BUTTON,  /**< BLE Button Enable (CONFIG_DASHIO_APP_SET_BLE_BUTTON) */
	DASHIO_PROV_LTE_PLMN,    /**< LTE PLMN (CONFIG_DASHIO_APP_SET_LTE) */
	DASHIO_PROV_LTE_APN,     /**< LTE APN (CONFIG_DASHIO_APP_SET_LTE) */
	DASHIO_PROV_GNSS,        /**< GNSS mode and interval (CONFIG_DASHIO_APP_SET_GNSS) */
	DASHIO_PROV_FLIGHT_MODE, /**< Flight mode (CONFIG_DASHIO_APP_SET_FLIGHT_MODE) */
};

/** The GNSS mode set in the Dash app */
enum dashio_gnss_mode {
	DASHIO_GNSS_OFF,
	DASHIO_GNSS_ONE_SHOT,
	DASHIO_GNSS_CONTINUOUS,
};

/** @brief Whether BLE Button Enable is on: BLE only runs after the BLE button is pressed */
bool dashio_prov_ble_button(void);

/**
 * @brief The LTE PLMN and APN set in the Dash app; "" if not set
 *
 * @return 0, or -ENOTSUP without CONFIG_DASHIO_APP_SET_LTE
 */
int dashio_prov_lte(char *plmn, size_t plmn_size, char *apn, size_t apn_size);

/** @brief The GNSS mode and interval (seconds) set in the Dash app; off and 0 if not set */
void dashio_prov_gnss(enum dashio_gnss_mode *mode, uint32_t *interval_s);

/** A GNSS fix, from the LTE modem's GNSS (CONFIG_DASHIO_LTE) */
struct dashio_gnss_fix {
	double latitude;   /**< Degrees, negative south */
	double longitude;  /**< Degrees, negative west */
	double altitude;   /**< Metres above mean sea level */
	double speed;      /**< Knots, over ground */
	double course;     /**< Degrees */
	double hdop;       /**< Horizontal dilution of precision; 0 if not known */
	int64_t uptime_ms; /**< k_uptime_get() when it arrived */
	int64_t utc;       /**< The fix's UTC seconds, from the GNSS; 0 if it gave no date */
};

/**
 * @brief The last GNSS fix
 *
 * @return 0, -ENODATA before the first fix, or -ENOTSUP without CONFIG_DASHIO_LTE
 */
int dashio_gnss_last_fix(struct dashio_gnss_fix *fix);

/**
 * @brief Take one GNSS fix, with LTE on or off
 *
 * For a device that wants its position now and then without keeping LTE on for it. The GNSS runs
 * until a fix with an HDOP of at most CONFIG_DASHIO_GNSS_FIX_HDOP comes, or for timeout_s, then
 * goes off. The best fix it saw is then the last fix: DASHIO_APP_EVT_GNSS_FIX, and with
 * CONFIG_DASHIO_GNSS_MAP_ID the Map and the store, as for any fix. With none,
 * DASHIO_APP_EVT_GNSS_FIX_FAILED. The fixes on the way aren't sent anywhere.
 *
 * An EG800G's LC76G runs with the modem off, on its own supply. A SIM7672's GNSS works only while
 * the modem runs. The GNSS mode (CONFIG_DASHIO_GNSS_MODE_*, or the app's) must be off. Starting the
 * GNSS can take a few seconds: call it from a thread, not the system work queue.
 *
 * @param timeout_s The longest the GNSS runs, in seconds
 * @return 0 when started; -EINVAL for a timeout of 0; -EALREADY while one runs; -EBUSY when the
 *         GNSS mode isn't off; -EAGAIN when the modem isn't set up, or its GNSS needs LTE and LTE
 *         isn't running; -ENOTSUP without CONFIG_DASHIO_LTE
 */
int dashio_gnss_fix_request(uint32_t timeout_s);

/** @brief Whether flight mode is on */
bool dashio_flight_mode(void);

/**
 * @brief Turn flight mode on or off, and save it
 *
 * With CONFIG_DASHIO_FLIGHT_MODE_RADIOS_OFF, flight mode turns WiFi (and so MQTT and TCP) and BLE
 * off; off again, they're back on (BLE only once the BLE button is pressed, with BLE Button Enable
 * on). Publishes DASHIO_APP_EVT_PROV_SET. The application's way out of flight mode, e.g. a switch.
 *
 * It saves the setting in the caller's thread, which needs a few KB of stack: call it from main
 * or a thread of your own, not the system work queue (1 KB on the ESP32-S3).
 *
 * @return 0, -ENOTSUP without CONFIG_DASHIO_APP_SET_FLIGHT_MODE, or a settings error
 */
int dashio_set_flight_mode(bool on);

/* Handles a message from the Dash app to a control: see DASHIO_HANDLER_DEFINE() */
typedef void (*dashio_handler_t)(const dashio_rx_msg_t *msg);

/* A handler, defined with DASHIO_HANDLER_DEFINE() or DASHIO_DEFAULT_HANDLER_DEFINE() */
struct dashio_handler {
	dashio_controls_t control_type; // DASHIO_CONTROL_INVALID: the default handler
	const char *control_id;         // NULL: any control of the type
	dashio_handler_t handler;
};

/**
 * @brief Handle messages from the Dash app to a control.
 *
 * Defined at file scope, so there's nothing to register at startup:
 * @code
 * static void knob_handler(const dashio_rx_msg_t *msg)
 * {
 *	dashio_send_knob("KNB", msg->control_data.rx_float_value);
 * }
 * DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_KNOB, "KNB", knob_handler);
 * @endcode
 * A control_id of NULL handles every control of the type that has no handler of its own. One
 * handler can serve several controls, by msg->control_id. Handlers run on the library's
 * connection manager thread, one at a time.
 *
 * @param _type The control's type, e.g. DASHIO_CONTROL_KNOB
 * @param _id The control's ID as in the layout, e.g. "KNB", or NULL
 * @param _handler A dashio_handler_t
 */
#define DASHIO_HANDLER_DEFINE(_type, _id, _handler)                                                \
	Z_DASHIO_HANDLER_DEFINE(UTIL_CAT(z_dashio_handler_, __COUNTER__), _type, _id, _handler)

/**
 * @brief Handle messages to controls that have no handler of their own.
 *
 * For example, to handle many similar controls in one place, by msg->control_type and
 * msg->control_id. Only messages for controls reach it, not the device's own messages (WHO,
 * STATUS, CFG...), which the library answers. Define one at most.
 */
#define DASHIO_DEFAULT_HANDLER_DEFINE(_handler)                                                    \
	DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_INVALID, NULL, _handler)

#define Z_DASHIO_HANDLER_DEFINE(_name, _type, _id, _handler)                                       \
	static const STRUCT_SECTION_ITERABLE(dashio_handler, _name) = {                            \
		.control_type = (_type), .control_id = (_id), .handler = (_handler)}

/**
 * @brief Initialize the DashIO system with device configuration
 *
 * Initializes the DashIO framework by setting up the device configuration,
 * obtaining hardware device ID, initializing messaging system, and starting
 * communication threads.
 *
 * @param device_type String specifying the type of device (max DASHIO_DEVICE_TYPE_LEN chars)
 * @param device_name The device's default name, used until the Dash app renames it and again
 *        when the app sends "?" as the name. A "%s" in it is replaced by the device ID, e.g.
 *        "Sensor %s". Up to DASHIO_MAX_DEVICE_NAME_LEN - 1 bytes.
 *
 * @return true on successful initialization, false on failure
 */
bool dashio_init(const char *device_type, const char *device_name);

/**
 * @brief The device's name: the one the Dash app set, or dashio_init()'s default
 *
 * Safe from any thread, e.g. on DASHIO_APP_EVT_DEVICE_NAME_SET.
 *
 * @param name Where to copy it
 * @param size Its size; DASHIO_MAX_DEVICE_NAME_LEN holds any name
 *
 * @return The name's length, as snprintk(): cut short if it's size or more
 */
int dashio_device_name(char *name, size_t size);

/**
 * @brief Initialize a button control with initial state
 *
 * Creates and configures a button control with the specified ID and
 * initial button state.
 *
 * @param control_id String identifying the button control
 * @param btn_state Initial state of the button
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_button(const char *control_id, dashio_button_state btn_state);

/**
 * @brief Send button state update
 *
 * Transmits the current state of a button control to connected clients.
 *
 * @param control_id String identifying the button control
 * @param btn_state Current state of the button to send
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_button(const char *control_id, dashio_button_state btn_state);

/**
 * @brief Initialize a button control with icon and initial state
 *
 * Creates and configures a button control with the specified ID, initial
 * state, and icon graphic.
 *
 * @param control_id String identifying the button control
 * @param btn_state Initial state of the button
 * @param icon Icon to display on the button
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_button_icon(const char *control_id, dashio_button_state btn_state,
			    dashio_icon icon);

/**
 * @brief Send button state update with icon
 *
 * Transmits the current state and icon of a button control to connected clients.
 *
 * @param control_id String identifying the button control
 * @param btn_state Current state of the button to send
 * @param icon Icon to display on the button
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_button_icon(const char *control_id, dashio_button_state btn_state,
			    dashio_icon icon);

/**
 * @brief Initialize a button control with icon, text, and initial state
 *
 * Creates and configures a button control with the specified ID, initial
 * state, icon graphic, and text label.
 *
 * @param control_id String identifying the button control
 * @param btn_state Initial state of the button
 * @param icon Icon to display on the button
 * @param text Text label to display on the button (max 48 characters)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_button_icon_text(const char *control_id, dashio_button_state btn_state,
				 dashio_icon icon, const char *text);

/**
 * @brief Send button state update with icon and text
 *
 * Transmits the current state, icon, and text label of a button control
 * to connected clients.
 *
 * @param control_id String identifying the button control
 * @param btn_state Current state of the button to send
 * @param icon Icon to display on the button
 * @param text Text label to display on the button (max 48 characters)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_button_icon_text(const char *control_id, dashio_button_state btn_state,
				 dashio_icon icon, const char *text);

/**
 * @brief Initialize a color picker control with RGB values
 *
 * Creates and configures a color picker control with the specified ID and
 * initial RGB color values.
 *
 * @param control_id String identifying the color picker control
 * @param red Red component of the color (0-255)
 * @param green Green component of the color (0-255)
 * @param blue Blue component of the color (0-255)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_color_picker(const char *control_id, uint8_t red, uint8_t green, uint8_t blue);

/**
 * @brief Send color picker update with RGB values
 *
 * Transmits the current RGB color values of a color picker control to
 * connected clients.
 *
 * @param control_id String identifying the color picker control
 * @param red Red component of the color (0-255)
 * @param green Green component of the color (0-255)
 * @param blue Blue component of the color (0-255)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_color_picker(const char *control_id, uint8_t red, uint8_t green, uint8_t blue);

/**
 * @brief Initialize a dial control in not available state
 *
 * Creates and configures a dial control with the specified ID in a
 * not available state, which greys out the control in the app until
 * data is sent.
 *
 * @param control_id String identifying the dial control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_dial_na(const char *control_id);

/**
 * @brief Send dial control not available state
 *
 * Transmits a not available state for the dial control, which greys out
 * the control in the app until data is sent.
 *
 * @param control_id String identifying the dial control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_dial_na(const char *control_id);

/**
 * @brief Initialize a dial control with value
 *
 * Creates and configures a dial control with the specified ID and
 * initial dial value.
 *
 * @param control_id String identifying the dial control
 * @param dial_value Initial value to display on the dial
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_dial(const char *control_id, float dial_value);

/**
 * @brief Send dial value update
 *
 * Transmits the current value of a dial control to connected clients.
 *
 * @param control_id String identifying the dial control
 * @param dial_value Current value to display on the dial
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_dial(const char *control_id, float dial_value);

/**
 * @brief Initialize a direction control with value
 *
 * Creates and configures a direction control with the specified ID and
 * initial direction value.
 *
 * @param control_id String identifying the direction control
 * @param direction_value Initial direction value (typically in degrees)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_direction(const char *control_id, float direction_value);

/**
 * @brief Send direction value update
 *
 * Transmits the current direction value of a direction control to
 * connected clients.
 *
 * @param control_id String identifying the direction control
 * @param direction_value Current direction value (typically in degrees)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_direction(const char *control_id, float direction_value);

/** The longest text a Direction shows with its value, in characters */
#define DASHIO_DIRECTION_TEXT_LEN 48

/**
 * @brief Initialize a direction control with a text, without sending it
 *
 * The text is shown with the direction, e.g. "NNW" or "12 kn". Tabs and newlines are removed, and
 * it's cut to DASHIO_DIRECTION_TEXT_LEN characters. NULL or "" sends the value alone, as
 * dashio_init_direction().
 *
 * @param control_id String identifying the direction control
 * @param direction_value Direction in degrees
 * @param text The text to show
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_direction_text(const char *control_id, float direction_value, const char *text);

/**
 * @brief Send a direction control's value with a text
 *
 * As dashio_init_direction_text(), and sends it to every connection.
 *
 * @param control_id String identifying the direction control
 * @param direction_value Direction in degrees
 * @param text The text to show
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_direction_text(const char *control_id, float direction_value, const char *text);

/**
 * @brief Send direction control not available state
 *
 * Transmits a not available state for the direction control, which greys
 * out the control in the app until data is sent.
 *
 * @param control_id String identifying the direction control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_direction_na(const char *control_id);

/**
 * @brief Initialize a direction control in not available state
 *
 * Creates and configures a direction control with the specified ID in a
 * not available state, which greys out the control in the app until
 * data is sent.
 *
 * @param control_id String identifying the direction control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_direction_na(const char *control_id);

/**
 * @brief Initialize a knob control with value
 *
 * Creates and configures a knob control with the specified ID and
 * initial knob value.
 *
 * @param control_id String identifying the knob control
 * @param knob_value Initial value for the knob
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_knob(const char *control_id, float knob_value);

/**
 * @brief Send knob value update
 *
 * Transmits the current value of a knob control to connected clients.
 *
 * @param control_id String identifying the knob control
 * @param knob_value Current value of the knob
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_knob(const char *control_id, float knob_value);

/**
 * @brief Initialize a knob control in not available state
 *
 * Creates and configures a knob control with the specified ID in a
 * not available state, which greys out the control in the app until
 * data is sent.
 *
 * @param control_id String identifying the knob control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_knob_na(const char *control_id);

/**
 * @brief Send knob control not available state
 *
 * Transmits a not available state for the knob control, which greys out
 * the control in the app until data is sent.
 *
 * @param control_id String identifying the knob control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_knob_na(const char *control_id);

/**
 * @brief Initialize a knob dial control with value
 *
 * Creates and configures a knob dial control with the specified ID and
 * initial knob dial value.
 *
 * @param control_id String identifying the knob dial control
 * @param knob_dial_value Initial value for the knob dial
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_knob_dial(const char *control_id, float knob_dial_value);

/**
 * @brief Send knob dial value update
 *
 * Transmits the current value of a knob dial control to connected clients.
 *
 * @param control_id String identifying the knob dial control
 * @param knob_dial_value Current value of the knob dial
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_knob_dial(const char *control_id, float knob_dial_value);

/**
 * @brief Initialize a knob dial control in not available state
 *
 * Creates and configures a knob dial control with the specified ID in a
 * not available state, which greys out the control in the app until
 * data is sent.
 *
 * @param control_id String identifying the knob dial control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_knob_dial_na(const char *control_id);

/**
 * @brief Send knob dial control not available state
 *
 * Transmits a not available state for the knob dial control, which greys
 * out the control in the app until data is sent.
 *
 * @param control_id String identifying the knob dial control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_knob_dial_na(const char *control_id);

/**
 * @brief Initialize a selector control with position and selection list
 *
 * Creates and configures a selector control with the specified ID, initial
 * selected position, and list of selection options. Each element in the
 * selection list has a maximum length of 48 characters.
 *
 * @param control_id String identifying the selector control
 * @param position Initial selected position in the list (0-based index)
 * @param selection_list Array of strings containing the selection options
 * @param list_size Number of elements in the selection list
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_selector(const char *control_id, uint8_t position, const char **selection_list,
			 size_t list_size);

/**
 * @brief Send selector update with position and selection list
 *
 * Transmits the current selected position and selection list of a selector
 * control to connected clients. Each element in the selection list has a
 * maximum length of 48 characters.
 *
 * @param control_id String identifying the selector control
 * @param position Current selected position in the list (0-based index)
 * @param selection_list Array of strings containing the selection options
 * @param list_size Number of elements in the selection list
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_selector(const char *control_id, uint8_t position, const char **selection_list,
			 size_t list_size);

/**
 * @brief Initialize a selector control with position only
 *
 * Creates and configures a selector control with the specified ID and
 * initial selected position, without updating the selection list.
 *
 * @param control_id String identifying the selector control
 * @param position Initial selected position in the list (0-based index)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_selector_position(const char *control_id, uint8_t position);

/**
 * @brief Send selector position update
 *
 * Transmits the current selected position of a selector control to
 * connected clients, without updating the selection list.
 *
 * @param control_id String identifying the selector control
 * @param position Current selected position in the list (0-based index)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_selector_position(const char *control_id, uint8_t position);

/**
 * @brief Initialize a slider control with value
 *
 * Creates and configures a slider control with the specified ID and
 * initial slider value.
 *
 * @param control_id String identifying the slider control
 * @param slider_value Initial value for the slider
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_slider(const char *control_id, float slider_value);

/**
 * @brief Send slider value update
 *
 * Transmits the current value of a slider control to connected clients.
 *
 * @param control_id String identifying the slider control
 * @param slider_value Current value of the slider
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_slider(const char *control_id, float slider_value);

/**
 * @brief Initialize a slider control in not available state
 *
 * Creates and configures a slider control with the specified ID in a
 * not available state, which greys out the control in the app until
 * data is sent.
 *
 * @param control_id String identifying the slider control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_slider_na(const char *control_id);

/**
 * @brief Send slider control not available state
 *
 * Transmits a not available state for the slider control, which greys
 * out the control in the app until data is sent.
 *
 * @param control_id String identifying the slider control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_slider_na(const char *control_id);

/**
 * @brief Initialize a single bar control in not available state
 *
 * Creates and configures a single bar control with the specified ID in a
 * not available state, which greys out the control in the app until
 * data is sent.
 *
 * @param control_id String identifying the single bar control
 * @param bar_value Current value of the slider
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_single_bar(const char *control_id, float bar_value);

/**
 * @brief Send single bar control not available state
 *
 * Transmits a not available state for the single bar control, which greys
 * out the control in the app until data is sent.
 *
 * @param control_id String identifying the single bar control
 * @param bar_value Current value of the bar
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_single_bar(const char *control_id, float bar_value);

/**
 * @brief Initialize a single bar control in not available state
 *
 * Creates and configures a single bar control with the specified ID in a
 * not available state, which greys out the control in the app until
 * data is sent.
 *
 * @param control_id String identifying the single bar control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_single_bar_na(const char *control_id);

/**
 * @brief Send single bar control not available state
 *
 * Transmits a not available state for the single bar control, which greys
 * out the control in the app until data is sent.
 *
 * @param control_id String identifying the single bar control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_single_bar_na(const char *control_id);

/**
 * @brief Initialize a double bar control with values
 *
 * Creates and configures a double bar control with the specified ID and
 * initial values for both sliders.
 *
 * @param control_id String identifying the double bar control
 * @param bar1_value Initial value for the first bar
 * @param bar2_value Initial value for the second bar
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_double_bar(const char *control_id, float bar1_value, float bar2_value);

/**
 * @brief Send double bar values update
 *
 * Transmits the current values of both sliders in a double bar control
 * to connected clients.
 *
 * @param control_id String identifying the double bar control
 * @param bar1_value Current value of the first bar
 * @param bar2_value Current value of the second bar
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_double_bar(const char *control_id, float bar1_value, float bar2_value);

/**
 * @brief Initialize a double bar control in not available state
 *
 * Creates and configures a double bar control with the specified ID in a
 * not available state, which greys out the control in the app until
 * data is sent.
 *
 * @param control_id String identifying the double bar control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_double_bar_na(const char *control_id);

/**
 * @brief Send double bar control not available state
 *
 * Transmits a not available state for the double bar control, which greys
 * out the control in the app until data is sent.
 *
 * @param control_id String identifying the double bar control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_double_bar_na(const char *control_id);

/**
 * @brief Initialize a text box control with text and color
 *
 * Creates and configures a text box control with the specified ID, initial
 * text content, and text color.
 *
 * @param control_id String identifying the text box control
 * @param textbox_text Initial text content to display in the text box
 * @param text_color Color to apply to the text
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_text_box(const char *control_id, char *textbox_text, dashio_color_t text_color);

/**
 * @brief Send text box content update
 *
 * Transmits the current text content and color of a text box control to
 * connected clients.
 *
 * @param control_id String identifying the text box control
 * @param textbox_text Current text content to display in the text box
 * @param text_color Color to apply to the text
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_text_box(const char *control_id, char *textbox_text, dashio_color_t text_color);

/**
 * @brief Initialize a text box control caption with text and color
 *
 * Creates and configures a text box control caption with the specified ID,
 * initial caption text, and text color.
 *
 * @param control_id String identifying the text box control
 * @param textbox_caption Initial caption text to display
 * @param text_color Color to apply to the caption text
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_text_box_caption(const char *control_id, char *textbox_caption,
				 dashio_color_t text_color);

/**
 * @brief Send text box caption update
 *
 * Transmits the current caption text and color of a text box control to
 * connected clients.
 *
 * @param control_id String identifying the text box control
 * @param textbox_caption Current caption text to display
 * @param text_color Color to apply to the caption text
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_text_box_caption(const char *control_id, char *textbox_caption,
				 dashio_color_t text_color);

/**
 * @brief Send time graph bar value update
 *
 * Transmits a bar value for a time graph line to connected clients, adding
 * a new data point to the graph.
 *
 * @param control_id String identifying the time graph control
 * @param line_id String identifying the specific bar line
 * @param line_name Display name for the bar line
 * @param text_color Color for the bar line
 * @param axis_side Axis side for the bar line ('L' for left, 'R' for right)
 * @param value Bar value to add to the graph
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_time_graph_bar(const char *control_id, const char *line_id, const char *line_name,
			       dashio_color_t text_color, char axis_side, float value);

/**
 * @brief Send time graph boolean value update
 *
 * Transmits a boolean value for a time graph line to connected clients, adding
 * a new data point to the graph.
 *
 * @param control_id String identifying the time graph control
 * @param line_id String identifying the specific boolean line
 * @param line_name Display name for the boolean line
 * @param text_color Color for the boolean line
 * @param axis_side Axis side for the boolean line ('L' for left, 'R' for right)
 * @param value Boolean value to add to the graph
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_time_graph_bool(const char *control_id, const char *line_id, const char *line_name,
				dashio_color_t text_color, char axis_side, bool value);

/**
 * @brief Send time graph line value update
 *
 * Transmits a value for a time graph line to connected clients, adding
 * a new data point to the graph.
 *
 * @param control_id String identifying the time graph control
 * @param line_id String identifying the specific line
 * @param line_name Display name for the line
 * @param text_color Color for the line
 * @param axis_side Axis side for the line ('L' for left, 'R' for right)
 * @param value Value to add to the graph
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_time_graph_line(const char *control_id, const char *line_id, const char *line_name,
				dashio_color_t text_color, char axis_side, float value);

/**
 * @brief Delete a time graph line
 *
 * Removes a line from a time graph control, clearing its data and removing
 * it from the display.
 *
 * @param control_id String identifying the time graph control
 * @param line_id String identifying the specific line to delete
 * @param line_name Display name of the line to delete
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_time_graph_delete(const char *control_id, const char *line_id,
				  const char *line_name);

/**
 * @brief Send an Alarm notification
 *
 * Sends an alarm notification to the Dash App via the dash.dashio.io server. While the server
 * isn't connected, the alarm is held and the device connects for it
 * (CONFIG_DASHIO_CONNECT_ON_ALARM, on by default; see docs/api.md); without that option it's
 * lost.
 *
 * @param control_id String identifying the time graph control
 * @param header String message header
 * @param body String body of the message
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_alarm(const char *control_id, const char *header, const char *body);

/**
 * @brief Ask the Dash server to keep a Time Graph's, Event Log's or Map's history
 *
 * Sends STE on the announce topic, now if MQTT is connected and each time it connects. The
 * server then keeps the points, entries or waypoints the device sends, and the Dash app gets the
 * history from it. The storage manager does this itself for the controls it stores.
 *
 * @param control_type DASHIO_CONTROL_TIME_GRAPH, DASHIO_CONTROL_LOG or DASHIO_CONTROL_MAP
 * @param control_id The control's ID
 *
 * @return 0, -EINVAL for another type, -ENOMEM with CONFIG_DASHIO_SERVER_STORE_COUNT controls
 *         already, or -ENOTSUP without CONFIG_DASHIO_MQTT
 */
int dashio_storage_enable(dashio_controls_t control_type, const char *control_id);

/**
 * @brief Send an Event Log entry
 *
 * Sent to every connection, and to the Dash server whether or not an app is watching, as it can
 * keep the log's history (see dashio_store_event_log() for history kept on the device). The entry
 * has the time once the Dash server has set the clock, and is sent without one until then.
 *
 * @param control_id The Event Log's ID
 * @param color The entry's color
 * @param lines The entry's lines. Tabs and newlines are removed.
 * @param line_count How many lines
 *
 * @return 0 on success, -ENOMEM if it doesn't fit in CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH or no
 *         buffer is free
 */
int dashio_send_event_log(const char *control_id, dashio_color_t color, const char *const *lines,
			  size_t line_count);

/**
 * @brief Send a Map waypoint
 *
 * Adds a point to a track on a Map. Sent to every connection, and to the Dash server whether or
 * not an app is watching.
 *
 * @param control_id The Map's ID
 * @param track_id The track's ID; "" for the Map's default track
 * @param latitude Latitude in degrees, sent with 6 decimal places (about 0.1 m)
 * @param longitude Longitude in degrees
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_map_waypoint(const char *control_id, const char *track_id, double latitude,
			     double longitude);

/** The TextBox the Dash app gives every device for its debug log */
#define DASHIO_DEBUG_LOG_ID "DASH_DBG"

/**
 * @brief Send a line to the Dash app's debug log, with CONFIG_DASHIO_DEBUG_LOG
 *
 * The app shows it in the device's menu (top right), then Developer (bottom right), View Log. It
 * goes to the connections there are at the time, as dashio_send_* does (to MQTT only while an app
 * watches), and isn't kept: a line sent while nothing is connected is lost. Without
 * CONFIG_DASHIO_DEBUG_LOG this does nothing.
 *
 * @param color The line's color
 * @param format printf format for the line. Tabs and newlines become spaces, and a line too long
 *        for CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH is cut short.
 *
 * @return 0 on success, -ENOMEM if no buffer is free, -EBUSY during a firmware update
 */
#if defined(CONFIG_DASHIO_DEBUG_LOG)
__printf_like(2, 3) int dashio_send_debug_log(dashio_color_t color, const char *format, ...);
#elif defined(__ZEPHYR__) /* Not in the host tests, which have neither macro */
static inline __printf_like(2, 3) int dashio_send_debug_log(dashio_color_t color,
							    const char *format, ...)
{
	ARG_UNUSED(color);
	ARG_UNUSED(format);
	return 0;
}
#endif

/**
 * @brief Set an Audio Visual Display's URL, sent in reply to STATUS
 *
 * @param control_id The Audio Visual Display's ID
 * @param url The URL of the image, video or sound to play
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_audio_visual(const char *control_id, const char *url);

/**
 * @brief Set an Audio Visual Display's URL and send it to all connections
 *
 * @param control_id The Audio Visual Display's ID
 * @param url The URL of the image, video or sound to play
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_audio_visual(const char *control_id, const char *url);

#ifdef CONFIG_DASHIO_STORAGE_MANAGER
/*
 * Data the Dash server stores (CONFIG_DASHIO_STORAGE_MANAGER). Time graph and event log values are
 * kept in flash, stamped with UTC time, and uploaded to the Dash server when MQTT connects, so the
 * Dash app shows their history. Values are only stored once the Dash server has set the clock.
 */

/**
 * @brief Register a time graph line whose values the Dash server stores
 *
 * Register each line once at startup, in the same order every time.
 *
 * @param control_id Time graph control ID
 * @param line_id Line ID
 * @param name Line name, as shown in the Dash app
 * @param line_type "LINE", "BAR", "BOOL" etc.
 * @param color Line colour, e.g. "red", or "" for the default
 * @param axis 'L' or 'R'
 *
 * @return 0 on success, negative error code otherwise
 */
int dashio_store_add_time_graph_line(const char *control_id, const char *line_id,
				     const char *name, const char *line_type, const char *color,
				     char axis);

/**
 * @brief Register an event log whose entries the Dash server stores
 *
 * @param control_id Event log control ID
 *
 * @return 0 on success, negative error code otherwise
 */
int dashio_store_add_log(const char *control_id);

/**
 * @brief Register a map track whose waypoints the Dash server stores
 *
 * @param control_id Map control ID
 * @param track_id The track's ID
 * @param name The track's name
 * @param color A colour name, e.g. "red", or ""
 *
 * @return 0 on success, negative error code otherwise
 */
int dashio_store_add_map_track(const char *control_id, const char *track_id, const char *name,
				const char *color);

/**
 * @brief Register a map track for which the Dash server keeps only the latest position
 *
 * As dashio_store_add_map_track(), but each upload replaces the track's points with the newest
 * stored one: a "where it is now" marker, not a track log.
 *
 * @return 0 on success, negative error code otherwise
 */
int dashio_store_add_map_position(const char *control_id, const char *track_id, const char *name,
				  const char *color);

/** @brief Store a waypoint for a map track. False if not stored, e.g. the clock isn't set. */
bool dashio_store_map_point(const char *control_id, const char *track_id, double latitude,
			    double longitude);

/** @brief Store a value for a time graph line. False if not stored, e.g. the clock isn't set. */
bool dashio_store_time_graph_float(const char *control_id, const char *line_id, float value);

/** @brief Store a value for a BOOL time graph line. False if not stored. */
bool dashio_store_time_graph_bool(const char *control_id, const char *line_id, bool value);

/** @brief Store an array of values, e.g. "[1,2,3]", for a time graph line. False if not stored. */
bool dashio_store_time_graph_array(const char *control_id, const char *line_id,
				   const char *values);

/**
 * @brief Store an event log entry of up to CONFIG_DASHIO_DSM_MAX_LOG_LINES lines (3 by default),
 * cut short beyond. False if not stored.
 */
bool dashio_store_event_log(const char *control_id, const char *color, char **lines,
			    size_t num_lines);

/**
 * @brief Whether the upload of stored values to the Dash server is under way.
 *
 * True from connecting to the Dash server (with anything stored) until
 * DASHIO_APP_EVT_STORE_UPLOAD_ENDED, and already false when that event is published; true again
 * during each upload while connected (CONFIG_DASHIO_DSM_UPLOAD_INTERVAL). With a
 * connection that's only on now and then, turn it off once this is false.
 */
bool dashio_store_uploading(void);

/**
 * @brief Clear the history the Dash server holds for a time graph line, a map track or an event log
 *
 * The next upload has the server delete everything it holds for it (a line's or track's name and
 * colour stay), then store the values stored after this call. Use it when the old history no
 * longer belongs with the new, e.g. a line reused for another sensor. Values already stored on
 * the device and not yet uploaded are deleted with the rest. Needs no clock.
 *
 * @param control_id The control's ID
 * @param line_id / track_id The registered line or track
 *
 * @return true if the delete was queued; false if the line, track or log isn't registered, or
 *         the storage manager's queue is full
 */
bool dashio_store_clear_time_graph_line(const char *control_id, const char *line_id);
bool dashio_store_clear_map_track(const char *control_id, const char *track_id);
bool dashio_store_clear_event_log(const char *control_id);
#endif

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_H */
