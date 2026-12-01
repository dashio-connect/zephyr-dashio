/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <math.h>
#include <stdio.h>
#include <dashio_defines.h>
#include <dashio_internals.h>
#include <time.h>
#include <zephyr/sys/clock.h>

#define SMALLEST_FLOAT_VALUE 1.0e-11f
#define DASHIO_UTC_TIME_LEN  sizeof("2026-10-20T01:02:03Z")

extern dashio_device_t dashio_device;

/* snprintf()'s result as a message length: -ENOMEM if it didn't fit the buffer */
static int fit(int ret, ssize_t len)
{
	return (ret >= 0 && (ssize_t)ret < len) ? ret : -ENOMEM;
}

/* The time now as "2026-10-20T01:02:03Z". False, and "", until the Dash server has set the clock. */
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

int make_who_msg(const char *device_type, const char *device_name, const char *revision,
		 bool with_security, char *result_msg, ssize_t result_msg_len)
{
	int ret;

#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
	/*
	 * The security level goes at the end on BLE only, the one connection with the handshake: the
	 * Dash app starts it on any other connection that reports one (TCP), and couldn't finish it
	 */
	if (with_security) {
		ret = snprintk(result_msg, result_msg_len, "\t%s\tWHO\t%s\t%s\t%s\t%s\n",
			       dashio_device.device_id, device_type, device_name, revision,
			       dashio_ble_sec_level());
		return fit(ret, result_msg_len);
	}
#else
	ARG_UNUSED(with_security);
#endif
	ret = snprintk(result_msg, result_msg_len, "\t%s\tWHO\t%s\t%s\t%s\n",
		       dashio_device.device_id, device_type, device_name, revision);
	return fit(ret, result_msg_len);
}

int make_ste_msg(const char *control_type, const char *control_id, char *result_msg,
		 ssize_t result_msg_len)
{
	int ret;

	if (control_id == NULL) {
		ret = snprintk(result_msg, result_msg_len, "\t%s\tSTE\t%s\n",
			       dashio_device.device_id, control_type);
	} else {
		ret = snprintk(result_msg, result_msg_len, "\t%s\tSTE\t%s\t%s\n",
			       dashio_device.device_id, control_type, control_id);
	}
	return fit(ret, result_msg_len);
}

int make_clk_request_msg(char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%s\tCLK\n", dashio_device.device_id);
	return fit(ret, result_msg_len);
}

int make_base_dash_reply(const char *cmd, char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%s\t%s\n", dashio_device.device_id,
			   cmd);
	return fit(ret, result_msg_len);
}

int make_connect_msg(char *result_msg, ssize_t result_msg_len)
{
	return make_base_dash_reply("CONNECT", result_msg, result_msg_len);
}

int make_name_msg(const char *device_name, char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%s\tNAME\t%s\n",
			   dashio_device.device_id, device_name);
	return fit(ret, result_msg_len);
}

int make_wifi_msg(char *result_msg, ssize_t result_msg_len)
{
	return make_base_dash_reply("WIFI", result_msg, result_msg_len);
}

int make_dashio_msg(char *result_msg, ssize_t result_msg_len)
{
	return make_base_dash_reply("DASHIO", result_msg, result_msg_len);
}

/* A CFG reply with the layout in it, up to the layout: for the Dash server, which keeps a copy */
int make_cfg_msg_hdr(const char *app_id, char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%s\tCFG\t%s\tC64\t",
			   dashio_device.device_id, app_id);
	return fit(ret, result_msg_len);
}

int make_cfg_du_msg(const char *app_id, char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%s\tCFG\t%s\tC64DU\n",
			   dashio_device.device_id, app_id);
	return fit(ret, result_msg_len);
}

int make_alarm_msg(const char *alarm_id, const char *header, const char *body, char *result_msg,
		   ssize_t result_msg_len)
{
	ssize_t remaining = result_msg_len;
	char *ptr = result_msg;
	int ret;

	ret = snprintk(ptr, remaining, "\t%s\tALM\t%s\t", dashio_device.device_id, alarm_id);
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;
	remaining -= ret;

	ret = sanitize_string(ptr, header, remaining);
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;
	remaining -= ret;

	ret = snprintk(ptr, remaining, "\t");
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;
	remaining -= ret;

	ret = sanitize_string(ptr, body, remaining);
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;
	remaining -= ret;

	ret = snprintk(ptr, remaining, "\n");
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;

	return ptr - result_msg;
}

