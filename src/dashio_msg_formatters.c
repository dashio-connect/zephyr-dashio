/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The messages the device sends, formatted into a caller's buffer. Each make_*() function returns
 * the message's length, -ENOMEM if it doesn't fit the buffer, or -EINVAL for a bad argument.
 */

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <dashio_conn.h>
#include <dashio_defines.h>
#include <dashio_internals.h>
#include <time.h>
#include <zephyr/sys/clock.h>
#include <zephyr/sys/util.h>
#if __has_include(<zephyr/app_version.h>) /* Only when the application has a VERSION file */
#include <zephyr/app_version.h>
#endif

#define SMALLEST_FLOAT_VALUE 1.0e-11f
#define DASHIO_UTC_TIME_LEN  sizeof("2026-10-20T01:02:03Z")
#define VALUE_STR_LEN        16 /* A float as format_float() writes it */

extern dashio_device_t dashio_device;

/*
 * Builds a message piece by piece. A piece that doesn't fit marks the message as overflowed, and
 * the pieces after it are skipped, so a formatter checks only once, at the end (msg_end()).
 */
struct msg_writer {
	char *buf;
	size_t size;
	size_t len;
	bool overflow;
};

#define MSG_WRITER(buf_, size_) {.buf = (buf_), .size = ((size_) > 0) ? (size_) : 0}

static void msg_vprintf(struct msg_writer *w, const char *fmt, va_list args)
{
	if (w->overflow) {
		return;
	}
	size_t room = w->size - w->len;
	int ret = vsnprintf(w->buf + w->len, room, fmt, args);

	if (ret < 0 || (size_t)ret >= room) {
		w->overflow = true;
		return;
	}
	w->len += ret;
}

static __printf_like(2, 3) void msg_printf(struct msg_writer *w, const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	msg_vprintf(w, fmt, args);
	va_end(args);
}

/*
 * Free text, without the tabs and line ends that would split the message. Text that doesn't fit is
 * cut short to the end of the buffer, so the next piece overflows: text is never a message's last.
 */
static void msg_text(struct msg_writer *w, const char *text)
{
	if (!w->overflow) {
		w->len += sanitize_string(w->buf + w->len, text, w->size - w->len);
	}
}

/* The message's length, or -ENOMEM if it didn't fit */
static int msg_end(const struct msg_writer *w)
{
	return w->overflow ? -ENOMEM : (int)w->len;
}

/* A whole message: "\t<device ID>" then fmt */
static __printf_like(3, 4) int device_msg(char *result_msg, ssize_t result_msg_len, const char *fmt,
					  ...)
{
	struct msg_writer w = MSG_WRITER(result_msg, result_msg_len);
	va_list args;

	msg_printf(&w, "\t%s", dashio_device.device_id);
	va_start(args, fmt);
	msg_vprintf(&w, fmt, args);
	va_end(args);
	return msg_end(&w);
}

/* The time now as "2026-10-20T01:02:03Z". False, and "", until the Dash server has set the clock.
 */
static bool format_utc_now(char *buf, size_t len)
{
	struct timespec now;
	struct tm utc;

	buf[0] = '\0';
	if (sys_clock_gettime(SYS_CLOCK_REALTIME, &now) != 0 || now.tv_sec < DASHIO_VALID_TIME ||
	    gmtime_r(&now.tv_sec, &utc) == NULL) {
		return false;
	}
	return strftime(buf, len, "%Y-%m-%dT%H:%M:%SZ", &utc) > 0;
}

/*
 * A number as python-dashio's format_value() sends it: digits significant digits, in exponent
 * notation only when very large or small ("7", "42.5", "0.75", "1.2346e+05"), 0 below 1e-11.
 */
void format_float_digits(char *buffer, size_t buffer_len, float value, int digits)
{
	if (isnan(value)) {
		snprintf(buffer, buffer_len, "nan");
	} else if (fabsf(value) < SMALLEST_FLOAT_VALUE) {
		snprintf(buffer, buffer_len, "0");
	} else {
		snprintf(buffer, buffer_len, "%.*g", digits, (double)value);
	}
}

void format_float(char *buffer, size_t buffer_len, float value)
{
	format_float_digits(buffer, buffer_len, value, DASHIO_FLOAT_DIGITS);
}

