/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The screen's layout: its views and the controls in them, as constant tables. The build writes
 * them from a config_N.c64 layout (scripts/dashio_display_gen.py), so the device needs no JSON or
 * inflate for it. The screen reads them only through struct dashio_display_layout, so a layout
 * decoded at run time could fill the same structures.
 */

#ifndef DASHIO_DISPLAY_LAYOUT_H
#define DASHIO_DISPLAY_LAYOUT_H

#include <stdbool.h>
#include <stdint.h>
#include <dashio_controls.h>

/* Positions and sizes are ratios of the view's width and height, as this fraction of 1 */
#define DASHIO_DISPLAY_RATIO_ONE 10000

/* A colour, 0xRRGGBB, resolved from the Dash app's palette; or none (the view's default) */
#define DASHIO_DISPLAY_COLOR_NONE UINT32_MAX
typedef uint32_t dashio_display_color_t;

/*
 * Each control's last messages, kept so a view shows its values as soon as it's drawn: two slots of
 * this size for each control, its own message and its second type's (KBDL, BAR, TXTC), the fields
 * after the type joined by tabs. A longer message isn't kept.
 */
#ifdef CONFIG_DASHIO_DISPLAY_STATE_SIZE
#define DASHIO_DISPLAY_STATE_SIZE CONFIG_DASHIO_DISPLAY_STATE_SIZE
#else
#define DASHIO_DISPLAY_STATE_SIZE 64
#endif
#define DASHIO_DISPLAY_STATE_SLOTS 2

/*
 * What the screen keeps of the device's messages (the states, and the stores below): in the ESP32's
 * PSRAM with CONFIG_DASHIO_DISPLAY_STORE_PSRAM, which is zeroed at boot as .bss is. Never with an
 * initial value: the section isn't loaded.
 */
#ifdef CONFIG_DASHIO_DISPLAY_STORE_PSRAM
#define DASHIO_DISPLAY_STORE __attribute__((section(".ext_ram.bss.dashio_display")))
#else
#define DASHIO_DISPLAY_STORE
#endif

/* A Log TextBox's lines, "<text>\t<colour>\n" each, newest last; the oldest go to make room */
#ifdef CONFIG_DASHIO_DISPLAY_TEXT_LOG_SIZE
#define DASHIO_DISPLAY_TEXT_LOG_SIZE CONFIG_DASHIO_DISPLAY_TEXT_LOG_SIZE
#else
#define DASHIO_DISPLAY_TEXT_LOG_SIZE 1024
#endif

/*
 * A Chart's lines, as many as each Chart keeps and the most points each holds (the app keeps 20
 * lines); a line's ID and name are cut to fit
 */
#ifdef CONFIG_DASHIO_DISPLAY_CHART_LINES
#define DASHIO_DISPLAY_CHART_LINES  CONFIG_DASHIO_DISPLAY_CHART_LINES
#define DASHIO_DISPLAY_CHART_POINTS CONFIG_DASHIO_DISPLAY_CHART_POINTS
#else
#define DASHIO_DISPLAY_CHART_LINES  8
#define DASHIO_DISPLAY_CHART_POINTS 200
#endif
#define DASHIO_DISPLAY_CHART_ID_SIZE   16
#define DASHIO_DISPLAY_CHART_NAME_SIZE 32

/* A Time Graph's lines, as many as each keeps and the most points each holds */
#ifdef CONFIG_DASHIO_DISPLAY_TIME_GRAPH_LINES
#define DASHIO_DISPLAY_TIME_GRAPH_LINES  CONFIG_DASHIO_DISPLAY_TIME_GRAPH_LINES
#define DASHIO_DISPLAY_TIME_GRAPH_POINTS CONFIG_DASHIO_DISPLAY_TIME_GRAPH_POINTS
#else
#define DASHIO_DISPLAY_TIME_GRAPH_LINES  8
#define DASHIO_DISPLAY_TIME_GRAPH_POINTS 1024
#endif

