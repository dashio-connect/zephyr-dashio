/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_MSG_H
#define DASHIO_MSG_H

#pragma once

#include <zephyr/kernel.h>
#include <stdlib.h>
#include <string.h>
#include <dashio_internals.h>

#ifdef __cplusplus
extern "C" {
#endif

uint64_t fnv1a_hash(const char *str, size_t len);

// Initialize dashio_rx_message_t parser (Zephyr-safe)
int dashio_rx_message_init(dashio_rx_message_t *dm);

// Initialize a dashio_rx_msg_t structure
void dashio_rx_msg_init(dashio_rx_msg_t *msg);

// Free all allocated memory in a dashio_rx_msg_t structure (Zephyr-safe)
void dashio_rx_msg_free(dashio_rx_msg_t *msg);

// Deep copy a dashio_rx_msg_t structure
int dashio_rx_msg_copy(const dashio_rx_msg_t *src, dashio_rx_msg_t *dst);

// Process incoming fragment and update message parsing
// Returns: pointer to next unprocessed part of fragment if message complete,
//          NULL if fragment completely processed but message incomplete,
//          NULL on error (check dm->error_state and errno)
const char *dashio_message_append_fragment(dashio_rx_message_t *dm, const char *fragment,
					   size_t fragment_len);

const dashio_rx_msg_t *dashio_get_completed_rx_msg(const dashio_rx_message_t *dm);
int dashio_rx_message_init(dashio_rx_message_t *dm);
void dashio_rx_message_reset(dashio_rx_message_t *dm);
void dashio_rx_message_free(dashio_rx_message_t *dm);

#ifdef __cplusplus
}
#endif

#endif // DASHIO_MSG
