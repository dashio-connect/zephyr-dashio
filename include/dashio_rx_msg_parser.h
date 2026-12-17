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
#if defined(CONFIG_DASHIO_CERT)
#include <dashio_cert.h>
#endif
#if defined(CONFIG_DASHIO_TCP_SECURITY)
#include <dashio_security.h>
#endif

/* The longest message the parser takes */
#if defined(CONFIG_DASHIO_CERT)
/* A CRT message carries a certificate and a CA */
#define DASHIO_RX_CRT_SIZE ROUND_UP(DASHIO_CRT_MSG_MAX_LEN, 4)
#else
#define DASHIO_RX_CRT_SIZE 0
#endif
#if defined(CONFIG_DASHIO_TASKS)
/* A DATA TSK UPDATE carries a task's JSON, after the chunk's own JSON */
#define DASHIO_RX_TSK_SIZE ROUND_UP(CONFIG_DASHIO_TASK_JSON_SIZE + 256, 4)
#else
#define DASHIO_RX_TSK_SIZE 0
#endif
#define DASHIO_RX_BASE_SIZE MAX(1024, MAX(DASHIO_RX_CRT_SIZE, DASHIO_RX_TSK_SIZE))
#if defined(CONFIG_DASHIO_DATA_OTA)
/* Base message + base64 encoded OTA chunk, 4-byte aligned */
#define DASHIO_OTA_ENCODED_SIZE ((CONFIG_DASHIO_OTA_CHUNK_SIZE + 2) / 3 * 4)
#define DASHIO_RX_PLAIN_SIZE    ((DASHIO_RX_BASE_SIZE + DASHIO_OTA_ENCODED_SIZE + 3) & ~3)
#else
#define DASHIO_RX_PLAIN_SIZE DASHIO_RX_BASE_SIZE
#endif

/* A parser's buffer: the longest message, or over TCP with security, that message encrypted */
#if defined(CONFIG_DASHIO_TCP_SECURITY)
#define DASHIO_RX_MESSAGE_BUFFER_SIZE ROUND_UP(DASH_SEC_ENC_MSG_SIZE(DASHIO_RX_PLAIN_SIZE), 4)
#else
#define DASHIO_RX_MESSAGE_BUFFER_SIZE DASHIO_RX_PLAIN_SIZE
#endif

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