/* A control's value: "\t<device ID>\t<type>\t<control>\t<value>\n" */
static int value_msg(const char *type, const char *control_id, float value, char *result_msg,
		     ssize_t result_msg_len)
{
	char value_str[VALUE_STR_LEN];

	format_float(value_str, sizeof(value_str), value);
	return device_msg(result_msg, result_msg_len, "\t%s\t%s\t%s\n", type, control_id,
			  value_str);
}

/* A control with no value to show: "\t<device ID>\t<type>\t<control>\tna\n" */
static int inactive_msg(const char *type, const char *control_id, char *result_msg,
			ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\t%s\t%s\tna\n", type, control_id);
}

/* System messages */

/*
 * After the name, a JSON object: the layout's hash ("lh", left out with no layout), the device
 * setup ("ds": the product type's letters, then dashio_device_setup() in decimal), the security
 * level ("sec") on the connections with the handshake (BLE, TCP, when their security is on), as
 * the Dash app starts it on any connection but MQTT that reports one, and the application's
 * version ("fw", from its VERSION file), as MCUboot and firmware updates have it.
 */
int make_who_msg(const char *device_type, const char *device_name, const char *layout_hash,
		 bool with_security, char *result_msg, ssize_t result_msg_len)
{
	struct msg_writer w = MSG_WRITER(result_msg, result_msg_len);

	msg_printf(&w, "\t%s\tWHO\t%s\t%s\t{", dashio_device.device_id, device_type, device_name);
	if (layout_hash[0] != '\0') {
		msg_printf(&w, "\"lh\":\"%s\",", layout_hash);
	}
	msg_printf(&w, "\"ds\":\"" CONFIG_DASHIO_SETUP_PRODUCT_TYPE "%u\"", dashio_device_setup());
#if IS_ENABLED(CONFIG_DASHIO_SECURITY)
	if (with_security) {
		msg_printf(&w, ",\"sec\":\"%s\"", dashio_sec_level());
	}
#else
	ARG_UNUSED(with_security);
#endif
#ifdef APP_VERSION_TWEAK_STRING
	msg_printf(&w, ",\"fw\":\"%s\"", APP_VERSION_TWEAK_STRING);
#endif
	msg_printf(&w, "}\n");
	return msg_end(&w);
}

int make_ste_msg(const char *control_type, const char *control_id, char *result_msg,
		 ssize_t result_msg_len)
{
	if (control_id == NULL) {
		return device_msg(result_msg, result_msg_len, "\tSTE\t%s\n", control_type);
	}
	return device_msg(result_msg, result_msg_len, "\tSTE\t%s\t%s\n", control_type, control_id);
}

int make_clk_request_msg(char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tCLK\n");
}

int make_connect_msg(char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tCONNECT\n");
}

int make_name_msg(const char *device_name, char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tNAME\t%s\n", device_name);
}

int make_wifi_msg(char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tWIFI\n");
}

int make_dashio_msg(char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tDASHIO\n");
}

/* A CFG reply with the layout in it, up to the layout: for the Dash server, which keeps a copy */
int make_cfg_msg_hdr(const char *app_id, char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tCFG\t%s\tC64\t", app_id);
}

int make_cfg_du_msg(const char *app_id, char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tCFG\t%s\tC64DU\n", app_id);
}

int make_alarm_msg(const char *alarm_id, const char *header, const char *body, char *result_msg,
		   ssize_t result_msg_len)
{
	struct msg_writer w = MSG_WRITER(result_msg, result_msg_len);

	msg_printf(&w, "\t%s\tALM\t%s\t", dashio_device.device_id, alarm_id);
	msg_text(&w, header);
	msg_printf(&w, "\t");
	msg_text(&w, body);
	msg_printf(&w, "\n");
	return msg_end(&w);
}

/* Logged values */

/*
 * An event log entry: "\t<id>\tLOG\t<control>\t<time>\t<color>\t<line>...\n". The time is empty
 * until the Dash server has set the clock.
 */
int make_event_log_msg(const char *control_id, dashio_color_t color, const char *const *lines,
		       size_t line_count, char *result_msg, ssize_t result_msg_len)
{
	struct msg_writer w = MSG_WRITER(result_msg, result_msg_len);
	char time[DASHIO_UTC_TIME_LEN];

	(void)format_utc_now(time, sizeof(time));
	msg_printf(&w, "\t%s\tLOG\t%s\t%s\t%s", dashio_device.device_id, control_id, time,
		   dashio_color_to_str(color));
	for (size_t i = 0; i < line_count; i++) {
		msg_printf(&w, "\t");
		msg_text(&w, lines[i]);
	}
	msg_printf(&w, "\n");
	return msg_end(&w);
}

