/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_H
#define DASHIO_H

#pragma once
#define LIBDASHIO_VERSION "1.0"
#include <stdbool.h>
#include <dashio_controls.h>
#include <dashio_color.h>

#include <time.h>
#include <zephyr/posix/sys/time.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DASHIO_CONTROL_ID_LEN 8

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
	char line_id[DASHIO_CONTROL_ID_LEN];
	dashio_chart_line_type_t line_type;
	dashio_color_t color;
	float data[CONFIG_DASHIO_MAX_NUMBER_CHART_DATA_POINTS];
	uint16_t data_count;
	bool right_axis;
} dashio_chart_line_t;

typedef struct {
	char control_id[DASHIO_CONTROL_ID_LEN];
	chart_line_t lines[CONFIG_DASHIO_MAX_NUMBER_CHART_LINES];
	uint8_t line_count;
} dashio_chart_control_t;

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
 * @param right_axis Use right Y-axis if true
 * @return int 0 on success, -1 on failure
 */
int dashio_chart_add_line(dashio_chart_control_t *chart, const char *line_id, const char *name,
			  dashio_chart_line_type_t line_type, dashio_color_t color,
			  bool right_axis);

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
 * @return int 0 on success, -1 on failure
 */
int dashio_chart_clear_line_data(dashio_chart_control_t *chart, const char *line_id);

#endif

#ifdef CONFIG_DASHIO_TABLE

#define DASHIO_TABLE_MAX_RAW_NAME_LEN 12
#define DASHIO_TABLE_MAX_ITEM_LEN     16

typedef struct {
	char[DASHIO_TABLE_MAX_ITEM_LEN] str_data;
} dashio_row_data_t

	typedef struct {
	char label[DASHIO_TABLE_MAX_RAW_NAME_LEN];
	char units[DASHIO_TABLE_MAX_RAW_NAME_LEN];
	dashio_row_data_t row_data[CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS];
	uint16_t column_data_count;
} dashio_table_row_t;

typedef struct {
	char control_id[DASHIO_CONTROL_ID_LEN];
	dashio_table_row_t rows[CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS];

	uint8_t row_count;
} dashio_table_control_t;

#endif

typedef enum {
	DASHIO_TCP_CONN,
	DASHIO_BLE_PERIPHERAL_CONN,
	DASHIO_BLE_CENTRAL_CONN,
	DASHIO_MQTT_CONN,
	DASHIO_SERIAL_CONN,
	DASHIO_QUEUE_CONN,
	DASHIO_ALL_CONN
} dashio_connection_type;

typedef enum {
	DASHIO_MQTT_NONE,
	DASHIO_MQTT_DATA,
	DASHIO_MQTT_ALARM,
	DASHIO_MQTT_ANNOUNCE
} dashio_dash_msg_type;

typedef enum {
	DASHIO_MQTT_EVT_CONNECTED,
	DASHIO_MQTT_EVT_DISCONNECTED,
	DASHIO_MQTT_EVT_MESSAGE_RECEIVED,
	DASHIO_MQTT_EVT_PUBLISH_ACK,
	DASHIO_MQTT_EVT_TLS_ERROR,
	DASHIO_MQTT_EVT_ERROR,
	DASHIO_WIFI_EVT_CONNECTED,
	DASHIO_WIFI_EVT_DISCONNECTED,
	DASHIO_BLE_EVT_ADVERTISING_START,
	DASHIO_BLE_EVT_ADVERTISING_STOP,
	DASHIO_TCP_EVT_MDNS_START,
	DASHIO_TCP_EVT_MDNS_STOP,
	DASHIO_NET_EVT_IPV4_ADDR_ADD,
	DASHIO_NET_EVT_IPV4_DHCP_BOUND
} dashio_event_type;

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

typedef struct {
	uint64_t device_id_hash;  // Device_id hash
	uint64_t control_id_hash; // control_id hash
	dashio_controls_t control_type;
	dashio_connection_t dashio_from_connection;
	union {
		dashio_dsm_request_msg_t dsm_request; // LOG, TGRPH, MAP, CLK
		dashio_cfg_request_msg_t cfg_request; // CFG
		dashio_credentials_t credentials;     // DASHIO, WIFI
		dashio_event_type dashio_event;       // MQTT, WIFI, NET, BLE EVENTs
		float rx_float_value;                 // KNOB, SLDR
		char *text;                           // TEXT, CLR, NAME
		int rx_int_value;                     // SLCTR
	} control_data;
} dashio_rx_msg_t;