/*
 * An event log entry: "\t<id>\tLOG\t<control>\t<time>\t<color>\t<line>...\n". The time is empty
 * until the Dash server has set the clock.
 */
int make_event_log_msg(const char *control_id, dashio_color_t color, const char *const *lines,
		       size_t line_count, char *result_msg, ssize_t result_msg_len)
{
	char time[DASHIO_UTC_TIME_LEN] = "";
	ssize_t remaining = result_msg_len;
	char *ptr = result_msg;

	(void)format_utc_now(time, sizeof(time));
	int ret = snprintk(ptr, remaining, "\t%s\tLOG\t%s\t%s\t%s", dashio_device.device_id,
			   control_id, time, dashio_color_to_str(color));
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;
	remaining -= ret;
	for (size_t i = 0; i < line_count; i++) {
		if (remaining < 2) {
			return -ENOMEM;
		}
		*ptr++ = '\t';
		remaining--;
		ret = sanitize_string(ptr, lines[i], remaining);
		ptr += ret;
		remaining -= ret;
	}
	if (remaining < 2) { // The newline and the terminator
		return -ENOMEM;
	}
	*ptr++ = '\n';
	*ptr = '\0';
	return ptr - result_msg;
}

/* A map waypoint: "\t<id>\tMAP\t<control>\t<track>\t<latitude>,<longitude>\n" */
int make_map_waypoint_msg(const char *control_id, const char *track_id, double latitude,
			  double longitude, char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintf(result_msg, result_msg_len, "\t%s\tMAP\t%s\t%s\t%.6f,%.6f\n",
			   dashio_device.device_id, control_id, track_id, latitude, longitude);

	return fit(ret, result_msg_len);
}

int make_audio_visual_display_msg(const char *control_id, const char *url, char *result_msg,
				  ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%s\tAVD\t%s\t%s\n",
			   dashio_device.device_id, control_id, url);
	return fit(ret, result_msg_len);
}

static char *get_button_state_str(dashio_button_state btn_state)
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

int make_button_state(const char *control_id, dashio_button_state btn_state, char *result_msg,
		      ssize_t result_msg_len)
{
	const char *state_str = get_button_state_str(btn_state);
	if (state_str == NULL) {
		return -EINVAL; // Invalid button state
	}
	int ret = snprintf(result_msg, result_msg_len, "\t%s\tBTTN\t%s\t%s\n",
			   dashio_device.device_id, control_id, state_str);
	return fit(ret, result_msg_len);
}