/* A map waypoint: "\t<id>\tMAP\t<control>\t<track>\t<latitude>,<longitude>\n" */
int make_map_waypoint_msg(const char *control_id, const char *track_id, double latitude,
			  double longitude, char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tMAP\t%s\t%s\t%.6f,%.6f\n", control_id,
			  track_id, latitude, longitude);
}

/* A time graph line's axis, as the Dash app reads it */
static const char *time_graph_axis(char axis_side)
{
	switch (axis_side) {
	case 'l':
	case 'L':
		return "LEFT";
	case 'r':
	case 'R':
		return "RIGHT";
	default:
		return NULL;
	}
}

/*
 * A time graph line with one new point:
 * "\t<id>\tTGRPH\t<control>\tBRDCST\t<line>\t<name>\t<type>\t<color>\t<axis>\t<time>,<value>\n".
 * A point needs the time, so until the Dash server has set the clock only the line is sent.
 */
static int time_graph_point_msg(const char *control_id, const char *line_id, const char *line_name,
				const char *line_type, dashio_color_t text_color, char axis_side,
				const char *value, char *result_msg, ssize_t result_msg_len)
{
	const char *axis = time_graph_axis(axis_side);
	char time[DASHIO_UTC_TIME_LEN];
	bool clock_set = format_utc_now(time, sizeof(time));

	if (axis == NULL) {
		return -EINVAL;
	}
	return device_msg(
		result_msg, result_msg_len, "\tTGRPH\t%s\tBRDCST\t%s\t%s\t%s\t%s\t%s%s%s%s%s\n",
		control_id, line_id, line_name, line_type, dashio_color_to_str(text_color), axis,
		clock_set ? "\t" : "", time, clock_set ? "," : "", clock_set ? value : "");
}

int make_time_graph_bar_send_msg(const char *control_id, const char *line_id, const char *line_name,
				 dashio_color_t text_color, char axis_side, float value,
				 char *result_msg, ssize_t result_msg_len)
{
	char value_str[VALUE_STR_LEN];

	format_float(value_str, sizeof(value_str), value);
	return time_graph_point_msg(control_id, line_id, line_name, "BAR", text_color, axis_side,
				    value_str, result_msg, result_msg_len);
}

int make_time_graph_bool_send_msg(const char *control_id, const char *line_id,
				  const char *line_name, dashio_color_t text_color, char axis_side,
				  bool value, char *result_msg, ssize_t result_msg_len)
{
	return time_graph_point_msg(control_id, line_id, line_name, "BOOL", text_color, axis_side,
				    value ? "T" : "F", result_msg, result_msg_len);
}

int make_time_graph_line_send_msg(const char *control_id, const char *line_id,
				  const char *line_name, dashio_color_t text_color, char axis_side,
				  float value, char *result_msg, ssize_t result_msg_len)
{
	char value_str[VALUE_STR_LEN];

	format_float(value_str, sizeof(value_str), value);
	return time_graph_point_msg(control_id, line_id, line_name, "LINE", text_color, axis_side,
				    value_str, result_msg, result_msg_len);
}

int make_time_graph_delete_send_msg(const char *control_id, const char *line_id,
				    const char *line_name, char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tTGRPH\t%s\tBRDCST\t%s\t%s\tDEL\n",
			  control_id, line_id, line_name);
}

/* Controls' states */

int make_audio_visual_display_msg(const char *control_id, const char *url, char *result_msg,
				  ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tAVD\t%s\t%s\n", control_id, url);
}

static const char *button_state_str(dashio_button_state btn_state)
{
	switch (btn_state) {
	case DASHIO_BUTTON_ON:
		return "ON";
	case DASHIO_BUTTON_OFF:
		return "OFF";
	case DASHIO_BUTTON_FLASH:
		return "FLASH";
	default:
		return NULL;
	}
}

