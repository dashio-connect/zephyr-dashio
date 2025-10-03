#include <dashio_internals.h>
#include <zephyr/sys/printk.h>

int make_who_msg(const char *device_id, const char *device_type, const char *device_name, const char *revision, char *result_msg, ssize_t result_msg_len){
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tWHO\t%s\t%s\t%s\n",
        device_id,
        device_type,
        device_name,
        revision
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_who_announce_msg(const char *device_id, const char *device_type, const char *device_name, char *result_msg, ssize_t result_msg_len) {
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tWHO\t%s\t%s\n",
        device_id,
        device_type,
        device_name
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_ste_msg(const char *device_id, const char *control_type, const char *control_id, char *result_msg, ssize_t result_msg_len) {
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tSTE\t%s\t%s\n",
        device_id,
        control_type,
        control_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_clk_request_msg(const char *device_id, char *result_msg, ssize_t result_msg_len) {
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tCLK\n",
        device_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}


int make_base_dash_reply(const char *device_id, const char *cmd, char *result_msg, ssize_t result_msg_len){
    int ret = snprintk(result_msg, result_msg_len, "\t%s\t%s\n",
        device_id,
        cmd
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int _make_control_hdr(
    const char *device_id,
    const char *control_type,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){
        int ret = snprintk(result_msg, result_msg_len, "\t%s\t%s\t%s\t",
        device_id,
        control_type,
        control_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_connect_msg(const char *device_id, char *result_msg, ssize_t result_msg_len){
    return make_base_dash_reply(device_id, "CONNECT", result_msg, result_msg_len);
}

int make_name_msg(const char *device_id, const char *device_name, char *result_msg, ssize_t result_msg_len){
        int ret = snprintk(result_msg, result_msg_len, "\t%s\tNAME\t%s\n",
        device_id,
        device_name);
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_wifi_msg(const char *device_id, char *result_msg, ssize_t result_msg_len){
    return make_base_dash_reply(device_id, "WIFI", result_msg, result_msg_len);
}

int make_dashio_msg(const char *device_id, char *result_msg, ssize_t result_msg_len){
    return make_base_dash_reply(device_id, "DASHIO", result_msg, result_msg_len);
}

int make_cfg_msg_hdr(const char *device_id, const char *app_id, char *result_msg, ssize_t result_msg_len){
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tCFG\t%s\tC64\t",
        device_id,
        app_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_log_msg_hdr(const char *device_id, const char *control_id, const char *app_id, char *result_msg, ssize_t result_msg_len){
    int ret = snprintk(result_msg, result_msg_len, "\t%s\tLOG\t%s\t%s\t",
        device_id,
        control_id,
        app_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_time_graph_msg_hdr(
    const char *device_id,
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
        device_id,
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
    const char *device_id,
    const char *control_id,
    const char *app_id,
    char *result_msg,
    ssize_t result_msg_len){

    int ret = snprintk(result_msg, result_msg_len, "\t%s\tMAP\t%s\t%s\t",
        device_id,
        control_id,
        app_id
    );
    if (ret > 0 && (ssize_t)ret < result_msg_len){
        return ret;
    }
    return -ENOMEM;
}

int make_alarm_msg_hdr(
    const char *device_id,
    const char *alarm_id,
    char *result_msg,
    ssize_t result_msg_len){
    return _make_control_hdr(device_id, "ALM", alarm_id, result_msg, result_msg_len);
}

int make_audio_visual_display_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "AVD", control_id, result_msg, result_msg_len);
}

int make_button_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "BTTN", control_id, result_msg, result_msg_len);
}

int make_chart_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "CHRT", control_id, result_msg, result_msg_len);
}

int make_color_picker_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "CLR", control_id, result_msg, result_msg_len);
}

int make_dial_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "DIAL", control_id, result_msg, result_msg_len);
}

int make_direction_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "DIR", control_id, result_msg, result_msg_len);
}

int make_knob_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "KNOB", control_id, result_msg, result_msg_len);
}

int make_knob_dial_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "KBDL", control_id, result_msg, result_msg_len);
}

int make_selector_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "SLCTR", control_id, result_msg, result_msg_len);
}

int make_slider_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "SLDR", control_id, result_msg, result_msg_len);
}

int make_table_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "TBL", control_id, result_msg, result_msg_len);
}

int make_text_box_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "TEXT", control_id, result_msg, result_msg_len);
}

int make_text_box_caption_msg_hdr(
    const char *device_id,
    const char *control_id,
    char *result_msg,
    ssize_t result_msg_len){

    return _make_control_hdr(device_id, "TXTC", control_id, result_msg, result_msg_len);
}


