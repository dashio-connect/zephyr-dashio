#include <dashio_internals.h>
#include <zephyr/sys/printk.h>

extern dashio_device_t dashio_device;

int make_who_msg(const char *device_type, const char *device_name, const char *revision, char *result_msg, ssize_t result_msg_len){
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tWHO\t%s\t%s\t%s\n",
        dashio_device.device_id,
        device_type,
        device_name,
        revision
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_who_announce_msg(const char *device_type, const char *device_name, char *result_msg, ssize_t result_msg_len) {
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tWHO\t%s\t%s\n",
        dashio_device.device_id,
        device_type,
        device_name
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_ste_msg(const char *control_type, const char *control_id, char *result_msg, ssize_t result_msg_len) {
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tSTE\t%s\t%s\n",
        dashio_device.device_id,
        control_type,
        control_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_clk_request_msg(char *result_msg, ssize_t result_msg_len) {
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tCLK\n",
        device_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}


int make_base_dash_reply(const char *cmd, char *result_msg, ssize_t result_msg_len){
    int ret = snprintk(result_msg, result_msg_len, "\t%s\t%s\n",
        dashio_device.device_id,
        cmd
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int _make_control_hdr(
    const char *control_type,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){
        int ret = snprintk(result_msg, result_msg_len, "\t%s\t%s\t%s\t",
        dashio_device.device_id,
        control_type,
        control_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_connect_msg(char *result_msg, ssize_t result_msg_len){
    return make_base_dash_reply("CONNECT", result_msg, result_msg_len);
}

int make_name_msg(const char *device_name, char *result_msg, ssize_t result_msg_len){
        int ret = snprintk(result_msg, result_msg_len, "\t%s\tNAME\t%s\n",
        dashio_device.device_id,
        device_name);
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_wifi_msg(char *result_msg, ssize_t result_msg_len){
    return make_base_dash_reply("WIFI", result_msg, result_msg_len);
}

int make_dashio_msg(char *result_msg, ssize_t result_msg_len){
    return make_base_dash_reply("DASHIO", result_msg, result_msg_len);
}

int make_cfg_msg_hdr(const char *app_id, char *result_msg, ssize_t result_msg_len){
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tCFG\t%s\tC64\t",
        dashio_device.device_id,
        app_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_log_msg_hdr(const char *control_id, const char *app_id, char *result_msg, ssize_t result_msg_len){
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tLOG\t%s\t%s\t",
        dashio_device.device_id,
        control_id,
        app_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_time_graph_msg_hdr(
    const char *control_id,
    const char *app_id,
    const char *line_id,
    const char *line_name,
    const char *line_type,
    const char *color,
    const char *axis,
    char *result_msg,
    ssize_t result_msg_len){

    int ret = snprintk(result_msg, result_msg_len, "\t%s\tTGRPH\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t",
        dashio_device.device_id,
        control_id,
        app_id,
        line_id,
        line_name,
        line_type,
        color,
        axis
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_map_msg_hdr(
    const char *control_id,
    const char *app_id,
    char *result_msg,
    ssize_t result_msg_len){

    int ret = snprintk(result_msg, result_msg_len, "\t%s\tMAP\t%s\t%s\t",
        dashio_device.device_id,
        control_id,
        app_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_alarm_msg(
    const char *alarm_id,
    const char *header,
    const char *body,
    char *result_msg,
    ssize_t result_msg_len){
        int ret = snprintk(result_msg, result_msg_len, "\t%s\tALM\t%s\t%s\t%s\n",
        dashio_device.device_id,
        alarm_id,
        header,
        body
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_audio_visual_display_msg(const char *control_id, const char *url, char *result_msg, ssize_t result_msg_len) {
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tAVD\t%s\t%s\n",
        dashio_device.device_id,
        control_id,
        url
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

static char *get_button_state_str(dashio_button_state btn_state) {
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

int make_button_state(const char *control_id, dashio_button_state btn_state, char *result_msg, ssize_t result_msg_len) {
    const char *state_str = get_button_state_str(btn_state);
    if (state_str == NULL) {
        return -EINVAL;  // Invalid button state
    }
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tBTTN\t%s\t%s\n",
                       dashio_device.device_id,
                       control_id,
                       state_str);

    if (ret > 0 && (ssize_t)ret < result_msg_len) {
        return ret;
    }
    return -ENOMEM;
}

static const char *get_icon_str(dashio_icon icon) {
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

int make_button_state_icon(const char *control_id, dashio_button_state btn_state, dashio_icon icon, char *result_msg, ssize_t result_msg_len) {
    const char *state_str = get_button_state_str(btn_state);
    const char *icon_str = get_icon_str(icon);
    if (state_str == NULL) {
        return -EINVAL;  // Invalid button state
    }
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tBTTN\t%s\t%s\t%s\n", dashio_device.device_id, control_id, state_str, icon_str);

    if (ret > 0 && (ssize_t)ret < result_msg_len) {
        return ret;
    }
    return -ENOMEM;
}

int make_button_state_icon_text(const char *control_id, const dashio_button_state btn_state, const dashio_icon icon, const char *text, char *result_msg, ssize_t result_msg_len) {
    const char *state_str = get_button_state_str(btn_state);
    const char *icon_str = get_icon_str(icon);
    if ((state_str == NULL) || (icon_str == NULL)) {
        return -EINVAL;  // Invalid button or icon
    }
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tBTTN\t%s\t%s\t%s\t%s\n", dashio_device.device_id, control_id, state_str, icon_str, text);

    if (ret > 0 && (ssize_t)ret < result_msg_len) {
        return ret;
    }
    return -ENOMEM;
}


int make_chart_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("CHRT", control_id, result_msg, result_msg_len);
}

int make_color_picker_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("CLR", control_id, result_msg, result_msg_len);
}

int make_dial_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("DIAL", control_id, result_msg, result_msg_len);
}

int make_direction_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("DIR", control_id, result_msg, result_msg_len);
}

int make_knob_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("KNOB", control_id, result_msg, result_msg_len);
}

int make_knob_dial_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("KBDL", control_id, result_msg, result_msg_len);
}

int make_selector_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("SLCTR", control_id, result_msg, result_msg_len);
}

int make_slider_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("SLDR", control_id, result_msg, result_msg_len);
}

int make_table_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("TBL", control_id, result_msg, result_msg_len);
}

int make_text_box_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("TEXT", control_id, result_msg, result_msg_len);
}

int make_text_box_caption_msg_hdr(
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr("TXTC", control_id, result_msg, result_msg_len);
}


