/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TCP_CONN_H
#define TCP_CONN_H

#pragma once

#include <zephyr/sys/byteorder.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TCP_CONN_STACK_SIZE 4096
#define TCP_CONN_PRIORITY   5

bool tcp_conn_init(void);

/* Turn the TCP server on or off: off closes the listening socket and every client */
int tcp_set_enabled(bool enable);

/* The number of apps connected over TCP */
int tcp_num_clients(void);

#ifdef __cplusplus
}
#endif

#endif // TCP_CONN_H