static const char *get_icon_str(dashio_icon icon)
{
	switch (icon) {
	case DASHIO_ICON_NONE:
		return "None";
	case DASHIO_ICON_DOT:
		return "Dot";
	case DASHIO_ICON_UP:
		return "Up";
	case DASHIO_ICON_DOWN:
		return "Down";
	case DASHIO_ICON_LEFT:
		return "Left";
	case DASHIO_ICON_RIGHT:
		return "Right";
	case DASHIO_ICON_UP_LEFT:
		return "Up Left";
	case DASHIO_ICON_DOWN_LEFT:
		return "Down Left";
	case DASHIO_ICON_DOWN_RIGHT:
		return "Down Right";
	case DASHIO_ICON_UP_RIGHT:
		return "Up Right";
	case DASHIO_ICON_LEFT_DOUBLE:
		return "Left Double";
	case DASHIO_ICON_RIGHT_DOUBLE:
		return "Right Double";
	case DASHIO_ICON_BEGINNING:
		return "Beginning";
	case DASHIO_ICON_END:
		return "End";
	case DASHIO_ICON_PAUSE:
		return "Pause";
	case DASHIO_ICON_STOP:
		return "Stop";
	case DASHIO_ICON_PLAY:
		return "Play";
	case DASHIO_ICON_COG:
		return "Cog";
	case DASHIO_ICON_LIGHT_BULB:
		return "Light Bulb";
	case DASHIO_ICON_SPOTLIGHT:
		return "Spotlight";
	case DASHIO_ICON_ON_OFF:
		return "On Off";
	case DASHIO_ICON_REFRESH:
		return "Refresh";
	case DASHIO_ICON_TRASH:
		return "Trash";
	case DASHIO_ICON_MUSIC:
		return "Music";
	case DASHIO_ICON_SOUND:
		return "Sound";
	case DASHIO_ICON_SOUND_OFF:
		return "Sound Off";
	case DASHIO_ICON_BELL:
		return "Bell";
	case DASHIO_ICON_BELL_OFF:
		return "Bell Off";
	case DASHIO_ICON_ATTENTION_1:
		return "Attention 1";
	case DASHIO_ICON_ATTENTION_2:
		return "Attention 2";
	case DASHIO_ICON_CIRCLE:
		return "Circle";
	case DASHIO_ICON_SQUARE:
		return "Square";
	case DASHIO_ICON_TRIANGLE:
		return "Triangle";
	case DASHIO_ICON_TICK:
		return "Tick";
	case DASHIO_ICON_CROSS:
		return "Cross";
	case DASHIO_ICON_MAIL:
		return "Mail";
	case DASHIO_ICON_BOAT:
		return "Boat";
	case DASHIO_ICON_SAILBOAT:
		return "Sailboat";
	case DASHIO_ICON_CAR:
		return "Car";
	case DASHIO_ICON_BRIGHTNESS:
		return "Brightness";
	case DASHIO_ICON_TEMPERATURE:
		return "Temperature";
	case DASHIO_ICON_CLOUD:
		return "Cloud";
	case DASHIO_ICON_WEATHER:
		return "Weather";
	case DASHIO_ICON_LIGHTNING:
		return "Lightning";
	case DASHIO_ICON_DOOR_OPEN:
		return "Door Open";
	case DASHIO_ICON_DOOR_CLOSED:
		return "Door Closed";
	case DASHIO_ICON_BEDROOM:
		return "Bedroom";
	case DASHIO_ICON_GARAGE:
		return "Garage";
	case DASHIO_ICON_HOUSE:
		return "House";
	case DASHIO_ICON_LED:
		return "LED";
	case DASHIO_ICON_PADLOCK:
		return "Padlock";
	case DASHIO_ICON_PROPELLER_1:
		return "Propeller 1";
	case DASHIO_ICON_PROPELLER_2:
		return "Propeller 2";
	case DASHIO_ICON_FAN:
		return "Fan";
	case DASHIO_ICON_MENU:
		return "Menu";
	case DASHIO_ICON_ZOOM_IN:
		return "Zoom In";
	case DASHIO_ICON_ZOOM_OUT:
		return "Zoom Out";
	case DASHIO_ICON_RIGHT_DOUBLE_2:
		return "Right Double 2";
	case DASHIO_ICON_LOCATION:
		return "Location";
	case DASHIO_ICON_DIRECTION:
		return "Direction";
	case DASHIO_ICON_SWITCH:
		return "Switch";
	case DASHIO_ICON_GROUP:
		return "Group";
	case DASHIO_ICON_EVENT_LOG:
		return "Event Log";
	default:
		return NULL;
	}
}

int make_button_state_icon(const char *control_id, dashio_button_state btn_state, dashio_icon icon,
			   char *result_msg, ssize_t result_msg_len)
{
	const char *state_str = get_button_state_str(btn_state);
	const char *icon_str = get_icon_str(icon);
	if (state_str == NULL) {
		return -EINVAL; // Invalid button state
	}
	int ret = snprintk(result_msg, result_msg_len, "\t%s\tBTTN\t%s\t%s\t%s\n",
			   dashio_device.device_id, control_id, state_str, icon_str);

	return fit(ret, result_msg_len);
}

int make_button_state_icon_text(const char *control_id, const dashio_button_state btn_state,
				const dashio_icon icon, const char *text, char *result_msg,
				ssize_t result_msg_len)
{
	const char *state_str = get_button_state_str(btn_state);
	const char *icon_str = get_icon_str(icon);
	if ((state_str == NULL) || (icon_str == NULL)) {
		return -EINVAL; // Invalid button or icon
	}

	ssize_t remaining = result_msg_len;
	char *ptr = result_msg;
	int ret;

	ret = snprintk(ptr, remaining, "\t%s\tBTTN\t%s\t%s\t%s\t",
		       dashio_device.device_id, control_id, state_str, icon_str);
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;
	remaining -= ret;

	ret = sanitize_string(ptr, text, remaining);
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;
	remaining -= ret;

	ret = snprintk(ptr, remaining, "\n");
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;

	return ptr - result_msg;
}

