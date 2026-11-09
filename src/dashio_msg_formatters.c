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

#define SMALLEST_FLOAT_VALUE 1.0e-10f
#define DASHIO_UTC_TIME_LEN  sizeof("2026-10-20T01:02:03Z")

extern dashio_device_t dashio_device;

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
		 char *result_msg, ssize_t result_msg_len)
{
#if IS_ENABLED(CONFIG_DASHIO_BLE_SECURITY)
	/* The security level goes at the end, on every connection */
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tWHO\t%s\t%.48s\t%.17s\t%s\n",
			   dashio_device.device_id, device_type, device_name, revision,
			   dashio_ble_sec_level());
#else
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tWHO\t%s\t%.48s\t%.17s\n",
			   dashio_device.device_id, device_type, device_name, revision);
#endif
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
}

int make_ste_msg(const char *control_type, const char *control_id, char *result_msg,
		 ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tSTE\t%.8s\t%.8s\n",
			   dashio_device.device_id, control_type, control_id);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
}

int make_clk_request_msg(char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tCLK\n", dashio_device.device_id);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
}

int make_base_dash_reply(const char *cmd, char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\t%.12s\n", dashio_device.device_id,
			   cmd);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
}

int _make_control_hdr(const char *control_type, const char *control_id, char *result_msg,
		      ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\t%.8s\t%.8s\t",
			   dashio_device.device_id, control_type, control_id);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
}

int make_connect_msg(char *result_msg, ssize_t result_msg_len)
{
	return make_base_dash_reply("CONNECT", result_msg, result_msg_len);
}

int make_name_msg(const char *device_name, char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tNAME\t%.24s\n",
			   dashio_device.device_id, device_name);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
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
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tCFG\t%.25s\tC64\t",
			   dashio_device.device_id, app_id);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
}

int make_cfg_du_msg(const char *app_id, char *result_msg, ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tCFG\t%.25s\tC64DU\n",
			   dashio_device.device_id, app_id);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
}

int make_log_msg_hdr(const char *control_id, const char *app_id, char *result_msg,
		     ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tLOG\t%.8s\t%.25s\t",
			   dashio_device.device_id, control_id, app_id);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
}

int make_time_graph_msg_hdr(const char *control_id, const char *app_id, const char *line_id,
			    const char *line_name, const char *line_type, const char *color,
			    const char *axis, char *result_msg, ssize_t result_msg_len)
{

	int ret = snprintk(result_msg, result_msg_len,
			   "\t%.12s\tTGRPH\t%.8s\t%.25s\t%.8s\t%.25s\t%.8s\t%.3s\t%3s\t",
			   dashio_device.device_id, control_id, app_id, line_id, line_name,
			   line_type, color, axis);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
}

int make_map_msg_hdr(const char *control_id, const char *app_id, char *result_msg,
		     ssize_t result_msg_len)
{

	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tMAP\t%.8s\t%.25s\t",
			   dashio_device.device_id, control_id, app_id);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
}

int make_alarm_msg(const char *alarm_id, const char *header, const char *body, char *result_msg,
		   ssize_t result_msg_len)
{
	ssize_t remaining = result_msg_len;
	char *ptr = result_msg;
	int ret;

	ret = snprintk(ptr, remaining, "\t%.12s\tALM\t%.8s\t", dashio_device.device_id, alarm_id);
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
	int ret = snprintk(ptr, remaining, "\t%.12s\tLOG\t%.8s\t%s\t%s", dashio_device.device_id,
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
	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\tMAP\t%.8s\t%.48s\t%.6f,%.6f\n",
			   dashio_device.device_id, control_id, track_id, latitude, longitude);

	return (ret > 0 && ret < result_msg_len) ? ret : -ENOMEM;
}

int make_audio_visual_display_msg(const char *control_id, const char *url, char *result_msg,
				  ssize_t result_msg_len)
{
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tAVD\t%.8s\t%.256s\n",
			   dashio_device.device_id, control_id, url);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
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
	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\tBTTN\t%.8s\t%.5s\n",
			   dashio_device.device_id, control_id, state_str);
	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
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
	int ret = snprintk(result_msg, result_msg_len, "\t%.12s\tBTTN\t%.8s\t%.5s\t%.16s\n",
			   dashio_device.device_id, control_id, state_str, icon_str);

	if (ret > 0 && (ssize_t)ret < result_msg_len) {
		return ret;
	}
	return -ENOMEM;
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

	ret = snprintk(ptr, remaining, "\t%.12s\tBTTN\t%.8s\t%.5s\t%.16s\t",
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
	char color_value[8]; // "#rrggbb\0"
	int required_len;

	snprintf(color_value, sizeof(color_value), "#%02x%02x%02x", red, green, blue);

	required_len =
		strlen(dashio_device.device_id) + strlen(control_id) + strlen(color_value) + 9;

	if (result_msg_len < required_len) {
		return -ENOMEM;
	}

	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\tCLR\t%.8s\t%.8s\n",
			   dashio_device.device_id, control_id, color_value);

	return ret;
}

