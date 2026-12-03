/**
 * @file ota_flash_manager.c
 * @brief Low-level OTA flash and MCUboot interface implementation
 */

#include <dashio_ota_flash_manager.h>
#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/dfu/flash_img.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/toolchain.h>
#include <zephyr/logging/log.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

LOG_MODULE_REGISTER(dashio_ota_flash_manager, CONFIG_DASHIO_DATA_LOG_LEVEL);

#define MAX_OTA_RETRIES     3

/* Flash area IDs from MCUboot partition layout */
/* Nordic nRF SDK uses Partition Manager with different naming */
#ifdef PM_MCUBOOT_PRIMARY_ID
/* Nordic nRF with partition manager */
#define FLASH_AREA_IMAGE_0 PM_MCUBOOT_PRIMARY_ID
#define FLASH_AREA_IMAGE_1 PM_MCUBOOT_SECONDARY_ID
#else
/* Standard Zephyr devicetree partitions */
#define FLASH_AREA_IMAGE_0 FIXED_PARTITION_ID(slot0_partition)
#define FLASH_AREA_IMAGE_1 FIXED_PARTITION_ID(slot1_partition)
#endif

static struct k_work_delayable ota_finalize_work;

/*
 * An update in progress: from its REQUEST until the device reboots into the new firmware, or it
 * ends because the next chunk didn't come within OTA_CHUNK_TIMEOUT, the app cancelled it or it
 * failed. Broadcasts are held back meanwhile (dashio_ota_in_progress()), as in
 * DashIO's earlier embedded library, whose application paused while it was downloading.
 */
#define OTA_CHUNK_TIMEOUT K_SECONDS(10)
static atomic_t ota_active;

static void ota_timeout_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(ota_timeout_work, ota_timeout_handler);

bool dashio_ota_in_progress(void)
{
	return atomic_get(&ota_active);
}

/* An update started, or a chunk came: wait OTA_CHUNK_TIMEOUT for the next one */
static void ota_begin(const dashio_connection_t *from)
{
	if (!atomic_set(&ota_active, 1)) {
		dashio_app_event(DASHIO_APP_EVT_OTA_STARTED, from, 0);
	}
	dashio_work_reschedule(&ota_timeout_work, OTA_CHUNK_TIMEOUT);
}

void dashio_ota_end(int reason)
{
	(void)k_work_cancel_delayable(&ota_timeout_work);
	if (atomic_set(&ota_active, 0)) {
		LOG_WRN("Firmware update ended: %d", reason);
		dashio_app_event(DASHIO_APP_EVT_OTA_ENDED, NULL, reason);
	}
}

static void ota_timeout_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	dashio_init_data_control_process_state(DASHIO_DATA_TRANSFER_IDLE);
	dashio_ota_end(-ETIMEDOUT);
}
static bool initialized = false;

extern dashio_device_t dashio_device; // Declaration from dashio_connection_manager
extern dashio_data_process_state_t data_control_process_state;
extern char json_to_decode[DASHIO_MAX_JSON_DECODE_LEN];
extern char json_encoded[DASHIO_MAX_JSON_ENCODED_LEN];

static char svr_upd_fw_version[DASHIO_MAX_SVR_UPD_FW_VERSION_LEN];

static dashio_data_json_ota_request_rx_t ota_request;

ota_result_t ota_flash_open_slot(ota_slot_t slot);

/*
 * The update has passed its checks (device type, manufacturer, model, a newer version): open the
 * update slot and take its chunks. Until then chunks are refused, so none is written for an
 * update the device turned down. An image bigger than the slot is refused before anything is
 * written; a REQUEST without a size (the sentinel, or any negative) isn't checked.
 */
static dashio_data_error_code_t ota_receive(int size, const dashio_connection_t *from)
{
	size_t slot_size = ota_flash_get_slot_size(OTA_SLOT_1);

	if (size > 0 && slot_size > 0 && (size_t)size > slot_size) {
		LOG_ERR("Update of %d bytes is bigger than the %zu-byte slot", size, slot_size);
		return DASHIO_OTA_IMAGE_TOO_BIG;
	}
	if (ota_flash_open_slot(OTA_SLOT_1) != OTA_SUCCESS) {
		return DASHIO_DATA_REQUEST_ERROR;
	}
	dashio_init_data_control_process_state(DASHIO_DATA_TRANSFER_RECEIVING);
	data_control_process_state.fw_bytes_to_download = size;
	ota_begin(from);
	return DASHIO_DATA_CONTINUE;
}

ota_result_t ota_flash_init(void)
{
	if (initialized) {
		return OTA_SUCCESS;
	}

	/* Verify flash areas are accessible */
	const struct flash_area *fa;
	if (flash_area_open(FLASH_AREA_IMAGE_0, &fa) != 0) {
		LOG_ERR("Cannot open slot 0 flash area");
		return OTA_ERROR_FLASH_INIT;
	}
	flash_area_close(fa);

	if (flash_area_open(FLASH_AREA_IMAGE_1, &fa) != 0) {
		LOG_ERR("Cannot open slot 1 flash area");
		return OTA_ERROR_FLASH_INIT;
	}
	flash_area_close(fa);

	initialized = true;
	LOG_DBG("OTA flash manager initialized");

	return OTA_SUCCESS;
}

