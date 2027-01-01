/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Firmware updates, the library's side (src/data_control/ota/dashio_ota_flash_manager.c) */

#ifndef DASHIO_OTA_FLASH_MANAGER_H
#define DASHIO_OTA_FLASH_MANAGER_H

#include <dashio_internals.h>

#ifdef __cplusplus
extern "C" {
#endif

/* At boot: confirm firmware MCUboot is testing, unless the application does */
void dashio_ota_init(void);

/* A firmware update stopped without installing: DASHIO_APP_EVT_OTA_ENDED with the reason */
void dashio_ota_end(int reason);

/* An OTA DATA message, with its chunk (UPDATE, SVR_UPD): handled, and answered */
void dashio_ota_message(const dashio_data_msg_t *data, const dashio_connection_t *from);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_OTA_FLASH_MANAGER_H */
