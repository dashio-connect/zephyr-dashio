/**
 * @file ota_flash_manager.h
 * @brief Low-level OTA flash and MCUboot interface
 *
 * Provides functions for writing firmware chunks to MCUboot slots
 * and managing boot operations.
 */

#ifndef OTA_FLASH_MANAGER_H
#define OTA_FLASH_MANAGER_H

#include <zephyr/data/json.h>
#include <zephyr/kernel.h>
#include <dashio_data.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

/* ==================================== JSON Structs ==================================== */
typedef struct dashio_data_json_ota_request_rx {
	char *appID;     // required
	char *action;    // required - "INFO", "UPD", "DASH"
	char *devType;   // required - must match this device type
	char *fwVersion; // optional
	char *manuID;    // optional
	char *modelID;   // optional
	int size;        // optional - size in bytes
	int numChunks;   // optional
} dashio_data_json_ota_request_rx_t;

static const struct json_obj_descr dashio_data_json_request_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_rx, appID, JSON_TOK_STRING),   JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_rx, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_rx, devType, JSON_TOK_STRING), JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_rx, fwVersion, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_rx, manuID, JSON_TOK_STRING),  JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_rx, modelID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_rx, size, JSON_TOK_NUMBER),    JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_rx, numChunks, JSON_TOK_NUMBER),
};

typedef struct dashio_data_json_ota_request_tx {
	char *appID;     // required
	char *action;    // required - "INFO", "UPD", "DASH"
	char *fwVersion; // optional
	char *manuID;    // optional
	char *modelID;   // optional
	int chunkSize;   // required
} dashio_data_json_ota_request_tx_t;

static const struct json_obj_descr dashio_data_json_request_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_tx, appID, JSON_TOK_STRING),     JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_tx, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_tx, fwVersion, JSON_TOK_STRING), JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_tx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_tx, modelID, JSON_TOK_STRING),   JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_request_tx, chunkSize, JSON_TOK_NUMBER),
};

typedef struct dashio_data_json_get_rx {
	char *appID;   // required
	char *devType; // (optional) device type and will only be
		       // checked if it is included in the JSON
	int chunkNum; // required
} dashio_data_json_get_rx_t;

static const struct json_obj_descr dashio_data_json_get_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_rx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_rx, chunkNum, JSON_TOK_NUMBER),
};

typedef struct dashio_data_json_get_tx {
	char *appID;                          //
	char *dataType;                       // (optional) defines different types of data
					      // subtypes to be transferred. e.g. Modbus = MDB
	int chunkNum;                         // required
	int numChunks;                        // required
	const char hash[DASHIO_MAX_HASH_LEN]; // optional
} dashio_data_json_get_tx_t;

static const struct json_obj_descr dashio_data_json_get_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_tx, appID, JSON_TOK_STRING),    JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_tx, dataType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_tx, chunkNum, JSON_TOK_NUMBER), JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_tx, numChunks, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_get_tx, hash, JSON_TOK_STRING),
};

typedef struct dashio_data_json_update_rx {
	char *appID;    //
	int chunkNum;   // required
	char *dataType; // (optional) defines different subtypes
			// types of data to be transferred. e.g.
			// Modbus uses "MS", "DM", "DC.
	char *hash;     // optional
} dashio_data_json_update_rx_t;

static const struct json_obj_descr dashio_data_json_upd_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_update_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_update_rx, chunkNum, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_update_rx, dataType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_update_rx, hash, JSON_TOK_STRING),
};

typedef struct dashio_data_json_update_tx {
	char *appID;  // required
	int chunkNum; // required (typically the last received chunkNumber plus 1)
} dashio_data_json_update_tx_t;

static const struct json_obj_descr dashio_data_json_upd_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_update_tx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_update_tx, chunkNum, JSON_TOK_NUMBER),
};

typedef struct dashio_data_json_ota_svr_info_rx {
	char *devType;   // required
	char *fwVersion; // required
	char *manuID;    // required
	char *modelID;   // required
	int size;        // required
} dashio_data_json_ota_svr_info_rx_t;

static const struct json_obj_descr dashio_data_json_ota_svr_info_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_info_rx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_info_rx, fwVersion, JSON_TOK_STRING), JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_info_rx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_info_rx, modelID, JSON_TOK_STRING),   JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_info_rx, size, JSON_TOK_NUMBER),
};

typedef struct dashio_data_json_ota_svr_info_tx {
	char *devType; // required
	char *manuID;  // required
	char *modelID; // required
} dashio_data_json_ota_svr_info_tx_t;

static const struct json_obj_descr dashio_data_json_ota_svr_info_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_info_tx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_info_tx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_info_tx, modelID, JSON_TOK_STRING),
};

typedef struct dashio_data_json_ota_svr_upd_rx {
	int chunkNum; // required (typically the last received chunkNumber plus 1)
	char *hash;   // optional
} dashio_data_json_ota_svr_upd_rx_t;

static const struct json_obj_descr dashio_data_json_svr_upd_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_upd_rx, chunkNum, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_upd_rx, hash, JSON_TOK_STRING),
};

typedef struct dashio_data_json_ota_svr_upd_tx {
	char *devType;   // required
	char *fwVersion; // required
	char *manuID;    // required
	char *modelID;   // required
	int chunkNum;    // required
} dashio_data_json_ota_svr_upd_tx_t;