bool dashio_ota_pending(void)
{
	return initialized && ota_mcuboot_is_pending();
}

/* Keep the running firmware: MCUboot no longer reverts it at the next restart */
int dashio_ota_confirm(void)
{
	if (!dashio_ota_pending()) {
		return 0;
	}
	if (ota_mcuboot_confirm_image() != OTA_SUCCESS) {
		return -EIO;
	}
	LOG_INF("New firmware confirmed");
	dashio_app_event(DASHIO_APP_EVT_OTA_CONFIRMED, NULL, 0);
	return 0;
}

#if CONFIG_DASHIO_OTA_CONFIRM_DELAY > 0
static void confirm_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	if (dashio_ota_confirm() != 0) {
		LOG_ERR("New firmware not confirmed: it's reverted at the next restart");
	}
}
static K_WORK_DELAYABLE_DEFINE(confirm_work, confirm_handler);
#endif

/**
 * @brief Check and confirm MCUboot image status on boot
 * Should be called early in main() or during system init
 */
void ota_check_and_confirm_boot(void)
{
    // Initialize OTA flash manager first
    ota_result_t result = ota_flash_init();
    if (result != OTA_SUCCESS) {
        LOG_ERR("Failed to initialize OTA flash: %d", result);
        return;
    }

    // Check if this is a pending/test boot (not yet confirmed)
    if (ota_mcuboot_is_pending()) {
        LOG_WRN("Booted into TEST mode - firmware not yet confirmed");
        if (IS_ENABLED(CONFIG_DASHIO_OTA_CONFIRM_BY_APP)) {
            LOG_WRN("The application confirms it (dashio_ota_confirm())");
        } else if (CONFIG_DASHIO_OTA_CONFIRM_DELAY > 0) {
#if CONFIG_DASHIO_OTA_CONFIRM_DELAY > 0
            /* Counted from boot, as MCUboot's test is */
            int64_t wait_ms = (int64_t)CONFIG_DASHIO_OTA_CONFIRM_DELAY * 1000 - k_uptime_get();

            LOG_WRN("Confirmed after %d s up", CONFIG_DASHIO_OTA_CONFIRM_DELAY);
            dashio_work_schedule(&confirm_work, K_MSEC(MAX(wait_ms, 0)));
#endif
        } else if (dashio_ota_confirm() != 0) {
            LOG_ERR("New firmware not confirmed: it's reverted at the next restart");
        }
    } else if (ota_mcuboot_is_confirmed()) {
        LOG_DBG("Running confirmed firmware");
    } else {
        LOG_WRN("Unknown MCUboot state");
    }

    // Log current swap state for debugging
    char swap_state[32];
    if (ota_mcuboot_get_swap_state(swap_state, sizeof(swap_state)) == OTA_SUCCESS) {
        LOG_DBG("MCUboot swap state: %s", swap_state);
    }
}

static uint8_t slot_to_flash_area(ota_slot_t slot)
{
	switch (slot) {
	case OTA_SLOT_0:
		return FLASH_AREA_IMAGE_0;
	case OTA_SLOT_1:
		return FLASH_AREA_IMAGE_1;
	default:
		return 0xFF;
	}
}

/*
 * The update goes to the secondary slot through Zephyr's flash_img, which writes it where the
 * board's MCUboot mode expects it (one sector in with swap using offset, the default on Zephyr
 * main) and erases as it goes (CONFIG_IMG_ERASE_PROGRESSIVELY).
 */
static struct flash_img_context img_ctx;

ota_result_t ota_flash_open_slot(ota_slot_t slot)
{
	if (!initialized) {
		LOG_ERR("OTA not initialized");
		return OTA_ERROR_NOT_INITIALIZED;
	}
	if (slot != OTA_SLOT_1) {
		LOG_ERR("Invalid slot: %d", slot);
		return OTA_ERROR_INVALID_SLOT;
	}
	int ret = flash_img_init(&img_ctx);

	if (ret != 0) {
		LOG_ERR("Update slot not opened: %d", ret);
		return OTA_ERROR_FLASH_INIT;
	}
	LOG_DBG("Slot %d ready for the update", slot);
	return OTA_SUCCESS;
}

ota_result_t ota_flash_write_chunk(ota_slot_t slot, uint32_t offset, const uint8_t *data, size_t len)
{
	if (!initialized) {
		LOG_ERR("OTA not initialized");
		return OTA_ERROR_NOT_INITIALIZED;
	}
	if (slot != OTA_SLOT_1 || data == NULL || len == 0) {
		LOG_ERR("Invalid slot %d or chunk", slot);
		return OTA_ERROR_INVALID_SIZE;
	}
	ARG_UNUSED(offset); // flash_img writes the chunks in turn, as they come

	LOG_DBG("Writing %zu bytes at offset 0x%x", len, offset);
	int ret = flash_img_buffered_write(&img_ctx, data, len, false);

	if (ret != 0) {
		LOG_ERR("Failed to write: %d", ret);
		return OTA_ERROR_FLASH_WRITE;
	}
	return OTA_SUCCESS;
}

