/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef LOOP_CONN_H
#define LOOP_CONN_H

#include <stdbool.h>
#include <stddef.h>
#include <zephyr/kernel.h>

#include <stdint.h>

/* What the library said of a message it sent: its struct dashio_tx_meta's */
struct loop_meta {
	bool command; /* A task's command for another device */
	uint8_t hops;
};

/* Received bytes, as from the connection's peer */
void loop_feed(const char *data);

/* Received bytes from another device, with their hop count */
void loop_feed_remote(const char *data, uint8_t hops);

/*
 * The next message the library sent on the connection, copied into buf, and its meta if meta isn't
 * NULL; false on timeout
 */
bool loop_next(char *buf, size_t size, k_timeout_t timeout, struct loop_meta *meta);

/* Whether the library called the connection's init */
bool loop_started(void);

#endif /* LOOP_CONN_H */