int make_color_picker_rgb(const char *control_id, uint8_t red, uint8_t green, uint8_t blue,
			  char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintf(result_msg, result_msg_len, "\t%s\tCLR\t%s\t#%02x%02x%02x\n",
			   dashio_device.device_id, control_id, red, green, blue);

	return fit(ret, result_msg_len);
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

int make_inactive_msg(const char *control_id, const char *control_type, char *result_msg,
		      ssize_t result_msg_len)
{
	int ret = snprintf(result_msg, result_msg_len, "\t%s\t%s\t%s\tna\n",
			   dashio_device.device_id, control_type, control_id);
	return fit(ret, result_msg_len);
}

int make_dial_msg(const char *control_id, float dial_value, char *result_msg,
		  ssize_t result_msg_len)
{
	char dial_value_str[16];
	format_float(dial_value_str, sizeof(dial_value_str), dial_value);
	int ret = snprintf(result_msg, result_msg_len, "\t%s\tDIAL\t%s\t%s\n",
			   dashio_device.device_id, control_id, dial_value_str);
	return fit(ret, result_msg_len);
}

int make_dial_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return make_inactive_msg(control_id, "DIAL", result_msg, result_msg_len);
}

/* "\t<id>\tDIR\t<control>\t<value>\n", or with a text "...\t<value>\t<text>\n", as python-dashio */
int make_direction_msg(const char *control_id, float direction_value, const char *text,
		       char *result_msg, ssize_t result_msg_len)
{
	char direction_value_str[16];
	char text_str[DASHIO_DIRECTION_TEXT_LEN + 1] = "";

	format_float(direction_value_str, sizeof(direction_value_str), direction_value);
	(void)sanitize_string(text_str, text, sizeof(text_str));
	int ret = snprintf(result_msg, result_msg_len, "\t%s\tDIR\t%s\t%s%s%s\n",
			   dashio_device.device_id, control_id, direction_value_str,
			   text_str[0] != '\0' ? "\t" : "", text_str);

	return fit(ret, result_msg_len);
}

int make_direction_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return make_inactive_msg(control_id, "DIR", result_msg, result_msg_len);
}

int make_knob_msg(const char *control_id, float knob_value, char *result_msg,
		  ssize_t result_msg_len)
{
	char knob_value_str[16];
	format_float(knob_value_str, sizeof(knob_value_str), knob_value);
	int ret = snprintf(result_msg, result_msg_len, "\t%s\tKNOB\t%s\t%s\n",
			   dashio_device.device_id, control_id, knob_value_str);
	return fit(ret, result_msg_len);
}

int make_knob_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return make_inactive_msg(control_id, "KNOB", result_msg, result_msg_len);
}

int make_knob_dial_msg(const char *control_id, float knob_dial_value, char *result_msg,
		       ssize_t result_msg_len)
{
	char knob_dial_value_str[16];
	format_float(knob_dial_value_str, sizeof(knob_dial_value_str), knob_dial_value);
	int ret = snprintf(result_msg, result_msg_len, "\t%s\tKBDL\t%s\t%s\n",
			   dashio_device.device_id, control_id, knob_dial_value_str);
	return fit(ret, result_msg_len);
}

int make_knob_dial_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return make_inactive_msg(control_id, "KBDL", result_msg, result_msg_len);
}

int make_selector_position_msg(const char *control_id, uint8_t position, char *result_msg,
			       ssize_t result_msg_len)
{
	int ret = snprintf(result_msg, result_msg_len, "\t%s\tSLCTR\t%s\t%d\n",
			   dashio_device.device_id, control_id, position);
	return fit(ret, result_msg_len);
}

int make_selector_list_msg(const char *control_id, uint8_t position, const char **selection_list,
			   size_t list_size, char *result_msg, ssize_t result_msg_len)
{
	int offset;

	offset = snprintf(result_msg, result_msg_len, "\t%s\tSLCTR\t%s\t%d",
			  dashio_device.device_id, control_id, position);

	if (offset < 0 || offset >= result_msg_len) {
		return -ENOMEM;
	}

	for (size_t i = 0; i < list_size; i++) {
		offset += snprintf(result_msg + offset, result_msg_len - offset, "\t%s",
				   selection_list[i]);

		if (offset >= result_msg_len) {
			return -ENOMEM;
		}
	}

	// Add final newline
	offset += snprintf(result_msg + offset, result_msg_len - offset, "\n");

	if (offset >= result_msg_len) {
		return -ENOMEM;
	}

	return offset;
}