/* The last chunk is in: write what flash_img still holds */
static ota_result_t ota_flash_finish(void)
{
	int ret = flash_img_buffered_write(&img_ctx, NULL, 0, true);

	if (ret != 0) {
		LOG_ERR("Failed to write the end of the update: %d", ret);
		return OTA_ERROR_FLASH_WRITE;
	}
	LOG_DBG("Update written: %zu bytes", flash_img_bytes_written(&img_ctx));
	return OTA_SUCCESS;
}

ota_result_t ota_flash_read_chunk(ota_slot_t slot, uint32_t offset, uint8_t *data, size_t len)
{
	if (!initialized) {
		LOG_ERR("OTA not initialized");
		return OTA_ERROR_NOT_INITIALIZED;
	}

	if (data == NULL || len == 0) {
		LOG_ERR("Invalid data pointer or length");
		return OTA_ERROR_INVALID_SIZE;
	}

	uint8_t area_id = slot_to_flash_area(slot);
	if (area_id == 0xFF) {
		LOG_ERR("Invalid slot: %d", slot);
		return OTA_ERROR_INVALID_SLOT;
	}

	const struct flash_area *fa;
	int ret;

	ret = flash_area_open(area_id, &fa);
	if (ret != 0) {
		LOG_ERR("Failed to open flash area %d: %d", area_id, ret);
		return OTA_ERROR_FLASH_INIT;
	}

	/* Validate offset and size */
	if (offset + len > fa->fa_size) {
		LOG_ERR("Read exceeds slot boundary");
		flash_area_close(fa);
		return OTA_ERROR_INVALID_OFFSET;
	}

	ret = flash_area_read(fa, offset, data, len);
	flash_area_close(fa);

	if (ret != 0) {
		LOG_ERR("Failed to read from slot %d: %d", slot, ret);
		return OTA_ERROR_FLASH_READ;
	}

	return OTA_SUCCESS;
}

size_t ota_flash_get_slot_size(ota_slot_t slot)
{
	uint8_t area_id = slot_to_flash_area(slot);
	if (area_id == 0xFF) {
		return 0;
	}

	const struct flash_area *fa;
	size_t size = 0;

	if (flash_area_open(area_id, &fa) == 0) {
		size = fa->fa_size;
		flash_area_close(fa);
	}

	return size;
}

ota_result_t ota_mcuboot_mark_pending(void)
{
    if (!initialized) {
        LOG_ERR("OTA not initialized");
        return OTA_ERROR_NOT_INITIALIZED;
    }

    LOG_DBG("About to call boot_request_upgrade...");
    k_sleep(K_MSEC(50)); // Ensure log is printed

    int ret = boot_request_upgrade(BOOT_UPGRADE_TEST);

    LOG_DBG("boot_request_upgrade returned: %d", ret);
    k_sleep(K_MSEC(50));

    if (ret != 0) {
        LOG_ERR("Failed to mark image as pending: %d", ret);
        return OTA_ERROR_MCUBOOT;
    }

    LOG_DBG("Image marked as pending for next boot");
    return OTA_SUCCESS;
}

ota_result_t ota_mcuboot_confirm_image(void)
{
	if (!initialized) {
		LOG_ERR("OTA not initialized");
		return OTA_ERROR_NOT_INITIALIZED;
	}

	int ret = boot_write_img_confirmed();
	if (ret != 0) {
		LOG_ERR("Failed to confirm image: %d", ret);
		return OTA_ERROR_MCUBOOT;
	}

	LOG_DBG("Current image confirmed");
	return OTA_SUCCESS;
}


ota_result_t ota_mcuboot_swap_and_reboot(void)
{
    k_sleep(K_MSEC(50));

    if (!initialized) {
        return OTA_ERROR_NOT_INITIALIZED;
    }

    k_sleep(K_MSEC(50));

    ota_result_t result = ota_mcuboot_mark_pending();

    k_sleep(K_MSEC(50));

    if (result != OTA_SUCCESS) {
        return result;
    }

    dashio_app_event(DASHIO_APP_EVT_REBOOTING, NULL, DASHIO_REBOOT_OTA);
    k_sleep(K_MSEC(100));

    sys_reboot(SYS_REBOOT_COLD);

    return OTA_ERROR_MCUBOOT;
}

/**
 * @brief Check if image in slot 1 is marked as pending
 *boot_request_upgrade
 * @return true if pending, false otherwise
 */
bool ota_mcuboot_is_pending(void)
{
	return boot_is_img_confirmed() == 0;
}

/**
 * @brief Check if current image is confirmed
 *
 * @return true if confirmed, false otherwise
 */
bool ota_mcuboot_is_confirmed(void)
{
	return boot_is_img_confirmed() == 1;
}

/**
 * @brief Get MCUboot swap state information
 *
 * @param buf Buffer to receive swap state string
 * @param buflen Length of buffer
 * @return OTA_SUCCESS on success, error code otherwise
 */