static const struct json_obj_descr dashio_data_json_svr_upd_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_upd_tx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_upd_tx, fwVersion, JSON_TOK_STRING), JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_upd_tx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_upd_tx, modelID, JSON_TOK_STRING),   JSON_OBJ_DESCR_PRIM(struct dashio_data_json_ota_svr_upd_tx, chunkNum, JSON_TOK_NUMBER),
};

/**
 * @brief Flash slot identifiers
 */
typedef enum {
	OTA_SLOT_0 = 0, /**< Primary slot (running image) */
	OTA_SLOT_1 = 1, /**< Secondary slot (update candidate) */
} ota_slot_t;

/**
 * @brief OTA operation result codes
 */
typedef enum {
	OTA_SUCCESS = 0,
	OTA_ERROR_INVALID_SLOT = -1,
	OTA_ERROR_FLASH_INIT = -2,
	OTA_ERROR_FLASH_ERASE = -3,
	OTA_ERROR_FLASH_WRITE = -4,
	OTA_ERROR_FLASH_READ = -5,
	OTA_ERROR_INVALID_OFFSET = -6,
	OTA_ERROR_INVALID_SIZE = -7,
	OTA_ERROR_MCUBOOT = -8,
	OTA_ERROR_NOT_INITIALIZED = -9,
} ota_result_t;

/**
 * @brief Initialize the OTA flash manager
 *
 * Must be called before any other OTA operations.
 * Initializes flash device and verifies partition accessibility.
 *
 * @return OTA_SUCCESS on success, error code otherwise
 */
ota_result_t ota_flash_init(void);

/**
 * @brief Erase a complete flash slot
 *
 * Erases the entire partition for the specified slot.
 * This should be called before starting a new firmware write operation.
 *
 * @param slot Target slot to erase (SLOT_0 or SLOT_1)
 * @return OTA_SUCCESS on success, error code otherwise
 */
ota_result_t ota_flash_erase_slot(ota_slot_t slot);

/**
 * @brief Write a chunk of firmware data to a slot
 *
 * Writes firmware data at the specified offset within the slot.
 * The offset is relative to the start of the slot partition.
 * Data size should typically be aligned to flash write block size.
 *
 * @param slot Target slot (SLOT_0 or SLOT_1)
 * @param offset Offset within the slot (bytes from slot start)
 * @param data Pointer to data buffer
 * @param len Length of data to write (bytes)
 * @return OTA_SUCCESS on success, error code otherwise
 */
ota_result_t ota_flash_write_chunk(ota_slot_t slot, uint32_t offset, const uint8_t *data, size_t len);

/**
 * @brief Read data from a flash slot
 *
 * Reads firmware data from the specified offset within the slot.
 * Useful for verification purposes.
 *
 * @param slot Source slot (SLOT_0 or SLOT_1)
 * @param offset Offset within the slot (bytes from slot start)
 * @param data Pointer to buffer to receive data
 * @param len Length of data to read (bytes)
 * @return OTA_SUCCESS on success, error code otherwise
 */
ota_result_t ota_flash_read_chunk(ota_slot_t slot, uint32_t offset, uint8_t *data, size_t len);

/**
 * @brief Get the size of a flash slot
 *
 * @param slot Target slot
 * @return Size in bytes, or 0 on error
 */
size_t ota_flash_get_slot_size(ota_slot_t slot);

/**
 * @brief Mark slot 1 image as pending for next boot
 *
 * Sets MCUboot flags to test the image in slot 1 on next reboot.
 * MCUboot will attempt to boot from slot 1, and if successful,
 * the image must be confirmed or it will revert on subsequent boot.
 *
 * @return OTA_SUCCESS on success, error code otherwise
 */
ota_result_t ota_mcuboot_mark_pending(void);

/**
 * @brief Confirm the current running image
 *
 * Marks the currently running image as confirmed/permanent.
 * Should be called after verifying successful boot of new firmware.
 *
 * @return OTA_SUCCESS on success, error code otherwise
 */
ota_result_t ota_mcuboot_confirm_image(void);

/**
 * @brief Request MCUboot to perform swap and reboot
 *
 * Marks slot 1 as pending and triggers system reboot.
 * MCUboot will swap images during the reboot process.
 * This function does not return on success.
 *
 * @return Error code if reboot fails (should not return on success)
 */
ota_result_t ota_mcuboot_swap_and_reboot(void);

/**
 * @brief Check if image in slot 1 is marked as pending
 *
 * @return true if pending, false otherwise
 */
bool ota_mcuboot_is_pending(void);

/**
 * @brief Check if current image is confirmed
 *
 * @return true if confirmed, false otherwise
 */
bool ota_mcuboot_is_confirmed(void);

/**
 * @brief Get MCUboot swap state information
 *
 * @param buf Buffer to receive swap state string
 * @param buflen Length of buffer
 * @return OTA_SUCCESS on success, error code otherwise
 */
ota_result_t ota_mcuboot_get_swap_state(char *buf, size_t buflen);

void dashio_ota_init(void);
void ota_check_and_confirm_boot(void);
dashio_data_error_code_t parse_ota(dashio_controls_t data_message_type, const char *json_str, dashio_connection_t *dash_connection);

#endif /* OTA_FLASH_MANAGER_H */