int make_slider_msg(const char *control_id, float slider_value, char *result_msg,
		    ssize_t result_msg_len)
{
	char slider_value_str[16];
	format_float(slider_value_str, sizeof(slider_value_str), slider_value);
	int ret = snprintf(result_msg, result_msg_len, "\t%s\tSLDR\t%s\t%s\n",
			   dashio_device.device_id, control_id, slider_value_str);
	return fit(ret, result_msg_len);
}

int make_slider_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return make_inactive_msg(control_id, "SLDR", result_msg, result_msg_len);
}

int make_single_bar_msg(const char *control_id, float bar_value, char *result_msg,
			ssize_t result_msg_len)
{
	char slider_value_str[16];
	format_float(slider_value_str, sizeof(slider_value_str), bar_value);
	int ret = snprintf(result_msg, result_msg_len, "\t%s\tBAR\t%s\t%s\n",
			   dashio_device.device_id, control_id, slider_value_str);
	return fit(ret, result_msg_len);
}

int make_single_bar_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return make_inactive_msg(control_id, "BAR", result_msg, result_msg_len);
}

int make_double_bar_msg(const char *control_id, float bar1_value, float bar2_value,
			char *result_msg, ssize_t result_msg_len)
{
	char slider_value1_str[16];
	char slider_value2_str[16];
	format_float(slider_value1_str, sizeof(slider_value1_str), bar1_value);
	format_float(slider_value2_str, sizeof(slider_value2_str), bar2_value);
	int ret =
		snprintf(result_msg, result_msg_len, "\t%s\tBAR\t%s\t%s\t%s\n",
			 dashio_device.device_id, control_id, slider_value1_str, slider_value2_str);
	return fit(ret, result_msg_len);
}

int make_double_bar_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return fit(snprintf(result_msg, result_msg_len, "\t%s\tBAR\t%s\tna\tna\n",
			     dashio_device.device_id, control_id),
		   result_msg_len);
}