ota_result_t ota_mcuboot_get_swap_state(char *buf, size_t buflen)
{
	if (!initialized) {
		return OTA_ERROR_NOT_INITIALIZED;
	}

	if (buf == NULL || buflen == 0) {
		return OTA_ERROR_INVALID_SIZE;
	}

	int swap_type = mcuboot_swap_type();
	const char *state_str;

	switch (swap_type) {
	case BOOT_SWAP_TYPE_NONE:
		state_str = "none";
		break;
	case BOOT_SWAP_TYPE_TEST:
		state_str = "test";
		break;
	case BOOT_SWAP_TYPE_PERM:
		state_str = "permanent";
		break;
	case BOOT_SWAP_TYPE_REVERT:
		state_str = "revert";
		break;
	case BOOT_SWAP_TYPE_FAIL:
		state_str = "fail";
		break;
	default:
		state_str = "unknown";
		break;
	}

	snprintf(buf, buflen, "%s", state_str);
	return OTA_SUCCESS;
}

// Work handler for finalizing OTA update
static void ota_finalize_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	LOG_DBG("Finalizing OTA update...");

	//Mark the image as pending and reboot
	ota_result_t result = ota_mcuboot_swap_and_reboot();

	if (result != OTA_SUCCESS) {
		LOG_ERR("Failed to finalize OTA update: %d", result);
		data_control_process_state.transfer_state = DASHIO_DATA_TRANSFER_ERROR;
		dashio_ota_end(-EIO);
	}

	// If we reach here, the reboot failed
	LOG_ERR("Reboot failed - this should not happen");
}

void dashio_ota_init(void)
{
	// Initialize OTA flash manager
	ota_result_t result = ota_flash_init();
	if (result != OTA_SUCCESS) {
		LOG_ERR("Failed to initialize OTA flash: %d", result);
	}

	// Initialize delayed work for OTA finalization
	k_work_init_delayable(&ota_finalize_work, ota_finalize_work_handler);
}