void format_float(char *buffer, size_t buffer_len, float value)
{
	float abs_val = fabsf(value);

	if (isnan(value)) {
		snprintf(buffer, buffer_len, "nan");
	} else if (abs_val < SMALLEST_FLOAT_VALUE) {
		snprintf(buffer, buffer_len, "0");
	} else if ((abs_val < 1.0f) || (abs_val >= 100000.0f)) {
		snprintf(buffer, buffer_len, "%5.2e", (double)value);
	} else {
		snprintf(buffer, buffer_len, "%5.2f", (double)value);
	}
}

int make_inactive_msg(const char *control_id, const char *control_type, char *result_msg,
		      ssize_t result_msg_len)
{
	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\t%.8s\t%.8s\tna\n",
			   dashio_device.device_id, control_type, control_id);
	return ret;
}

int make_dial_msg(const char *control_id, float dial_value, char *result_msg,
		  ssize_t result_msg_len)
{
	char dial_value_str[16];
	format_float(dial_value_str, sizeof(dial_value_str), dial_value);
	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\tDIAL\t%.8s\t%.16s\n",
			   dashio_device.device_id, control_id, dial_value_str);
	return ret;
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
	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\tDIR\t%.8s\t%.16s%s%s\n",
			   dashio_device.device_id, control_id, direction_value_str,
			   text_str[0] != '\0' ? "\t" : "", text_str);

	return (ret > 0 && ret < result_msg_len) ? ret : -ENOMEM;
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
	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\tKNOB\t%.8s\t%.16s\n",
			   dashio_device.device_id, control_id, knob_value_str);
	return ret;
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
	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\tKBDL\t%.8s\t%.16s\n",
			   dashio_device.device_id, control_id, knob_dial_value_str);
	return ret;
}

int make_knob_dial_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return make_inactive_msg(control_id, "KBDL", result_msg, result_msg_len);
}

int make_selector_position_msg(const char *control_id, uint8_t position, char *result_msg,
			       ssize_t result_msg_len)
{
	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\tSLCTR\t%.8s\t%d\n",
			   dashio_device.device_id, control_id, position);
	return ret;
}

int make_selector_list_msg(const char *control_id, uint8_t position, const char **selection_list,
			   size_t list_size, char *result_msg, ssize_t result_msg_len)
{
	int offset;

	offset = snprintf(result_msg, result_msg_len, "\t%.12s\tSLCTR\t%.8s\t%d",
			  dashio_device.device_id, control_id, position);

	if (offset < 0 || offset >= result_msg_len) {
		return -1; // Buffer overflow
	}

	for (size_t i = 0; i < list_size; i++) {
		offset += snprintf(result_msg + offset, result_msg_len - offset, "\t%.48s",
				   selection_list[i]);

		if (offset >= result_msg_len) {
			return -1; // Buffer overflow
		}
	}

	// Add final newline
	offset += snprintf(result_msg + offset, result_msg_len - offset, "\n");

	if (offset >= result_msg_len) {
		return -1; // Buffer overflow
	}

	return offset;
}

int make_slider_msg(const char *control_id, float slider_value, char *result_msg,
		    ssize_t result_msg_len)
{
	char slider_value_str[16];
	format_float(slider_value_str, sizeof(slider_value_str), slider_value);
	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\tSLDR\t%.8s\t%.16s\n",
			   dashio_device.device_id, control_id, slider_value_str);
	return ret;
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
	int ret = snprintf(result_msg, result_msg_len, "\t%.12s\tBAR\t%.8s\t%.16s\n",
			   dashio_device.device_id, control_id, slider_value_str);
	return ret;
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
		snprintf(result_msg, result_msg_len, "\t%.12s\tBAR\t%.8s\t%.16s\t%.16s\n",
			 dashio_device.device_id, control_id, slider_value1_str, slider_value2_str);
	return ret;
}

int make_double_bar_msg_na(const char *control_id, char *result_msg, ssize_t result_msg_len)
{
	return snprintf(result_msg, result_msg_len, "\t%.12s\tBAR\t%.8s\tna\tna\n",
			dashio_device.device_id, control_id);
}