// message handler function definition
typedef void (*dashio_handler_t)(const dashio_rx_msg_t *msg);

/**
 * @brief Initialize the DashIO system with device configuration
 *
 * Initializes the DashIO framework by setting up the device configuration,
 * obtaining hardware device ID, initializing messaging system, and starting
 * communication threads.
 *
 * @param device_type String specifying the type of device (max DASHIO_DEVICE_TYPE_LEN chars)
 * @param device_name String specifying the device name for identification
 *
 * @return true on successful initialization, false on failure
 */
bool dashio_init(const char *device_type, const char *device_name);

/**
 * @brief Register a callback handler for a specific control
 *
 * Associates a handler function with a control type and ID to process
 * incoming messages for that control.
 *
 * @param control_type The type of control to register the handler for
 * @param control_id String identifying the specific control instance
 * @param handler Callback function to handle messages for this control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_register_handler(dashio_controls_t control_type, const char *control_id,
			    dashio_handler_t handler);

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
 * @brief Initialize a single slider control with value
 *
 * Creates and configures a single slider control with the specified ID and
 * initial slider value.
 *
 * @param control_id String identifying the single slider control
 * @param slider_value Initial value for the slider
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_single_slider(const char *control_id, float slider_value);

/**
 * @brief Send single slider value update
 *
 * Transmits the current value of a single slider control to connected clients.
 *
 * @param control_id String identifying the single slider control
 * @param slider_value Current value of the slider
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_single_slider(const char *control_id, float slider_value);

/**
 * @brief Initialize a single slider control in not available state
 *
 * Creates and configures a single slider control with the specified ID in a
 * not available state, which greys out the control in the app until
 * data is sent.
 *
 * @param control_id String identifying the single slider control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_single_slider_na(const char *control_id);

/**
 * @brief Send single slider control not available state
 *
 * Transmits a not available state for the single slider control, which greys
 * out the control in the app until data is sent.
 *
 * @param control_id String identifying the single slider control
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_single_slider_na(const char *control_id);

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
 * @brief Initialize a time graph bar line
 *
 * Creates and configures a bar line for a time graph control with the
 * specified ID, line identifier, display name, color, and axis side.
 *
 * @param control_id String identifying the time graph control
 * @param line_id String identifying the specific bar line
 * @param line_name Display name for the bar line
 * @param text_color Color for the bar line
 * @param axis_side Axis side for the bar line ('L' for left, 'R' for right)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_time_graph_bar(const char *control_id, const char *line_id, const char *line_name,
			       dashio_color_t text_color, char axis_side);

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
 * @brief Initialize a time graph boolean line
 *
 * Creates and configures a boolean line for a time graph control with the
 * specified ID, line identifier, display name, color, and axis side.
 *
 * @param control_id String identifying the time graph control
 * @param line_id String identifying the specific boolean line
 * @param line_name Display name for the boolean line
 * @param text_color Color for the boolean line
 * @param axis_side Axis side for the boolean line ('L' for left, 'R' for right)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_time_graph_bool(const char *control_id, const char *line_id, const char *line_name,
				dashio_color_t text_color, char axis_side);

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
 * @brief Initialize a time graph line
 *
 * Creates and configures a line for a time graph control with the specified
 * ID, line identifier, display name, color, and axis side.
 *
 * @param control_id String identifying the time graph control
 * @param line_id String identifying the specific line
 * @param line_name Display name for the line
 * @param text_color Color for the line
 * @param axis_side Axis side for the line ('L' for left, 'R' for right)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_init_time_graph_line(const char *control_id, const char *line_id, const char *line_name,
				dashio_color_t text_color, char axis_side);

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
 * @param text_color Color of the line to delete
 * @param axis_side Axis side of the line to delete ('L' for left, 'R' for right)
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_time_graph_delete(const char *control_id, const char *line_id,
				  const char *line_name, dashio_color_t text_color, char axis_side);

/**
 * @brief Send an Alarm notification
 *
 * Sends an alarm notification to the Dash App via the dash.dashio.io server.
 *
 * @param control_id String identifying the time graph control
 * @param header String message header
 * @param body String body of the message
 *
 * @return 0 on success, error code otherwise
 */
int dashio_send_alarm(const char *control_id, const char *header, const char *body);
#ifdef __cplusplus
}
#endif

#endif /* DASHIO_H */