/* The icons' names, as the Dash app reads them */
static const char *const icon_names[] = {
	[DASHIO_ICON_NONE] = "None",
	[DASHIO_ICON_DOT] = "Dot",
	[DASHIO_ICON_UP] = "Up",
	[DASHIO_ICON_DOWN] = "Down",
	[DASHIO_ICON_LEFT] = "Left",
	[DASHIO_ICON_RIGHT] = "Right",
	[DASHIO_ICON_UP_LEFT] = "Up Left",
	[DASHIO_ICON_DOWN_LEFT] = "Down Left",
	[DASHIO_ICON_DOWN_RIGHT] = "Down Right",
	[DASHIO_ICON_UP_RIGHT] = "Up Right",
	[DASHIO_ICON_LEFT_DOUBLE] = "Left Double",
	[DASHIO_ICON_RIGHT_DOUBLE] = "Right Double",
	[DASHIO_ICON_BEGINNING] = "Beginning",
	[DASHIO_ICON_END] = "End",
	[DASHIO_ICON_PAUSE] = "Pause",
	[DASHIO_ICON_STOP] = "Stop",
	[DASHIO_ICON_PLAY] = "Play",
	[DASHIO_ICON_COG] = "Cog",
	[DASHIO_ICON_LIGHT_BULB] = "Light Bulb",
	[DASHIO_ICON_SPOTLIGHT] = "Spotlight",
	[DASHIO_ICON_ON_OFF] = "On Off",
	[DASHIO_ICON_REFRESH] = "Refresh",
	[DASHIO_ICON_TRASH] = "Trash",
	[DASHIO_ICON_MUSIC] = "Music",
	[DASHIO_ICON_SOUND] = "Sound",
	[DASHIO_ICON_SOUND_OFF] = "Sound Off",
	[DASHIO_ICON_BELL] = "Bell",
	[DASHIO_ICON_BELL_OFF] = "Bell Off",
	[DASHIO_ICON_ATTENTION_1] = "Attention 1",
	[DASHIO_ICON_ATTENTION_2] = "Attention 2",
	[DASHIO_ICON_CIRCLE] = "Circle",
	[DASHIO_ICON_SQUARE] = "Square",
	[DASHIO_ICON_TRIANGLE] = "Triangle",
	[DASHIO_ICON_TICK] = "Tick",
	[DASHIO_ICON_CROSS] = "Cross",
	[DASHIO_ICON_MAIL] = "Mail",
	[DASHIO_ICON_BOAT] = "Boat",
	[DASHIO_ICON_SAILBOAT] = "Sailboat",
	[DASHIO_ICON_CAR] = "Car",
	[DASHIO_ICON_BRIGHTNESS] = "Brightness",
	[DASHIO_ICON_TEMPERATURE] = "Temperature",
	[DASHIO_ICON_CLOUD] = "Cloud",
	[DASHIO_ICON_WEATHER] = "Weather",
	[DASHIO_ICON_LIGHTNING] = "Lightning",
	[DASHIO_ICON_DOOR_OPEN] = "Door Open",
	[DASHIO_ICON_DOOR_CLOSED] = "Door Closed",
	[DASHIO_ICON_BEDROOM] = "Bedroom",
	[DASHIO_ICON_GARAGE] = "Garage",
	[DASHIO_ICON_HOUSE] = "House",
	[DASHIO_ICON_LED] = "LED",
	[DASHIO_ICON_PADLOCK] = "Padlock",
	[DASHIO_ICON_PROPELLER_1] = "Propeller 1",
	[DASHIO_ICON_PROPELLER_2] = "Propeller 2",
	[DASHIO_ICON_FAN] = "Fan",
	[DASHIO_ICON_MENU] = "Menu",
	[DASHIO_ICON_ZOOM_IN] = "Zoom In",
	[DASHIO_ICON_ZOOM_OUT] = "Zoom Out",
	[DASHIO_ICON_RIGHT_DOUBLE_2] = "Right Double 2",
	[DASHIO_ICON_LOCATION] = "Location",
	[DASHIO_ICON_DIRECTION] = "Direction",
	[DASHIO_ICON_SWITCH] = "Switch",
	[DASHIO_ICON_GROUP] = "Group",
	[DASHIO_ICON_EVENT_LOG] = "Event Log",
};
BUILD_ASSERT(ARRAY_SIZE(icon_names) == DASHIO_ICON_EVENT_LOG + 1, "An icon has no name");

static const char *icon_str(dashio_icon icon)
{
	return ((size_t)icon < ARRAY_SIZE(icon_names)) ? icon_names[icon] : NULL;
}