int make_text_box_msg(const char *control_id, char *textbox_text, dashio_color_t text_color,
		      char *result_msg, ssize_t result_msg_len)
{
	int written = snprintf(result_msg, result_msg_len, "\t%s\tTEXT\t%s\t",
			       dashio_device.device_id, control_id);

	if (written >= result_msg_len) {
		return -ENOMEM;
	}

	int sanitized =
		sanitize_string(result_msg + written, textbox_text, result_msg_len - written);

	if (sanitized < 0) {
		return -ENOMEM;
	}
	written += sanitized;

	if (written >= result_msg_len) {
		return -ENOMEM;
	}

	int color_written = snprintf(result_msg + written, result_msg_len - written, "\t%s\n",
				     dashio_color_to_str(text_color));

	if (color_written >= result_msg_len - written) {
		return -ENOMEM;
	}
	written += color_written;

	return fit(written, result_msg_len);
}
int make_text_box_caption_msg(const char *control_id, const char *caption,
			      dashio_color_t text_color, char *result_msg, ssize_t result_msg_len)
{
	ssize_t remaining = result_msg_len;
	char *ptr = result_msg;
	int ret;

	ret = snprintf(ptr, remaining, "\t%s\tTXTC\t%s\t", dashio_device.device_id,
		       control_id);
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;
	remaining -= ret;

	ret = sanitize_string(ptr, caption, remaining);
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;
	remaining -= ret;

	ret = snprintf(ptr, remaining, "\t%s\n", dashio_color_to_str(text_color));
	if (ret < 0 || ret >= remaining) {
		return -ENOMEM;
	}
	ptr += ret;

	return ptr - result_msg;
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
int make_time_graph_base_ssv_msg(const char *control_id, const char *line_id, const char *line_name,
				 const char *line_type, dashio_color_t text_color, char axis_side,
				 const char *value, char *result_msg, ssize_t result_msg_len)
{
	const char *axis = time_graph_axis(axis_side);
	char time[DASHIO_UTC_TIME_LEN];
	char point[40] = "";

	if (axis == NULL) {
		return -EINVAL;
	}
	if (format_utc_now(time, sizeof(time))) {
		snprintf(point, sizeof(point), "\t%s,%s", time, value);
	}
	int written = snprintf(result_msg, result_msg_len,
			       "\t%s\tTGRPH\t%s\tBRDCST\t%s\t%s\t%s\t%s\t%s%s\n",
			       dashio_device.device_id, control_id, line_id, line_name, line_type,
			       dashio_color_to_str(text_color), axis, point);
	return fit(written, result_msg_len);
}

int make_time_graph_bar_send_msg(const char *control_id, const char *line_id, const char *line_name,
				 dashio_color_t text_color, char axis_side, float value,
				 char *result_msg, ssize_t result_msg_len)
{
	char value_str[16];
	format_float(value_str, sizeof(value_str), value);
	return make_time_graph_base_ssv_msg(control_id, line_id, line_name, "BAR", text_color,
					    axis_side, value_str, result_msg, result_msg_len);
}

int make_time_graph_bool_send_msg(const char *control_id, const char *line_id,
				  const char *line_name, dashio_color_t text_color, char axis_side,
				  bool value, char *result_msg, ssize_t result_msg_len)
{
	const char *value_str = value ? "T" : "F";
	return make_time_graph_base_ssv_msg(control_id, line_id, line_name, "BOOL", text_color,
					    axis_side, value_str, result_msg, result_msg_len);
}

int make_time_graph_line_send_msg(const char *control_id, const char *line_id,
				  const char *line_name, dashio_color_t text_color, char axis_side,
				  float value, char *result_msg, ssize_t result_msg_len)
{
	char value_str[16];
	format_float(value_str, sizeof(value_str), value);
	return make_time_graph_base_ssv_msg(control_id, line_id, line_name, "LINE", text_color,
					    axis_side, value_str, result_msg, result_msg_len);
}

int make_time_graph_delete_send_msg(const char *control_id, const char *line_id,
				    const char *line_name, char *result_msg, ssize_t result_msg_len)
{
	int written = snprintf(result_msg, result_msg_len,
			       "\t%s\tTGRPH\t%s\tBRDCST\t%s\t%s\tDEL\n",
			       dashio_device.device_id, control_id, line_id, line_name);
	return fit(written, result_msg_len);
}

int make_data_msg(const char *data_type, const char *message_type, const char *json,
		  char *result_msg, ssize_t result_msg_len)
{
	int written = snprintk(result_msg, result_msg_len,
			       "\t%s\tDATA\t%s\t%s\t%s\n", dashio_device.device_id, data_type, message_type, json);
	return fit(written, result_msg_len);
}

int make_ota_status_msg(const char *msg, char *result_msg, ssize_t result_msg_len)
{
	return make_data_msg("OTA", "STATUS", msg, result_msg, result_msg_len);
}

/* The progress as the Dash app reads it, e.g. "1.5", as DashIO's earlier embedded library sends it */
int make_ota_status_percent_msg(float percent, char *result_msg, ssize_t result_msg_len)
{
	return fit(snprintk(result_msg, result_msg_len, "\t%s\tDATA\tOTA\tSTATUS\t%.1f\n",
			     dashio_device.device_id, (double)percent),
		   result_msg_len);
}

int make_ota_err_msg(dashio_data_error_code_t err, char *result_msg, ssize_t result_msg_len)
{
	int written = snprintk(result_msg, result_msg_len,
			       "\t%s\tDATA\tOTA\tERR\t%d\n", dashio_device.device_id, err);
	return fit(written, result_msg_len);
}

int make_ota_svr_upd_msg(const char *json, char *result_msg, ssize_t result_msg_len)
{
	return make_data_msg("OTA", "SVR_UPD", json, result_msg, result_msg_len);
}

int make_ota_svr_info_msg(const char *json, char *result_msg, ssize_t result_msg_len)
{
	return make_data_msg("OTA", "SVR_INFO", json, result_msg, result_msg_len);
}

int make_ota_request_msg(const char *json, char *result_msg, ssize_t result_msg_len)
{
	return make_data_msg("OTA", "REQUEST", json, result_msg, result_msg_len);
}

int make_ota_update_msg(const char *json, char *result_msg, ssize_t result_msg_len)
{
	return make_data_msg("OTA", "UPDATE", json, result_msg, result_msg_len);
}

int make_cfg_get_msg(const char *json, const char *data, char *result_msg, ssize_t result_msg_len)
{
	int written = snprintk(result_msg, result_msg_len, "\t%s\tDATA\tCFG\tGET\t%s\t%s\n",
			       dashio_device.device_id, json, data);
	return fit(written, result_msg_len);
}
