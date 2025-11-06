/**
 * @file ota_flash_manager.c
 * @brief Low-level OTA flash and MCUboot interface implementation
 */

#include <dashio_ota_flash_manager.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(ota_flash, LOG_LEVEL_INF);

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

static bool initialized = false;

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
	LOG_INF("OTA flash manager initialized");

	return OTA_SUCCESS;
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

ota_result_t ota_flash_erase_slot(ota_slot_t slot)
{
	if (!initialized) {
		LOG_ERR("OTA not initialized");
		return OTA_ERROR_NOT_INITIALIZED;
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

	LOG_INF("Erasing slot %d (size: %zu bytes)...", slot, fa->fa_size);

	ret = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);

	if (ret != 0) {
		LOG_ERR("Failed to erase slot %d: %d", slot, ret);
		return OTA_ERROR_FLASH_ERASE;
	}

	LOG_INF("Slot %d erased successfully", slot);
	return OTA_SUCCESS;
}

ota_result_t ota_flash_write_chunk(ota_slot_t slot, uint32_t offset, const uint8_t *data, size_t len)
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
		LOG_ERR("Write exceeds slot boundary (offset: %u, len: %zu, slot size: %zu)", offset, len, fa->fa_size);
		flash_area_close(fa);
		return OTA_ERROR_INVALID_OFFSET;
	}

	LOG_DBG("Writing %zu bytes to slot %d at offset 0x%x", len, slot, offset);

	ret = flash_area_write(fa, offset, data, len);
	flash_area_close(fa);

	if (ret != 0) {
		LOG_ERR("Failed to write to slot %d: %d", slot, ret);
		return OTA_ERROR_FLASH_WRITE;
	}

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

	int ret = boot_request_upgrade(BOOT_UPGRADE_TEST);
	if (ret != 0) {
		LOG_ERR("Failed to mark image as pending: %d", ret);
		return OTA_ERROR_MCUBOOT;
	}

	LOG_INF("Image marked as pending for next boot");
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

	LOG_INF("Current image confirmed");
	return OTA_SUCCESS;
}

ota_result_t ota_mcuboot_swap_and_reboot(void)
{
	if (!initialized) {
		LOG_ERR("OTA not initialized");
		return OTA_ERROR_NOT_INITIALIZED;
	}

	ota_result_t result = ota_mcuboot_mark_pending();
	if (result != OTA_SUCCESS) {
		return result;
	}

	LOG_WRN("Rebooting to apply firmware update...");
	k_sleep(K_MSEC(100)); /* Allow log to flush */

	sys_reboot(SYS_REBOOT_WARM);

	/* Should not reach here */
	return OTA_ERROR_MCUBOOT;
}

bool ota_mcuboot_is_pending(void)
{
	return boot_is_img_confirmed() == 0;
}

bool ota_mcuboot_is_confirmed(void)
{
	return boot_is_img_confirmed() == 1;
}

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