/* An Event Log's events, as many as each keeps, and each one's text */
#ifdef CONFIG_DASHIO_DISPLAY_EVENT_LOG_EVENTS
#define DASHIO_DISPLAY_EVENT_LOG_EVENTS CONFIG_DASHIO_DISPLAY_EVENT_LOG_EVENTS
#define DASHIO_DISPLAY_EVENT_LOG_TEXT   CONFIG_DASHIO_DISPLAY_EVENT_LOG_TEXT
#else
#define DASHIO_DISPLAY_EVENT_LOG_EVENTS 32
#define DASHIO_DISPLAY_EVENT_LOG_TEXT   256
#endif

/* A Table's rows, and the bytes kept of each */
#ifdef CONFIG_DASHIO_DISPLAY_TABLE_ROWS
#define DASHIO_DISPLAY_TABLE_ROWS     CONFIG_DASHIO_DISPLAY_TABLE_ROWS
#define DASHIO_DISPLAY_TABLE_ROW_TEXT CONFIG_DASHIO_DISPLAY_TABLE_ROW_TEXT
#else
#define DASHIO_DISPLAY_TABLE_ROWS     40
#define DASHIO_DISPLAY_TABLE_ROW_TEXT 128
#endif

/* No container (a control placed in its view) */
#define DASHIO_DISPLAY_NO_CONTAINER UINT16_MAX

enum dashio_display_title_pos {
	DASHIO_DISPLAY_TITLE_NONE,
	DASHIO_DISPLAY_TITLE_TOP,
	DASHIO_DISPLAY_TITLE_TOP_LEFT,
	DASHIO_DISPLAY_TITLE_BOTTOM,
};

enum dashio_display_align {
	DASHIO_DISPLAY_ALIGN_LEFT,
	DASHIO_DISPLAY_ALIGN_CENTER,
	DASHIO_DISPLAY_ALIGN_RIGHT,
};

enum dashio_display_dial_style {
	DASHIO_DISPLAY_DIAL_PIE,
	DASHIO_DISPLAY_DIAL_PIE_INVERTED,
	DASHIO_DISPLAY_DIAL_BAR,
};

/* A TextBox's TextFormat */
enum dashio_display_text_format {
	DASHIO_DISPLAY_FORMAT_NONE,
	DASHIO_DISPLAY_FORMAT_NUM,
	DASHIO_DISPLAY_FORMAT_DATETIME,
	DASHIO_DISPLAY_FORMAT_DTLONG,
	DASHIO_DISPLAY_FORMAT_INTVL,
	DASHIO_DISPLAY_FORMAT_LOG,
	DASHIO_DISPLAY_FORMAT_SUBS,
};

/* A TextBox's Keyboard: none, else what its input takes */
enum dashio_display_keyboard {
	DASHIO_DISPLAY_KBD_NONE,
	DASHIO_DISPLAY_KBD_ALL,
	DASHIO_DISPLAY_KBD_NUM,
	DASHIO_DISPLAY_KBD_INT,
	DASHIO_DISPLAY_KBD_HEX,
	DASHIO_DISPLAY_KBD_DATE,
	DASHIO_DISPLAY_KBD_TIME,
	DASHIO_DISPLAY_KBD_DATETIME,
	DASHIO_DISPLAY_KBD_INTVL,
};

enum dashio_display_label_style {
	DASHIO_DISPLAY_LABEL_BASIC,  // Its title as text, no border
	DASHIO_DISPLAY_LABEL_BORDER, // Its title as text, a border
	DASHIO_DISPLAY_LABEL_GROUP,  // A titled border around other controls
	DASHIO_DISPLAY_LABEL_FILL,   // ...filled in its colour
};

enum dashio_display_direction_style {
	DASHIO_DISPLAY_DIRECTION_NSEW,
	DASHIO_DISPLAY_DIRECTION_DEG,
	DASHIO_DISPLAY_DIRECTION_DEGPS, // Port and starboard, 0 to 180 each way
};

enum dashio_display_chart_line_type {
	DASHIO_DISPLAY_CHART_LINE,
	DASHIO_DISPLAY_CHART_BAR,
	DASHIO_DISPLAY_CHART_SEGBAR,
	DASHIO_DISPLAY_CHART_PEAKBAR,
};

enum dashio_display_time_graph_line_type {
	DASHIO_DISPLAY_TIME_GRAPH_LINE,
	DASHIO_DISPLAY_TIME_GRAPH_BAR,  // Steps, filled to 0
	DASHIO_DISPLAY_TIME_GRAPH_BOOL, // Steps, filled below: true at the top, false off the
					// bottom
};