/*
 * A Button's state: "\t<id>\tBTTN\t<control>\t<state>", then the icon and text when given (icon
 * NULL: neither; text NULL: no text), then "\n"
 */
static int button_msg(const char *control_id, dashio_button_state btn_state, const char *icon,
		      const char *text, char *result_msg, ssize_t result_msg_len)
{
	struct msg_writer w = MSG_WRITER(result_msg, result_msg_len);
	const char *state = button_state_str(btn_state);

	if (state == NULL) {
		return -EINVAL;
	}
	msg_printf(&w, "\t%s\tBTTN\t%s\t%s", dashio_device.device_id, control_id, state);
	if (icon != NULL) {
		msg_printf(&w, "\t%s", icon);
	}
	if (text != NULL) {
		msg_printf(&w, "\t");
		msg_text(&w, text);
	}
	msg_printf(&w, "\n");
	return msg_end(&w);
}

int make_button_state(const char *control_id, dashio_button_state btn_state, char *result_msg,
		      ssize_t result_msg_len)
{
	return button_msg(control_id, btn_state, NULL, NULL, result_msg, result_msg_len);
}

int make_button_state_icon(const char *control_id, dashio_button_state btn_state, dashio_icon icon,
			   char *result_msg, ssize_t result_msg_len)
{
	const char *icon_name = icon_str(icon);

	if (icon_name == NULL) {
		return -EINVAL;
	}
	return button_msg(control_id, btn_state, icon_name, NULL, result_msg, result_msg_len);
}

int make_button_state_icon_text(const char *control_id, const dashio_button_state btn_state,
				const dashio_icon icon, const char *text, char *result_msg,
				ssize_t result_msg_len)
{
	const char *icon_name = icon_str(icon);

	if (icon_name == NULL) {
		return -EINVAL;
	}
	/* An empty text, not none: the Dash app reads the field */
	return button_msg(control_id, btn_state, icon_name, (text != NULL) ? text : "", result_msg,
			  result_msg_len);
}

int make_color_picker_rgb(const char *control_id, uint8_t red, uint8_t green, uint8_t blue,
			  char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tCLR\t%s\t#%02x%02x%02x\n", control_id, red,
			  green, blue);
}

int make_dial_msg(const char *control_id, float dial_value, char *result_msg,
		  ssize_t result_msg_len)
{
	return value_msg("DIAL", control_id, dial_value, result_msg, result_msg_len);
}

int make_dial_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return inactive_msg("DIAL", control_id, result_msg, result_msg_len);
}

/* "\t<id>\tDIR\t<control>\t<value>\n", or with a text "...\t<value>\t<text>\n", as python-dashio */
int make_direction_msg(const char *control_id, float direction_value, const char *text,
		       char *result_msg, ssize_t result_msg_len)
{
	char value_str[VALUE_STR_LEN];
	char text_str[DASHIO_DIRECTION_TEXT_LEN + 1];

	format_float(value_str, sizeof(value_str), direction_value);
	(void)sanitize_string(text_str, text, sizeof(text_str));
	return device_msg(result_msg, result_msg_len, "\tDIR\t%s\t%s%s%s\n", control_id, value_str,
			  (text_str[0] != '\0') ? "\t" : "", text_str);
}

int make_direction_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return inactive_msg("DIR", control_id, result_msg, result_msg_len);
}

int make_knob_msg(const char *control_id, float knob_value, char *result_msg,
		  ssize_t result_msg_len)
{
	return value_msg("KNOB", control_id, knob_value, result_msg, result_msg_len);
}

int make_knob_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return inactive_msg("KNOB", control_id, result_msg, result_msg_len);
}

int make_knob_dial_msg(const char *control_id, float knob_dial_value, char *result_msg,
		       ssize_t result_msg_len)
{
	return value_msg("KBDL", control_id, knob_dial_value, result_msg, result_msg_len);
}

int make_knob_dial_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return inactive_msg("KBDL", control_id, result_msg, result_msg_len);
}

int make_selector_position_msg(const char *control_id, uint8_t position, char *result_msg,
			       ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tSLCTR\t%s\t%d\n", control_id, position);
}

int make_selector_list_msg(const char *control_id, uint8_t position, const char **selection_list,
			   size_t list_size, char *result_msg, ssize_t result_msg_len)
{
	struct msg_writer w = MSG_WRITER(result_msg, result_msg_len);

	msg_printf(&w, "\t%s\tSLCTR\t%s\t%d", dashio_device.device_id, control_id, position);
	for (size_t i = 0; i < list_size; i++) {
		msg_printf(&w, "\t%s", selection_list[i]);
	}
	msg_printf(&w, "\n");
	return msg_end(&w);
}

