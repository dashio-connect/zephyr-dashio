#include <dashio_internals.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// First config file
#ifdef CONFIG_DASHIO_CFG_FILE_COLUMN_1
  #if __has_include("config_1.c64")
    const char config_1[] =
    #include "config_1.c64"
    ;
  #else
    #pragma message("Warning: config_1.c64 not found")
    const char config_1[] = "";
  #endif
#else
  const char config_1[] = "";
#endif

// Second config file
#ifdef CONFIG_DASHIO_CFG_FILE_COLUMN_2
  #if __has_include("config_2.c64")
    const char config_2[] =
    #include "config_2.c64"
    ;
  #else
    #pragma message("Warning: Config file 2 not found")
    const char config_2[] = "";
  #endif
#else
  const char config_2[] = "";
#endif

// Third config file
#ifdef CONFIG_DASHIO_CFG_FILE_COLUMN_3
  #if __has_include("config_3.c64")
    const char config_3[] =
    #include "config_3.c64"
    ;
  #else
    #pragma message("Warning: Config file 3 not found")
    const char config_3[] = "";
  #endif
#else
  const char config_3[] = "";
#endif

// Switch-based version that can handle up to 16 chars with length parameter
uint64_t fnv1a_hash(const char* str, size_t len) {
    uint64_t hash = 0xcbf29ce484222325ULL;
    const uint64_t prime = 0x100000001b3ULL;

    switch (len) {
        case 16: hash ^= (uint8_t)str[15]; hash *= prime; // fallthrough
        case 15: hash ^= (uint8_t)str[14]; hash *= prime; // fallthrough
        case 14: hash ^= (uint8_t)str[13]; hash *= prime; // fallthrough
        case 13: hash ^= (uint8_t)str[12]; hash *= prime; // fallthrough
        case 12: hash ^= (uint8_t)str[11]; hash *= prime; // fallthrough
        case 11: hash ^= (uint8_t)str[10]; hash *= prime; // fallthrough
        case 10: hash ^= (uint8_t)str[9];  hash *= prime; // fallthrough
        case  9: hash ^= (uint8_t)str[8];  hash *= prime; // fallthrough
        case  8: hash ^= (uint8_t)str[7];  hash *= prime; // fallthrough
        case  7: hash ^= (uint8_t)str[6];  hash *= prime; // fallthrough
        case  6: hash ^= (uint8_t)str[5];  hash *= prime; // fallthrough
        case  5: hash ^= (uint8_t)str[4];  hash *= prime; // fallthrough
        case  4: hash ^= (uint8_t)str[3];  hash *= prime; // fallthrough
        case  3: hash ^= (uint8_t)str[2];  hash *= prime; // fallthrough
        case  2: hash ^= (uint8_t)str[1];  hash *= prime; // fallthrough
        case  1: hash ^= (uint8_t)str[0];  hash *= prime; // fallthrough
        case  0: break;
        default:
            // For strings longer than 16, fall back to loop
            for (size_t i = 0; i < len; ++i) {
                hash ^= (uint8_t)str[i];
                hash *= prime;
            }
            break;
    }
    return hash;
}

/**
 * Parse an ISO 8601 UTC timestamp string into a time_t value
 * Format: "YYYY-MM-DDTHH:MM:SSZ"
 *
 * @param iso_str The ISO 8601 formatted string
 * @return time_t value representing seconds since Unix epoch, or -1 on error
 *
 * Note sscanf free version as sscanf crashes the nrf5340
 */
time_t parse_iso8601_utc(const char *timestamp) {
    if (!timestamp || timestamp[19] != 'Z') {
        return (time_t)-1; // Invalid format
    }

    struct tm tm = {0};

    // Manual substring parsing
    tm.tm_year = (timestamp[0]-'0')*1000 + (timestamp[1]-'0')*100 + (timestamp[2]-'0')*10 + (timestamp[3]-'0') - 1900;
    tm.tm_mon  = (timestamp[5]-'0')*10 + (timestamp[6]-'0') - 1;
    tm.tm_mday = (timestamp[8]-'0')*10 + (timestamp[9]-'0');
    tm.tm_hour = (timestamp[11]-'0')*10 + (timestamp[12]-'0');
    tm.tm_min  = (timestamp[14]-'0')*10 + (timestamp[15]-'0');
    tm.tm_sec  = (timestamp[17]-'0')*10 + (timestamp[18]-'0');
    tm.tm_isdst = 0;

    return mktime(&tm); // Safe since system is UTC
}