/* The app's time scales, from 5 minutes to a year: the layout's "timeScale" */
enum dashio_display_time_scale {
	DASHIO_DISPLAY_TIME_5_MINS,
	DASHIO_DISPLAY_TIME_15_MINS,
	DASHIO_DISPLAY_TIME_30_MINS,
	DASHIO_DISPLAY_TIME_1_HOUR,
	DASHIO_DISPLAY_TIME_3_HOURS,
	DASHIO_DISPLAY_TIME_6_HOURS,
	DASHIO_DISPLAY_TIME_12_HOURS,
	DASHIO_DISPLAY_TIME_1_DAY,
	DASHIO_DISPLAY_TIME_2_DAYS,
	DASHIO_DISPLAY_TIME_3_DAYS,
	DASHIO_DISPLAY_TIME_1_WEEK,
	DASHIO_DISPLAY_TIME_2_WEEKS,
	DASHIO_DISPLAY_TIME_1_MONTH,
	DASHIO_DISPLAY_TIME_3_MONTHS,
	DASHIO_DISPLAY_TIME_6_MONTHS,
	DASHIO_DISPLAY_TIME_1_YEAR,
	DASHIO_DISPLAY_TIME_SCALES,
};

enum dashio_display_number_pos {
	DASHIO_DISPLAY_NUMBER_OFF,
	DASHIO_DISPLAY_NUMBER_LEFT,
	DASHIO_DISPLAY_NUMBER_RIGHT,
	DASHIO_DISPLAY_NUMBER_CENTER,
};

struct dashio_display_dial {
	float min;
	float max;
	float red_value;
	dashio_display_color_t fill_color;
	dashio_display_color_t pointer_color;
	const char *units;
	uint8_t style;      // enum dashio_display_dial_style
	uint8_t number_pos; // enum dashio_display_number_pos
	uint8_t precision;
	bool show_min_max;
};

struct dashio_display_button {
	const char *icon; // The Dash app's icon name, "" for none
	const char *text;
	dashio_display_color_t on_color;
	dashio_display_color_t off_color;
	bool highlight; // ButtonStyle "highlight", else "basic"
	bool enabled;
};

struct dashio_display_slider {
	float min;
	float max;
	float red_value;
	dashio_display_color_t bar_color;
	dashio_display_color_t knob_color;
	bool bar_follows; // BarMode FOLLOW, else MSG
	bool segmented;   // SliderBarStyle "seg", else "solid"
	bool show_min_max;
	bool send_on_release;
	bool enabled;
};

struct dashio_display_knob {
	float min;
	float max;
	float red_value;
	dashio_display_color_t dial_color;
	dashio_display_color_t knob_color;
	bool pan;          // KnobStyle PAN, else NORMAL
	bool dial_follows; // DialMode FOLLOW, else MSG
	bool show_min_max;
	bool send_on_release;
};

struct dashio_display_text {
	const char *units;
	const char *const *replace; // SUBS: from, to, from, to...
	char *log;                  // LOG: its lines, DASHIO_DISPLAY_TEXT_LOG_SIZE
	uint8_t num_replace;        // Pairs
	uint8_t format;             // enum dashio_display_text_format
	uint8_t keyboard;           // enum dashio_display_keyboard
	uint8_t align;              // enum dashio_display_align
	uint8_t precision;          // Significant figures, 0 for off
	bool caption_sent;          // CaptionMode SENT (the caption shows what was sent), else MSG
};

struct dashio_display_label {
	dashio_display_color_t color;
	uint8_t style; // enum dashio_display_label_style
};

struct dashio_display_direction {
	dashio_display_color_t pointer_color;
	const char *units;
	int16_t cal_angle; // Degrees added to the device's direction
	uint8_t style;     // enum dashio_display_direction_style
	uint8_t precision;
};

/* A Chart's line, from its last message: "\t<id>\tCHRT\t<control>\t<line>\t<name>\t<type>..." */
struct dashio_display_chart_line {
	char id[DASHIO_DISPLAY_CHART_ID_SIZE]; // "" for a free one
	char name[DASHIO_DISPLAY_CHART_NAME_SIZE];
	float values[DASHIO_DISPLAY_CHART_POINTS]; // NAN for none
	uint16_t count;
	dashio_display_color_t color;
	uint8_t type; // enum dashio_display_chart_line_type
	bool right;   // On the right axis
};

