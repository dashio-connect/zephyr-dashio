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

#define DCM_PRIORITY         6
#define DCM_RX_QUEUE_SIZE    8 // Received messages waiting for the DCM
#define DCM_EVENT_QUEUE_SIZE 8 // Events waiting for its event handlers

#ifdef __cplusplus
}
#endif

#endif // DASHIO_CONNECTION_MANAGER_H