// get the 12 character device_id from hwinfo
int get_hardware_device_id(char *dashio_device_id, ssize_t dashio_device_id_len) {
    uint8_t dev_id[8];
    ssize_t length;

    // Ensure buffer is large enough for 12 hex chars + null terminator
    if (dashio_device_id_len < 13) {
        return -ENOMEM;  // Buffer too small
    }

    length = hwinfo_get_device_id(dev_id, sizeof(dev_id));
    if (length > 0) {
        // Convert to hex string, take first 16 characters
        int bytes_to_convert = (length < 6) ? length : 6;  // Use actual length or 8, whichever is smaller
        for (int i = 0; i < bytes_to_convert; i++) {
            snprintf(&dashio_device_id[i*2], dashio_device_id_len - (i*2), "%02x", dev_id[i]);
        }

        // If we got less than 8 bytes, pad with zeros to reach 16 hex chars
        for (int i = bytes_to_convert; i < 6; i++) {
            snprintf(&dashio_device_id[i*2], dashio_device_id_len - (i*2), "00");
        }

        dashio_device_id[dashio_device_id_len-1] = '\0';
        return 0;
    }
    return -ENODEV;
}

// Helper function to safely duplicate a string
char* safe_strdup(const char* str) {
    if (!str) return NULL;
    size_t len = strlen(str);
    char* dup = k_malloc(len + 1);
    if (!dup) {
        printk("Failed to allocate %zu bytes for string duplication", len + 1);
        return NULL;
    }
    memcpy(dup, str, len + 1);
    return dup;
}


// Helper function to safely copy string data with null termination
void safe_string_copy(char *dest, size_t dest_size, const char *src, size_t src_len) {
    if (!dest || !src || dest_size == 0) return;

    size_t copy_len = MIN(src_len, dest_size - 1);
    memcpy(dest, src, copy_len);
    dest[copy_len] = '\0';
}

// Helper function to safely parse integer
int safe_parse_int(const char* str, int* result) {
    if (!str || !result) return -1;
    char* endptr;
    long val = strtol(str, &endptr, 10);
    if (*endptr != '\0' || val < INT_MIN || val > INT_MAX) return -1;
    *result = (int)val;
    return 0;
}

// Helper function to safely parse float
int safe_parse_float(const char* str, float* result) {
    if (!str || !result) return -1;
    char* endptr;
    float val = strtof(str, &endptr);
    if (*endptr != '\0') return -1;
    *result = val;
    return 0;
}

// Helper function to safely parse uint8_t
int safe_parse_uint8(const char* str, uint8_t* result) {
    if (!str || !result) return -1;
    char* endptr;
    long val = strtol(str, &endptr, 10);
    if (*endptr != '\0' || val < 0 || val > 255) return -1;
    *result = (uint8_t)val;
    return 0;
}

// Helper function to safely parse time_t (assuming Unix timestamp)
int safe_parse_time(const char* str, time_t* result) {
    if (!str || !result) return -1;
    char* endptr;
    long long val = strtoll(str, &endptr, 10);
    if (*endptr != '\0') return -1;
    *result = (time_t)val;
    return 0;
}

// Initialize a dashio_rx_msg_t structure
void dashio_rx_msg_init(dashio_rx_msg_t* msg) {
    if (!msg) return;
    memset(msg, 0, sizeof(dashio_rx_msg_t));
    msg->control_type = DASHIO_CONTROL_INVALID;
    dashio_conn_all_init(&msg->dashio_from_connection);
}

// Free all allocated memory in a dashio_rx_msg_t structure (Zephyr-safe)
void dashio_rx_msg_free(dashio_rx_msg_t* msg) {
    if (!msg) return;

    msg->device_id_hash = 0;
    msg->control_id_hash = 0;

    // Free union members based on control type
    switch (msg->control_type) {
        case DASHIO_CONTROL_LOG:
        case DASHIO_CONTROL_TIME_GRAPH:
        case DASHIO_CONTROL_MAP:
        case DASHIO_CONTROL_CLOCK:
            k_free(msg->control_data.dsm_request.req_id);
            break;

        case DASHIO_CONTROL_CONFIG:
        case DASHIO_CONTROL_CONFIG64:
            k_free(msg->control_data.cfg_request.req_id);
            break;

        case DASHIO_CONTROL_DASHIO:
        case DASHIO_CONTROL_WIFI:
            k_free(msg->control_data.credentials.credential);
            k_free(msg->control_data.credentials.password);
            break;

        case DASHIO_CONTROL_TEXT:
        case DASHIO_CONTROL_COLOR:
        case DASHIO_CONTROL_DEVICE_NAME:
            k_free(msg->control_data.text);
            break;

        // KNOB, SLDR use rx_float_value (no memory to free)
        // SLCTR uses rx_int_value (no memory to free)
        default:
            break;
    }

    // Reset structure
    dashio_rx_msg_init(msg);
}