struct dashio_display_chart {
	const char *x_label; // An axis's labels show only when it has a title, as the app's do
	const char *y_label;
	const char *y_label_rt;
	float x_min, x_max;
	float y_min, y_max;
	float y_min_rt, y_max_rt;
	struct dashio_display_chart_line *lines; // DASHIO_DISPLAY_CHART_LINES, in arrival order
	uint8_t x_bars, y_bars;                  // Grid lines
	bool x_between;                          // The x labels between the lines, else on them
	bool key_left;                           // The key top left, else top right
};

/* A Time Graph's point: when, and its value (NAN for a break) */
struct dashio_display_time_point {
	int64_t time; // Seconds since 1970 UTC
	float value;  // A BOOL line's: 1 or 0
};

/* A Time Graph's line, its points oldest first */
struct dashio_display_time_line {
	char id[DASHIO_DISPLAY_CHART_ID_SIZE]; // "" for a free one
	char name[DASHIO_DISPLAY_CHART_NAME_SIZE];
	struct dashio_display_time_point points[DASHIO_DISPLAY_TIME_GRAPH_POINTS];
	uint16_t count;
	dashio_display_color_t color;
	uint8_t type; // enum dashio_display_time_graph_line_type
	bool right;   // On the right axis
};

/* What a Time Graph keeps: its lines, and where it's zoomed and scrolled to */
struct dashio_display_time_lines {
	struct dashio_display_time_line lines[DASHIO_DISPLAY_TIME_GRAPH_LINES]; // In arrival order
	int64_t offset; // Seconds scrolled back from now
	uint8_t scale;  // enum dashio_display_time_scale
	bool zoomed;    // scale is set, else the layout's
};

struct dashio_display_time_graph {
	const char *y_label; // An axis's labels show only when it has a title, as the app's do
	const char *y_label_rt;
	float y_min, y_max;
	float y_min_rt, y_max_rt;
	struct dashio_display_time_lines *lines;
	uint8_t y_bars; // Grid lines
	uint8_t scale;  // enum dashio_display_time_scale
	bool key_left;  // The key top left, else top right
};

/* An Event Log's event: "\t<id>\tLOG\t<control>\t<time>\t<colour>\t<line>..." */
struct dashio_display_event {
	int64_t time; // Seconds since 1970 UTC, 0 for none
	dashio_display_color_t color;
	char text[DASHIO_DISPLAY_EVENT_LOG_TEXT]; // Its lines, each ended by a newline
};

/* What an Event Log keeps: its events, oldest first */
struct dashio_display_events {
	struct dashio_display_event events[DASHIO_DISPLAY_EVENT_LOG_EVENTS];
	uint16_t count;
};

/*
 * A Table's row: "\t<id>\tTBL\t<control>\t<row>\t<value>...\t<label>\t<units>", the fields
 * after the row number kept as they came, tab separated
 */
struct dashio_display_table_row {
	char text[DASHIO_DISPLAY_TABLE_ROW_TEXT];
	uint8_t fields; // 0 for no row
};

struct dashio_display_table {
	const char *const *headings;           // The columns', the label's first
	struct dashio_display_table_row *rows; // DASHIO_DISPLAY_TABLE_ROWS
	/* The layout's row headings, as rows: the labels until the device sends the rows */
	const char *const *row_headings;
	uint8_t num_headings;
	uint8_t num_row_headings;
	uint8_t columns;    // The label's and the values', 1 to 10
	uint8_t font_size;  // Points
	uint8_t label_pcnt; // The label column's width, percent of the table's
	uint8_t precision;  // Significant figures, 0 for off
};

struct dashio_display_color_picker {
	bool spectrum;        // PickerStyle SPEC, else the wheel
	bool send_on_release; // Else sent as the finger moves
};

struct dashio_display_selector {
	const char *const *items;
	uint8_t num_items;
};

/* A Menu or ButtonGroup */
struct dashio_display_container {
	const char *icon;
	const char *text;
	bool highlight;
	bool grid; // A ButtonGroup's buttons in a grid (gridView), else in rows
};

