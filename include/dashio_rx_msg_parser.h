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

// Initialize a dashio_rx_msg_t structure
void dashio_rx_msg_init(dashio_rx_msg_t *msg);

// Copy a dashio_rx_msg_t, with the strings it points to copied into strings[strings_size]
int dashio_rx_msg_copy(const dashio_rx_msg_t *src, dashio_rx_msg_t *dst, char *strings,
		       size_t strings_size);

// The parser itself (dashio_rx_feed() etc.) is declared in dashio_internals.h

#ifdef __cplusplus
}
#endif

#endif // DASHIO_MSG