int make_slider_msg(const char *control_id, float slider_value, char *result_msg,
		    ssize_t result_msg_len)
{
	return value_msg("SLDR", control_id, slider_value, result_msg, result_msg_len);
}

int make_slider_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return inactive_msg("SLDR", control_id, result_msg, result_msg_len);
}

int make_single_bar_msg(const char *control_id, float bar_value, char *result_msg,
			ssize_t result_msg_len)
{
	return value_msg("BAR", control_id, bar_value, result_msg, result_msg_len);
}

int make_single_bar_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return inactive_msg("BAR", control_id, result_msg, result_msg_len);
}

int make_double_bar_msg(const char *control_id, float bar1_value, float bar2_value,
			char *result_msg, ssize_t result_msg_len)
{
	char value1_str[VALUE_STR_LEN];
	char value2_str[VALUE_STR_LEN];

	format_float(value1_str, sizeof(value1_str), bar1_value);
	format_float(value2_str, sizeof(value2_str), bar2_value);
	return device_msg(result_msg, result_msg_len, "\tBAR\t%s\t%s\t%s\n", control_id, value1_str,
			  value2_str);
}

int make_double_bar_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tBAR\t%s\tna\tna\n", control_id);
}

/* A TextBox's text (TEXT) or caption (TXTC): "\t<id>\t<type>\t<control>\t<text>\t<color>\n" */
static int text_msg(const char *type, const char *control_id, const char *text,
		    dashio_color_t text_color, char *result_msg, ssize_t result_msg_len)
{
	struct msg_writer w = MSG_WRITER(result_msg, result_msg_len);

	msg_printf(&w, "\t%s\t%s\t%s\t", dashio_device.device_id, type, control_id);
	msg_text(&w, text);
	msg_printf(&w, "\t%s\n", dashio_color_to_str(text_color));
	return msg_end(&w);
}

int make_text_box_msg(const char *control_id, char *textbox_text, dashio_color_t text_color,
		      char *result_msg, ssize_t result_msg_len)
{
	return text_msg("TEXT", control_id, textbox_text, text_color, result_msg, result_msg_len);
}

int make_text_box_caption_msg(const char *control_id, const char *caption,
			      dashio_color_t text_color, char *result_msg, ssize_t result_msg_len)
{
	return text_msg("TXTC", control_id, caption, text_color, result_msg, result_msg_len);
}

/* DATA messages: OTA and layouts */

static int data_msg(const char *data_type, const char *message_type, const char *json,
		    char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tDATA\t%s\t%s\t%s\n", data_type,
			  message_type, json);
}

int make_ota_status_msg(const char *msg, char *result_msg, ssize_t result_msg_len)
{
	return data_msg("OTA", "STATUS", msg, result_msg, result_msg_len);
}

/* The progress as the Dash app reads it, e.g. "1.5" */
int make_ota_status_percent_msg(float percent, char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tDATA\tOTA\tSTATUS\t%.1f\n",
			  (double)percent);
}

int make_ota_err_msg(dashio_data_error_code_t err, char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tDATA\tOTA\tERR\t%d\n", err);
}

int make_ota_svr_upd_msg(const char *json, char *result_msg, ssize_t result_msg_len)
{
	return data_msg("OTA", "SVR_UPD", json, result_msg, result_msg_len);
}

int make_ota_svr_info_msg(const char *json, char *result_msg, ssize_t result_msg_len)
{
	return data_msg("OTA", "SVR_INFO", json, result_msg, result_msg_len);
}

int make_ota_request_msg(const char *json, char *result_msg, ssize_t result_msg_len)
{
	return data_msg("OTA", "REQUEST", json, result_msg, result_msg_len);
}

int make_ota_update_msg(const char *json, char *result_msg, ssize_t result_msg_len)
{
	return data_msg("OTA", "UPDATE", json, result_msg, result_msg_len);
}

int make_cfg_get_msg(const char *json, const char *data, char *result_msg, ssize_t result_msg_len)
{
	return device_msg(result_msg, result_msg_len, "\tDATA\tCFG\tGET\t%s\t%s\n", json, data);
}
