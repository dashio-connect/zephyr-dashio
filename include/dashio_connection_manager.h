/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

 #ifndef DASHIO_CONNECTION_MANAGER_H
#define DASHIO_CONNECTION_MANAGER_H

#pragma once

#include <zephyr/kernel.h>
#include <dashio_rx_msg_parser.h>
#include <dashio_internals.h>
#ifdef __cplusplus
extern "C" {
#endif

#define DCM_PRIORITY                  6
#define MAX_PENDING_OUTBOUND          2
#define DCM_RX_QUEUE_SIZE             8
#define DASHIO_MAX_TOTAL_MSG_HANDLERS 20

// Single registry with combined key
typedef struct {
	uint64_t combined_key; // (control_type << 56) | (id_hash & 0x00FF FFFF FFFF FFFF)
	dashio_handler_t handler;
} msg_handler_entry_t;

#ifdef __cplusplus
}
#endif

#endif // DASHIO_CONNECTION_MANAGER_H