// Deep copy a dashio_rx_msg_t structure
int dashio_rx_msg_copy(const dashio_rx_msg_t* src, dashio_rx_msg_t* dst) {
    if (!src || !dst) return -EINVAL;

    // Initialize destination
    dashio_rx_msg_init(dst);

    // Copy basic fields
    dst->control_type = src->control_type;

    dashio_conn_copy(&src->dashio_from_connection, &dst->dashio_from_connection);

    // Copy device_id and control_id
    dst->device_id_hash = src->device_id_hash;
    dst->control_id_hash = src->control_id_hash;

    // Copy union data based on control type
    switch (src->control_type) {
        case DASHIO_CONTROL_LOG:
        case DASHIO_CONTROL_TIME_GRAPH:
        case DASHIO_CONTROL_MAP:
        case DASHIO_CONTROL_CLOCK:
            if (src->control_data.dsm_request.req_id) {
                dst->control_data.dsm_request.req_id = safe_strdup(src->control_data.dsm_request.req_id);
                if (!dst->control_data.dsm_request.req_id) goto error;
            }
            dst->control_data.dsm_request.from_time = src->control_data.dsm_request.from_time;
            break;

        case DASHIO_CONTROL_CONFIG:
        case DASHIO_CONTROL_CONFIG64:
            if (src->control_data.cfg_request.req_id) {
                dst->control_data.cfg_request.req_id = safe_strdup(src->control_data.cfg_request.req_id);
                if (!dst->control_data.cfg_request.req_id) goto error;
            }
            dst->control_data.cfg_request.screen_width = src->control_data.cfg_request.screen_width;
            break;

        case DASHIO_CONTROL_DASHIO:
        case DASHIO_CONTROL_WIFI:
            if (src->control_data.credentials.credential) {
                dst->control_data.credentials.credential = safe_strdup(src->control_data.credentials.credential);
                if (!dst->control_data.credentials.credential) goto error;
            }
            if (src->control_data.credentials.password) {
                dst->control_data.credentials.password = safe_strdup(src->control_data.credentials.password);
                if (!dst->control_data.credentials.password) goto error;
            }
            break;

        case DASHIO_CONTROL_TEXT:
        case DASHIO_CONTROL_COLOR:
        case DASHIO_CONTROL_DEVICE_NAME:
            if (src->control_data.text) {
                dst->control_data.text = safe_strdup(src->control_data.text);
                if (!dst->control_data.text) goto error;
            }
            break;

        case DASHIO_CONTROL_KNOB:
        case DASHIO_CONTROL_SLIDER:
            dst->control_data.rx_float_value = src->control_data.rx_float_value;
            break;

        case DASHIO_CONTROL_SELECTOR:
            dst->control_data.rx_int_value = src->control_data.rx_int_value;
            break;

        default:
            break;
    }

    return 0;

error:
    dashio_rx_msg_free(dst);
    return -ENOMEM;
}

// Initialize dashio_rx_message_t parser (Zephyr-safe)
int dashio_rx_message_init(dashio_rx_message_t* dm) {
    if (!dm) return -EINVAL;

    memset(dm, 0, sizeof(dashio_rx_message_t));
    dm->control_type = DASHIO_CONTROL_INVALID;

    // Allocate completed message structure
    dm->completed_msg = k_malloc(sizeof(dashio_rx_msg_t));
    if (!dm->completed_msg) {
        printk("Failed to allocate dashio_rx_msg_t structure");
        return -ENOMEM;
    }

    dashio_rx_msg_init(dm->completed_msg);
    return 0;
}

// Free dashio_message_t parser (Zephyr-safe)
void dashio_rx_message_free(dashio_rx_message_t* dm) {
    if (!dm) return;

    k_free(dm->message);
    k_free(dm->msg_tokens);

    if (dm->completed_msg) {
        dashio_rx_msg_free(dm->completed_msg);
        k_free(dm->completed_msg);
    }

    memset(dm, 0, sizeof(dashio_rx_message_t));
}

// Reset parser for next message
void dashio_rx_message_reset(dashio_rx_message_t* dm) {
    if (!dm) return;

    printk("RESET: Before - buffer_capacity=%d, message=%p\n",
           dm->buffer_capacity, dm->message);

    dm->message_length = 0;
    dm->token_len = 0;
    dm->last_token_start = 0;
    dm->control_type = DASHIO_CONTROL_INVALID;
    dm->started = 0;
    dm->is_complete = 0;
    dm->error_state = 0;

    if (dm->completed_msg) {
        dashio_rx_msg_free(dm->completed_msg);
        dashio_rx_msg_init(dm->completed_msg);
        dm->completed_msg->dashio_from_connection = dm->dashio_connection;
    }

    printk("RESET: After - buffer_capacity=%d, message=%p\n",
           dm->buffer_capacity, dm->message);
}