dashio_data_error_code_t parse_data_request_rx(char *json_str, dashio_data_json_ota_request_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize optional fields with sentinel values
	memset(request, 0, sizeof(dashio_data_json_ota_request_rx_t));
	request->size = DASHIO_JSON_OPTIONAL_INT_SENTINEL;
	request->numChunks = DASHIO_JSON_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_data_json_request_rx_descr, ARRAY_SIZE(dashio_data_json_request_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields
	if (request->action == NULL || request->devType == NULL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t encode_data_request_tx(const dashio_data_json_ota_request_tx_t *request, char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	// Validate required fields
	if (request->action == NULL || request->chunkSize == DASHIO_JSON_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	int ret = json_obj_encode_buf(dashio_data_json_request_tx_descr, ARRAY_SIZE(dashio_data_json_request_tx_descr), request, json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t parse_data_update_rx(char *json_str, dashio_data_json_update_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_data_json_update_rx_t));
	request->chunkNum = DASHIO_JSON_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_data_json_upd_rx_descr, ARRAY_SIZE(dashio_data_json_upd_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields (dataType is optional)
	if (request->chunkNum == DASHIO_JSON_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t encode_data_update_tx(const dashio_data_json_update_tx_t *request, char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	// Validate required fields
	if (request->chunkNum == DASHIO_JSON_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	int ret = json_obj_encode_buf(dashio_data_json_upd_tx_descr, ARRAY_SIZE(dashio_data_json_upd_tx_descr), request, json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t parse_data_svr_info_rx(char *json_str, dashio_data_json_ota_svr_info_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_data_json_ota_svr_info_rx_t));
	request->size = DASHIO_JSON_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_data_json_ota_svr_info_rx_descr, ARRAY_SIZE(dashio_data_json_ota_svr_info_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields
	if (request->devType == NULL || request->size == DASHIO_JSON_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t encode_data_svr_info_tx(const dashio_data_json_ota_svr_info_tx_t *request, char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	// Validate required fields
	if (request->devType == NULL || request->manuID == NULL || request->modelID == NULL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	int ret = json_obj_encode_buf(dashio_data_json_ota_svr_info_tx_descr, ARRAY_SIZE(dashio_data_json_ota_svr_info_tx_descr), request, json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

// {"chunkNum": 1, "hash": "4bd22c4e50887e00"}
dashio_data_error_code_t parse_data_svr_upd_rx(char *json_str, dashio_data_json_ota_svr_upd_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Initialize struct
	memset(request, 0, sizeof(dashio_data_json_ota_svr_upd_rx_t));
	request->chunkNum = DASHIO_JSON_OPTIONAL_INT_SENTINEL;

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_data_json_svr_upd_rx_descr, ARRAY_SIZE(dashio_data_json_svr_upd_rx_descr), request);

	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	// Check required fields
	if (request->chunkNum == DASHIO_JSON_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t encode_data_svr_upd_tx(const dashio_data_json_ota_svr_upd_tx_t *request, char *json_buf, size_t buf_size)
{
	if (request == NULL || json_buf == NULL || buf_size == 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	// Validate required fields
	if (request->devType == NULL || request->chunkNum == DASHIO_JSON_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	int ret = json_obj_encode_buf(dashio_data_json_svr_upd_tx_descr, ARRAY_SIZE(dashio_data_json_svr_upd_tx_descr), request, json_buf, buf_size);

	if (ret != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}

	return DASHIO_DATA_CONTINUE;
}

/**
 * @brief Compare a version string against defined version macros
 *
 * @param version_str Version string in format "major.minor.patch+tweak"
 * @return true if the version string is higher than the defined version
 * @return false if the version string is lower/equal or is invalid
 */
bool compare_version(const char *version_str)
{
	if (version_str == NULL) {
		return false;
	}

	uint8_t major = 0, minor = 0, patch = 0, tweak = 0;

	char str_copy[32]; // A copy to split: "major.minor.patch+tweak"
	size_t len = strlen(version_str);

	if (len >= sizeof(str_copy)) {
		return false;
	}
	memcpy(str_copy, version_str, len + 1);

	bool result = false;
	char *saveptr;

	// Parse major version
	char *token = strtok_r(str_copy, ".", &saveptr);
	if (token == NULL) {
		goto cleanup;
	}
	major = (uint8_t)atoi(token);

	// Parse minor version
	token = strtok_r(NULL, ".", &saveptr);
	if (token == NULL) {
		goto cleanup;
	}
	minor = (uint8_t)atoi(token);

	// Parse patch level (may contain '+' for tweak)
	token = strtok_r(NULL, "+", &saveptr);
	if (token == NULL) {
		goto cleanup;
	}
	patch = (uint8_t)atoi(token);

	// Parse tweak version (optional)
	token = strtok_r(NULL, "+", &saveptr);
	if (token != NULL) {
		tweak = (uint8_t)atoi(token);
	}

	// Compare against defined version (higher priority first)
	if (major > APP_VERSION_MAJOR) {
		result = true;
	} else if (major == APP_VERSION_MAJOR) {
		if (minor > APP_VERSION_MINOR) {
			result = true;
		} else if (minor == APP_VERSION_MINOR) {
			if (patch > APP_PATCHLEVEL) {
				result = true;
			} else if (patch == APP_PATCHLEVEL) {
				if (tweak > APP_TWEAK) {
					result = true;
				}
			}
		}
	}

cleanup:
	return result;
}

dashio_data_error_code_t dashio_data_ota_start_svr_upd(const dashio_connection_t *dash_connection)
{
	dashio_connection_t dash_conn;

	dashio_conn_dash_server_init(&dash_conn, DASHIO_MQTT_MSG_ANNOUNCE);

	if (!compare_version(ota_request.fwVersion)) {
		return DASHIO_DATA_REVISION_ERROR;
	}
	dashio_data_error_code_t err = ota_receive(ota_request.size, dash_connection);

	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	safe_string_copy(svr_upd_fw_version, DASHIO_MAX_SVR_UPD_FW_VERSION_LEN, ota_request.fwVersion, strlen(ota_request.fwVersion));

	dashio_data_json_ota_svr_upd_tx_t request_svr_upd;
	request_svr_upd.devType = dashio_device.device_type;
	request_svr_upd.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID;
	request_svr_upd.modelID = CONFIG_DASHIO_OTA_MODEL_ID;
	request_svr_upd.fwVersion = svr_upd_fw_version;
	request_svr_upd.chunkNum = 1;

	err = encode_data_svr_upd_tx(&request_svr_upd, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}

	int send_err = dashio_send_ota_svr_upd(&dash_conn, json_encoded);

	if (send_err) {
		return DASHIO_DATA_REQUEST_ERROR;
	}

	float percent = (float)data_control_process_state.fw_bytes_received / data_control_process_state.fw_bytes_to_download * 100;
	dashio_send_ota_status_percent(dash_connection, percent);
	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t dashio_data_ota_svr_info_handler(const dashio_connection_t *dash_connection)
{
	dashio_connection_t svr_conn;
	svr_conn.connection = dash_connection->connection;
	svr_conn.connection_id.dash_msg_type = DASHIO_MQTT_MSG_ANNOUNCE;
	dashio_connection_t other_conns = {.connection = DASHIO_ALL_CONN};

	dashio_data_json_ota_svr_info_rx_t svr_info;

	dashio_data_error_code_t err = parse_data_svr_info_rx(json_to_decode, &svr_info);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("JSON error: %d", err);
		return err;
	}
	if ((svr_info.devType == NULL) || (strcmp(svr_info.devType, dashio_device.device_type) != 0)) {
		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
	}
	if ((svr_info.manuID == NULL) || (strcmp(svr_info.manuID, CONFIG_DASHIO_OTA_MANUFACTURER_ID) != 0)) {
		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
	}
	if ((svr_info.modelID == NULL) || (strcmp(svr_info.modelID, CONFIG_DASHIO_OTA_MODEL_ID) != 0)) {
		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
	}
	if (!compare_version(svr_info.fwVersion)) {
		return DASHIO_DATA_REVISION_ERROR;
	}
	err = ota_receive(svr_info.size, dash_connection);
	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	safe_string_copy(svr_upd_fw_version, DASHIO_MAX_SVR_UPD_FW_VERSION_LEN, svr_info.fwVersion, strlen(svr_info.fwVersion));

	dashio_data_json_ota_svr_upd_tx_t request_svr_upd;
	request_svr_upd.devType = dashio_device.device_type;
	request_svr_upd.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID;
	request_svr_upd.modelID = CONFIG_DASHIO_OTA_MODEL_ID;
	request_svr_upd.fwVersion = svr_upd_fw_version;
	request_svr_upd.chunkNum = 1;

	err = encode_data_svr_upd_tx(&request_svr_upd, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}

	int send_err = dashio_send_ota_svr_upd(&svr_conn, json_encoded);

	if (send_err) {
		return DASHIO_DATA_REQUEST_ERROR;
	}

	float percent = (float)data_control_process_state.fw_bytes_received / data_control_process_state.fw_bytes_to_download * 100;
	dashio_send_ota_status_percent(&other_conns, percent);
	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t dashio_data_ota_svr_upd_handler(const uint8_t *chunk, size_t chunk_len,
						 const dashio_connection_t *dash_connection)
{
	bool last_chunk = false;
	dashio_connection_t svr_conn;
	svr_conn.connection = dash_connection->connection;
	svr_conn.connection_id.dash_msg_type = DASHIO_MQTT_MSG_ANNOUNCE;
	dashio_connection_t other_conns = {.connection = DASHIO_ALL_CONN};

	dashio_data_json_ota_svr_upd_rx_t svr_upd;
	dashio_data_error_code_t err = parse_data_svr_upd_rx(json_to_decode, &svr_upd);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("JSON error: %d", err);
		return err;
	}
	if (data_control_process_state.transfer_state != DASHIO_DATA_TRANSFER_RECEIVING) {
		return DASHIO_DATA_NOT_RECEIVING_ERROR; // No update accepted
	}
	dashio_data_json_ota_svr_upd_tx_t svr_upd_response;

	svr_upd_response.devType = dashio_device.device_type;
	svr_upd_response.fwVersion = svr_upd_fw_version;
	svr_upd_response.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID;
	svr_upd_response.modelID = CONFIG_DASHIO_OTA_MODEL_ID;

	data_control_process_state.current_chunk_num = svr_upd.chunkNum;
	uint64_t rx_hash = hex_string_to_uint64(svr_upd.hash);

	// Check hash
	uint64_t calc_hash = fnv1a_hash((const char *)chunk, chunk_len);

	LOG_DBG("Rx Hash str: %s, chunkNum: %d, transfer state: %d", svr_upd.hash, svr_upd.chunkNum, data_control_process_state.transfer_state);
	LOG_DBG("UPDATE: Buf len: %zu, hash: %llx, rx hash: %llx", chunk_len, calc_hash, rx_hash);

	if (data_control_process_state.current_chunk_num != svr_upd.chunkNum) {
		return DASHIO_DATA_CHUNK_ORDER_ERROR;
	}
	svr_upd_response.chunkNum = svr_upd.chunkNum;

	if ((chunk != NULL && chunk_len > 0) && (data_control_process_state.transfer_state != DASHIO_DATA_TRANSFER_ERROR) && (rx_hash == calc_hash)) {

		// Write chunk to flash(slot 1 is the secondary / update slot)
		ota_result_t result = ota_flash_write_chunk(OTA_SLOT_1,
							    data_control_process_state.fw_bytes_received, // Current offset
							    chunk, chunk_len);

		if (result != OTA_SUCCESS) {
			LOG_ERR("Failed to write chunk %d to flash: %d", svr_upd.chunkNum, result);
			data_control_process_state.transfer_state = DASHIO_DATA_TRANSFER_ERROR;
			return DASHIO_DATA_NOT_RECEIVING_ERROR;
		}

		LOG_DBG("Wrote chunk %d (%zu bytes) at offset %u", svr_upd.chunkNum, chunk_len, data_control_process_state.fw_bytes_received);

		svr_upd_response.chunkNum = svr_upd.chunkNum + 1;
		data_control_process_state.current_chunk_num = svr_upd_response.chunkNum;
		data_control_process_state.fw_bytes_received += chunk_len;
		ota_begin(dash_connection);

		if (data_control_process_state.fw_bytes_received == data_control_process_state.fw_bytes_to_download) {
			// Last chunk received
			last_chunk = true;
			LOG_DBG("Firmware download complete (%u bytes)", data_control_process_state.fw_bytes_received);
			if (ota_flash_finish() != OTA_SUCCESS) {
				data_control_process_state.transfer_state = DASHIO_DATA_TRANSFER_ERROR;
				return DASHIO_DATA_NOT_RECEIVING_ERROR;
			}

			// Schedule delayed work to finalize the update
			// This allows response messages to be sent back to the app first
			(void)k_work_cancel_delayable(&ota_timeout_work);
			dashio_work_schedule(&ota_finalize_work, K_MSEC(500));
		}
	} else {
		data_control_process_state.chunk_retry_counter++;
		if (data_control_process_state.chunk_retry_counter == MAX_OTA_RETRIES) {
			data_control_process_state.chunk_retry_counter = 0;
			return DASHIO_DATA_NOT_RECEIVING_ERROR;
		}
	}
	int send_err;
	if (!last_chunk) {
		err = encode_data_svr_upd_tx(&svr_upd_response, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
		if (err != DASHIO_DATA_CONTINUE) {
			return err;
		}
		send_err = dashio_send_ota_svr_upd(&svr_conn, json_encoded);
		if (send_err) {
			return DASHIO_DATA_REQUEST_ERROR;
		}

		float percent = (float)data_control_process_state.fw_bytes_received / data_control_process_state.fw_bytes_to_download * 100;
		send_err = dashio_send_ota_status_percent(&other_conns, percent);
		if (send_err) {
			return DASHIO_DATA_REQUEST_ERROR;
		}
		return DASHIO_DATA_CONTINUE;
	} else {
		send_err = dashio_send_ota_status_msg(&other_conns, "Success");
		if (send_err) {
			return DASHIO_DATA_REQUEST_ERROR;
		}
		return DASHIO_DATA_FINISHED;
	}
	return DASHIO_DATA_REQUEST_ERROR;
}

dashio_data_error_code_t dashio_data_ota_send_svr_info(void)
{
	dashio_data_json_ota_svr_info_tx_t svr_info_tx;
	svr_info_tx.devType = dashio_device.device_type;
	svr_info_tx.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID;
	svr_info_tx.modelID = CONFIG_DASHIO_OTA_MODEL_ID;
	dashio_data_error_code_t err = encode_data_svr_info_tx(&svr_info_tx, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	dashio_connection_t dash_conn;

	dashio_conn_dash_server_init(&dash_conn, DASHIO_MQTT_MSG_ANNOUNCE);
	int send_err = dashio_send_ota_svr_info(&dash_conn, json_encoded);
	if (send_err) {
		return DASHIO_DATA_REQUEST_ERROR;
	}
	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t dashio_data_ota_request_handler(const dashio_connection_t *dash_connection)
{
	dashio_data_error_code_t err = parse_data_request_rx(json_to_decode, &ota_request);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("JSON error: %d", err);
		return err;
	}
	dashio_data_json_ota_request_tx_t request_response;

	request_response.action = ota_request.action;
	request_response.appID = ota_request.appID ? ota_request.appID : "BRDCST";
	request_response.chunkSize = CONFIG_DASHIO_OTA_CHUNK_SIZE;
	request_response.fwVersion = APP_VERSION_TWEAK_STRING;
	request_response.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID;
	request_response.modelID = CONFIG_DASHIO_OTA_MODEL_ID;

	dashio_controls_t data_request_action = parse_dashio_control(ota_request.action);

	switch (data_request_action) {
	case DASHIO_DATA_ACTION_INFO:
		break;
	case DASHIO_DATA_ACTION_DASH: {
		/* The slot opens once the version is known: the server's SVR_INFO, or the request's */
		if (ota_request.fwVersion == NULL) {
			err = dashio_data_ota_send_svr_info();
		} else {
			err = dashio_data_ota_start_svr_upd(dash_connection);
		}
		return err;
	} break;
	case DASHIO_DATA_ACTION_UPD: {
		if ((ota_request.devType == NULL) || (strcmp(ota_request.devType, dashio_device.device_type) != 0)) {
		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
		}
		if ((ota_request.manuID == NULL) || (strcmp(ota_request.manuID, CONFIG_DASHIO_OTA_MANUFACTURER_ID) != 0)) {
			return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
		}
		if ((ota_request.modelID == NULL) || (strcmp(ota_request.modelID, CONFIG_DASHIO_OTA_MODEL_ID) != 0)) {
			return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
		}
		if  (!compare_version(ota_request.fwVersion)) {
			return DASHIO_DATA_REVISION_ERROR;
		}
		err = ota_receive(ota_request.size, dash_connection);
		if (err != DASHIO_DATA_CONTINUE) {
			return err;
		}
	} break;
	default:
		LOG_ERR("Request ACTION: %d, Not supported", data_request_action);
		return DASHIO_DATA_REQUEST_ERROR;
	}

	err = encode_data_request_tx(&request_response, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("Failed to encode JSON");
		return err;
	}
	int send_err = dashio_send_ota_request(dash_connection, json_encoded);
	if (send_err) {
		return DASHIO_DATA_REQUEST_ERROR;
	}
	return DASHIO_DATA_CONTINUE;
}

dashio_data_error_code_t dashio_data_ota_update_handler(const uint8_t *chunk, size_t chunk_len,
						const dashio_connection_t *dash_connection)
{
	bool last_chunk = false;
	dashio_data_json_update_rx_t update;
	dashio_data_error_code_t err = parse_data_update_rx(json_to_decode, &update);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("JSON error: %d", err);
		return err;
	}
	if (data_control_process_state.transfer_state != DASHIO_DATA_TRANSFER_RECEIVING) {
		return DASHIO_DATA_NOT_RECEIVING_ERROR; // No update accepted
	}
	dashio_data_json_update_tx_t update_response;

	uint64_t rx_hash = hex_string_to_uint64(update.hash);
	// Check hash
	uint64_t calc_hash = fnv1a_hash((const char *)chunk, chunk_len);

	LOG_DBG("Rx Hash str: %s, chunkNum: %d, transfer state: %d", update.hash, update.chunkNum, data_control_process_state.transfer_state);
	LOG_DBG("UPDATE: Buf len: %zu, hash: %llx, rx hash: %llx", chunk_len, calc_hash, rx_hash);

	update_response.appID = update.appID ? update.appID : "";
	if (data_control_process_state.current_chunk_num != update.chunkNum) {
		return DASHIO_DATA_CHUNK_ORDER_ERROR;
	}

	update_response.chunkNum = update.chunkNum;

	if ((chunk != NULL && chunk_len > 0) && (data_control_process_state.transfer_state != DASHIO_DATA_TRANSFER_ERROR) && (rx_hash == calc_hash)) {
		data_control_process_state.chunk_retry_counter = 0;
		update_response.chunkNum = update.chunkNum + 1;
		data_control_process_state.current_chunk_num = update_response.chunkNum;

		// Write chunk to flash (slot 1 is the secondary/update slot)
		ota_result_t result = ota_flash_write_chunk(OTA_SLOT_1,
							    data_control_process_state.fw_bytes_received, // Current offset
							    chunk, chunk_len);

		if (result != OTA_SUCCESS) {
			LOG_ERR("Failed to write chunk %d to flash: %d", update.chunkNum, result);
			data_control_process_state.transfer_state = DASHIO_DATA_TRANSFER_ERROR;
			return DASHIO_DATA_NOT_RECEIVING_ERROR;
		}

		LOG_DBG("Wrote chunk %d (%zu bytes) at offset %u", update.chunkNum, chunk_len, data_control_process_state.fw_bytes_received);

		data_control_process_state.fw_bytes_received += chunk_len;
		ota_begin(dash_connection);

		if (data_control_process_state.fw_bytes_received == data_control_process_state.fw_bytes_to_download) {
			// Last chunk received
			last_chunk = true;
			LOG_DBG("Firmware download complete (%u bytes)", data_control_process_state.fw_bytes_received);
			if (ota_flash_finish() != OTA_SUCCESS) {
				data_control_process_state.transfer_state = DASHIO_DATA_TRANSFER_ERROR;
				return DASHIO_DATA_NOT_RECEIVING_ERROR;
			}

			// Schedule delayed work to finalize the update
			// This allows response messages to be sent back to the app first
			(void)k_work_cancel_delayable(&ota_timeout_work);
			dashio_work_schedule(&ota_finalize_work, K_MSEC(500));
		}
	} else {
		data_control_process_state.chunk_retry_counter++;
		if (data_control_process_state.chunk_retry_counter == MAX_OTA_RETRIES) {
			data_control_process_state.chunk_retry_counter = 0;
			return DASHIO_DATA_NOT_RECEIVING_ERROR;
		}
	}
	int send_err;
	if (!last_chunk) {
		err = encode_data_update_tx(&update_response, json_encoded, DASHIO_MAX_JSON_ENCODED_LEN);
		if (err != DASHIO_DATA_CONTINUE) {
			return err;
		}
		send_err = dashio_send_ota_update(dash_connection, json_encoded);
		if (send_err) {
			return DASHIO_DATA_REQUEST_ERROR;
		}
		float percent = (float)data_control_process_state.fw_bytes_received / data_control_process_state.fw_bytes_to_download * 100;
		send_err = dashio_send_ota_status_percent(dash_connection, percent);
		if (send_err) {
			return DASHIO_DATA_REQUEST_ERROR;
		}
		return DASHIO_DATA_CONTINUE;
	} else {
		send_err = dashio_send_ota_status_msg(dash_connection, "Success");
		if (send_err) {
			return DASHIO_DATA_REQUEST_ERROR;
		}
	}
	return DASHIO_DATA_FINISHED;
}

dashio_data_error_code_t parse_ota(const dashio_data_msg_t *data, dashio_connection_t *dash_connection)
{
	dashio_controls_t data_message_type = data->data_message_type;
	const char *json_str = data->json_str;

	if (json_str == NULL) {
		json_str = ""; // e.g. CANCEL has none
	}
	safe_string_copy(json_to_decode, DASHIO_MAX_JSON_DECODE_LEN, json_str, strlen(json_str));
	dashio_data_error_code_t err = DASHIO_DATA_MESSAGE_ERROR;
	switch (data_message_type) {
	case DASHIO_DATA_MSG_CANCEL:
		/* The app stopped the update: forget it; the next REQUEST starts again */
		LOG_INF("Rx: CANCEL, firmware update stopped");
		dashio_init_data_control_process_state(DASHIO_DATA_TRANSFER_IDLE);
		dashio_ota_end(-ECANCELED);
		err = DASHIO_DATA_FINISHED;
		break;
	case DASHIO_DATA_MSG_SVR_INFO:
		LOG_DBG("Rx: SVR_INFO");
		err = dashio_data_ota_svr_info_handler(dash_connection);
		break;
	case DASHIO_DATA_MSG_SVR_UPD:
		LOG_DBG("Rx: SVR_UPD");
		err = dashio_data_ota_svr_upd_handler(data->payload, data->payload_len, dash_connection);
		break;
	case DASHIO_DATA_MSG_REQUEST:
		LOG_DBG("Rx: REQUEST");
		err = dashio_data_ota_request_handler(dash_connection);
		break;
	case DASHIO_DATA_MSG_UPDATE:
		LOG_DBG("Rx: UPDATE");
		err = dashio_data_ota_update_handler(data->payload, data->payload_len, dash_connection);
		break;
	default:
		break;
	}
	return err;
}