struct dashio_display_control {
	const char *id;
	uint64_t id_hash; // fnv1a_hash() of id, to find the control a message is for
	dashio_controls_t type;
	const char *title;
	uint16_t x, y, width, height; // In DASHIO_DISPLAY_RATIO_ONE of the view
	uint8_t title_pos;            // enum dashio_display_title_pos
	uint8_t view;                 // The view it's in (in its container's view, if it has one)
	uint16_t container; // The Menu or ButtonGroup it's in, or DASHIO_DISPLAY_NO_CONTAINER
	union {
		struct dashio_display_dial dial;
		struct dashio_display_button button;
		struct dashio_display_slider slider;
		struct dashio_display_knob knob;
		struct dashio_display_text text;
		struct dashio_display_label label;
		struct dashio_display_selector selector;
		struct dashio_display_direction direction;
		struct dashio_display_chart chart;
		struct dashio_display_time_graph time_graph;
		struct dashio_display_events *event_log;
		struct dashio_display_table table;
		struct dashio_display_color_picker color_picker;
		struct dashio_display_container container;
	} params; // By type; nothing for a type the screen doesn't draw
};

struct dashio_display_view {
	const char *id;
	const char *title;
	const char *icon;
	dashio_display_color_t color;      // The view's background
	dashio_display_color_t ctrl_color; // Controls' foreground
	dashio_display_color_t ctrl_border_color;
	dashio_display_color_t ctrl_bkgnd_color;
	dashio_display_color_t ctrl_title_box_color;
	dashio_display_color_t ctrl_tap_color; // What can be tapped, NONE for the control colour
	uint8_t ctrl_bkgnd_transparency;       // 0 to 100
	uint8_t ctrl_title_box_transparency;
	uint8_t ctrl_title_font_size;
	uint8_t ctrl_max_font_size;
	uint8_t num_columns; // Of the Dash app's columns the view is wide
	uint8_t grid_columns;
	uint8_t grid_rows;
	bool borders; // DeviceViewStyle BORDERS, else BASIC
	uint16_t
		first_control; // Its controls are first_control to first_control + num_controls - 1
	uint16_t num_controls;
};

struct dashio_display_layout {
	const char *source; // The layout it came from, e.g. "config_1.c64"
	const struct dashio_display_view *views;
	const struct dashio_display_control *controls; // By view, in the layout's order
	/* DASHIO_DISPLAY_STATE_SLOTS slots for each control, by its index, then slot */
	char (*states)[DASHIO_DISPLAY_STATE_SIZE];
	uint16_t num_views;
	uint16_t num_controls;
	bool mini; // Its mini device view (one view), filling the screen, display only
};

/*
 * An icon, as the build made it from the Dash app's SVG: alpha, size by size pixels, a row at a
 * time. The build makes each icon the layout uses at the size each control draws it
 * (CONFIG_DASHIO_DISPLAY_ICONS_ALL: every icon at those sizes).
 */
struct dashio_display_icon {
	const uint8_t *alpha;
	uint16_t size;
	uint8_t name; // In dashio_display_icon_names[]
};

/* The app's icon names, in its order: a message may give one by its index */
extern const char *const dashio_display_icon_names[];
extern const uint8_t dashio_display_num_icon_names;

/* The icons made, by name, then size, smallest first */
extern const struct dashio_display_icon dashio_display_icons[];
extern const uint16_t dashio_display_num_icons;

/* The Dash app's colours, 0xRRGGBB, by the index messages give them by */
extern const uint32_t dashio_display_palette[];
extern const uint8_t dashio_display_palette_size;
extern const char *const dashio_display_palette_names[]; // Upper case, without spaces

/* The layout the build wrote */
extern const struct dashio_display_layout dashio_display_layout;

/*
 * The control a message is for, or NULL if the layout doesn't show it. A Knob's dial (KBDL), a
 * Slider's bar (BAR) and a TextBox's caption (TXTC) are for the Knob, Slider and TextBox.
 */
/* A control type's second message type (KBDL, BAR, TXTC), or DASHIO_CONTROL_INVALID */
dashio_controls_t dashio_display_second_type(dashio_controls_t control_type);

const struct dashio_display_control *
dashio_display_layout_find(const struct dashio_display_layout *layout, dashio_controls_t type,
			   const char *control_id);

#endif /* DASHIO_DISPLAY_LAYOUT_H */
