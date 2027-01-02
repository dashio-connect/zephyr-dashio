/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DASHIO_MAX_DEVICE_NAME_LEN        48
#define DASHIO_MAX_DEVICE_TYPE_LEN        48
#define DASHIO_MAX_APP_ID_LEN             24
#define DASHIO_MAX_DEVICE_ID_LEN          13
#define DASHIO_MAX_CONTROL_ID_LEN         8
#define DASHIO_MAX_ALARM_HDR_LEN          48
#define DASHIO_MAX_ALARM_BDY_LEN          256
#define DASHIO_MAX_BUTTON_CAPTION_LEN     48
#define DASHIO_MAX_TEXT_CAPTION_LEN       48
#define DASHIO_LAYOUT_HASHES_LEN          51 // Three of 16 hex digits, two commas, the NUL
#define DASHIO_LAYOUT_ID_LEN              18 // "#<16 hex digits>", the NUL
#define DASHIO_MAX_HASH_LEN               20
#if defined(CONFIG_DASHIO_OTA_DELTA)
#define DASHIO_MAX_JSON_ENCODED_LEN       384 // SVR_UPD and INFO with a SHA-256 in hex
#else
#define DASHIO_MAX_JSON_ENCODED_LEN       256
#endif
#define DASHIO_MAX_JSON_DECODE_LEN        1024 // Holds the Dash server's SDU REQUEST
#define DASHIO_MAX_SVR_UPD_FW_VERSION_LEN 48