int make_text_box_msg(const char *control_id, char *textbox_text, dashio_color_t text_color,
		      char *result_msg, ssize_t result_msg_len)
{
	int written = snprintf(result_msg, result_msg_len, "\t%.12s\tTEXT\t%.8s\t",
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

	return written;
}
int make_text_box_caption_msg(const char *control_id, const char *caption,
			      dashio_color_t text_color, char *result_msg, ssize_t result_msg_len)
{
	ssize_t remaining = result_msg_len;
	char *ptr = result_msg;
	int ret;

	ret = snprintf(ptr, remaining, "\t%.12s\tTXTC\t%.8s\t", dashio_device.device_id,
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

int make_time_graph_base_request_msg(const char *control_id, const char *app_id,
				     const char *line_id, const char *line_name,
				     const char *line_type, dashio_color_t text_color,
				     char axis_side, char *result_msg, ssize_t result_msg_len)
{
	const char *axis = time_graph_axis(axis_side);

	if (axis == NULL) {
		return -EINVAL;
	}
	int written = snprintf(result_msg, result_msg_len,
			       "\t%.12s\tTGRPH\t%.8s\t%.25s\t%.48s\t%.48s\t%s\t%s\t%s",
			       dashio_device.device_id, control_id, app_id, line_id, line_name,
			       line_type, dashio_color_to_str(text_color), axis);
	return (written > 0 && written < result_msg_len) ? written : -ENOMEM;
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
			       "\t%.12s\tTGRPH\t%.8s\tBRDCST\t%.48s\t%.48s\t%s\t%s\t%s%s\n",
			       dashio_device.device_id, control_id, line_id, line_name, line_type,
			       dashio_color_to_str(text_color), axis, point);
	return (written > 0 && written < result_msg_len) ? written : -ENOMEM;
}

int make_time_graph_bar_request_msg(const char *control_id, const char *app_id, const char *line_id,
				    const char *line_name, dashio_color_t text_color,
				    char axis_side, char *result_msg, ssize_t result_msg_len)
{
	return make_time_graph_base_request_msg(control_id, app_id, line_id, line_name, "BAR",
						text_color, axis_side, result_msg, result_msg_len);
}

int make_time_graph_bool_request_msg(const char *control_id, const char *app_id,
				     const char *line_id, const char *line_name,
				     dashio_color_t text_color, char axis_side, char *result_msg,
				     ssize_t result_msg_len)
{
	return make_time_graph_base_request_msg(control_id, app_id, line_id, line_name, "BOOL",
						text_color, axis_side, result_msg, result_msg_len);
}

int make_time_graph_line_request_msg(const char *control_id, const char *app_id,
				     const char *line_id, const char *line_name,
				     dashio_color_t text_color, char axis_side, char *result_msg,
				     ssize_t result_msg_len)
{
	return make_time_graph_base_request_msg(control_id, app_id, line_id, line_name, "LINE",
						text_color, axis_side, result_msg, result_msg_len);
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
			       "\t%.12s\tTGRPH\t%.8s\tBRDCST\t%.48s\t%.48s\tDEL\n",
			       dashio_device.device_id, control_id, line_id, line_name);
	return written;
}

int make_data_msg(const char *data_type, const char *message_type, const char *json,
		  char *result_msg, ssize_t result_msg_len)
{
	int written = snprintk(result_msg, result_msg_len,
			       "\t%.12s\tDATA\t%s\t%s\t%s\n", dashio_device.device_id, data_type, message_type, json);
	return written;
}

int make_ota_status_msg(const char *msg, char *result_msg, ssize_t result_msg_len)
{
	return make_data_msg("OTA", "STATUS", msg, result_msg, result_msg_len);
}

/* The progress as the Dash app reads it, e.g. "1.5", as DashIO's earlier embedded library sends it */
int make_ota_status_percent_msg(float percent, char *result_msg, ssize_t result_msg_len)
{
	return snprintk(result_msg, result_msg_len, "\t%.12s\tDATA\tOTA\tSTATUS\t%.1f\n",
			dashio_device.device_id, (double)percent);
}

int make_ota_err_msg(dashio_data_error_code_t err, char *result_msg, ssize_t result_msg_len)
{
	int written = snprintk(result_msg, result_msg_len,
			       "\t%.12s\tDATA\tOTA\tERR\t%d\n", dashio_device.device_id, err);
	return written;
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
	int written = snprintk(result_msg, result_msg_len, "\t%.12s\tDATA\tCFG\tGET\t%s\t%s\n",
			       dashio_device.device_id, json, data);
	return written;
}
