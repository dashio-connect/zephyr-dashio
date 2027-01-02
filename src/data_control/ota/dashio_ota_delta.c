/*
 * Copyright (c) 2027 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Delta updates (CONFIG_DASHIO_OTA_DELTA). The patch is applied as it arrives: what's the same is
 * read from the running image, and the new image goes to the update slot through flash_img, as a
 * whole one does. It's the signed image exactly, so MCUboot checks it as it does any other.
 *
 * A patch is a 64-byte header, as esp_delta_ota has, then a detools sequential patch compressed
 * with heatshrink. Everything here runs on the DCM's queue.
 */

#include <dashio_ota_delta.h>
#include <dashio_internals.h>
#include <detools.h>
#include <psa/crypto.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>

LOG_MODULE_REGISTER(dashio_ota_delta, CONFIG_DASHIO_DATA_LOG_LEVEL);

/* With the longest names and version it has */
BUILD_ASSERT(CONFIG_DASHIO_RX_STRINGS_SIZE >= 640,
	     "CONFIG_DASHIO_RX_STRINGS_SIZE must hold the Dash server's offer of a patch");

#define SHA256_BYTES (DASHIO_OTA_SHA256_LEN / 2)

/* The patch's header: this (little-endian), the SHA-256 of the image it's from, then zeros */
#define PATCH_MAGIC      0xfccdde10
#define PATCH_HEADER_LEN 64

/* MCUboot's image format: the header at the image's start, and the trailers after it */
#define IMAGE_MAGIC            0x96f3b83d
#define IMAGE_HEADER_LEN       32
#define IMAGE_TLV_INFO_LEN     4
#define IMAGE_TLV_INFO_MAGIC   0x6907
#define IMAGE_TLV_PROTECTED    0x6908
#define IMAGE_HEADER_SIZE_OFFS 8
#define IMAGE_SIZE_OFFS        12

/* A patch started this often without getting to its end may be what restarts the device */
#define MAX_STARTS 2
#define STARTS_KEY "dashio_ota/patch"

#define RUNNING_SLOT DT_PARTITION_ID(DT_CHOSEN(zephyr_code_partition))

/* The patch last started, kept over a restart until it's done with */
struct patch_starts {
	uint64_t patch; /* A hash of its SHA-256 */
	uint8_t count;
};

static struct {
	bool begun;
	struct detools_apply_patch_t detools;
	const struct flash_area *running;
	off_t from; /* Where the running image is read next, in its slot */
	struct flash_img_context *img;
	size_t patch_size;
	size_t image_size;
	size_t image_written;
	uint8_t header[PATCH_HEADER_LEN];
	size_t header_len;
	char image_sha256[DASHIO_OTA_SHA256_LEN + 1];
} patch;

/* The SHA-256 of part of a flash area, in hex */
static int flash_sha256(const struct flash_area *area, off_t offset, size_t len,
			char hex[DASHIO_OTA_SHA256_LEN + 1])
{
	psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
	uint8_t buf[256];
	size_t digest_len;
	int ret = 0;

	if (psa_crypto_init() != PSA_SUCCESS ||
	    psa_hash_setup(&op, PSA_ALG_SHA_256) != PSA_SUCCESS) {
		return -EIO;
	}
	while (len > 0 && ret == 0) {
		size_t part = MIN(len, sizeof(buf));

		ret = flash_area_read(area, offset, buf, part);
		if (ret == 0 && psa_hash_update(&op, buf, part) != PSA_SUCCESS) {
			ret = -EIO;
		}
		offset += part;
		len -= part;
	}
	if (ret == 0 && psa_hash_finish(&op, buf, sizeof(buf), &digest_len) != PSA_SUCCESS) {
		ret = -EIO;
	}
	(void)psa_hash_abort(&op);
	if (ret == 0) {
		(void)bin2hex(buf, SHA256_BYTES, hex, DASHIO_OTA_SHA256_LEN + 1);
	}
	return ret;
}

/* The length of the signed file an image in a slot came from: header, image and trailers */
static int image_length(const struct flash_area *slot, size_t *len)
{
	uint8_t buf[IMAGE_HEADER_LEN];
	int ret = flash_area_read(slot, 0, buf, sizeof(buf));

	if (ret != 0) {
		return ret;
	}
	if (sys_get_le32(buf) != IMAGE_MAGIC) {
		return -ENOENT;
	}

	uint64_t end = (uint64_t)sys_get_le16(&buf[IMAGE_HEADER_SIZE_OFFS]) +
		       sys_get_le32(&buf[IMAGE_SIZE_OFFS]);
	uint16_t magic;

	do { /* The protected trailers, if it has any, then the others */
		if (end + IMAGE_TLV_INFO_LEN > slot->fa_size) {
			return -EINVAL;
		}
		ret = flash_area_read(slot, (off_t)end, buf, IMAGE_TLV_INFO_LEN);
		if (ret != 0) {
			return ret;
		}
		magic = sys_get_le16(buf);
		end += sys_get_le16(&buf[2]); /* The length counts these 4 bytes */
		if ((magic != IMAGE_TLV_INFO_MAGIC && magic != IMAGE_TLV_PROTECTED) ||
		    sys_get_le16(&buf[2]) < IMAGE_TLV_INFO_LEN || end > slot->fa_size) {
			return -EINVAL;
		}
	} while (magic == IMAGE_TLV_PROTECTED);
	*len = (size_t)end;
	return 0;
}

const char *dashio_ota_running_sha256(void)
{
	static char sha256[DASHIO_OTA_SHA256_LEN + 1]; /* It doesn't change: worked out once */
	const struct flash_area *slot;
	size_t len = 0;

	if (sha256[0] != '\0') {
		return sha256;
	}

	int ret = flash_area_open(RUNNING_SLOT, &slot);

	if (ret == 0) {
		ret = image_length(slot, &len);
		if (ret == 0) {
			ret = flash_sha256(slot, 0, len, sha256);
		}
		flash_area_close(slot);
	}
	if (ret != 0) {
		LOG_WRN("The running image's hash isn't known, so no delta updates: %d", ret);
		return NULL;
	}
	return sha256;
}

/* ======================================= detools ======================================= */

static int from_read(void *arg, uint8_t *buf, size_t size)
{
	ARG_UNUSED(arg);

	int ret = flash_area_read(patch.running, patch.from, buf, size); /* Checks the bounds */

	patch.from += size;
	return ret;
}

static int from_seek(void *arg, int offset)
{
	ARG_UNUSED(arg);
	patch.from += offset;
	return 0;
}

static int to_write(void *arg, const uint8_t *buf, size_t size)
{
	ARG_UNUSED(arg);
	if (size > patch.image_size - patch.image_written) {
		return -EFBIG;
	}
	patch.image_written += size;
	return flash_img_buffered_write(patch.img, buf, size, false);
}

/* ====================================== The patch ====================================== */

static bool is_sha256(const char *hex)
{
	return hex != NULL && strlen(hex) == DASHIO_OTA_SHA256_LEN;
}

/* Count a start of this patch: false if it has had its starts */
static bool may_start(const char *patch_sha256)
{
	struct patch_starts starts = {0};
	uint64_t hash = fnv1a_hash(patch_sha256, strlen(patch_sha256));

	if (settings_load_one(STARTS_KEY, &starts, sizeof(starts)) != sizeof(starts) ||
	    starts.patch != hash) {
		starts = (struct patch_starts){.patch = hash};
	}
	if (starts.count >= MAX_STARTS) {
		LOG_WRN("The patch was started %u times and never finished", starts.count);
		return false;
	}
	starts.count++;
	/* Not counted, it could restart the device for ever */
	return settings_save_one(STARTS_KEY, &starts, sizeof(starts)) == 0;
}

int dashio_ota_patch_begin(const struct dashio_ota_patch *offer, struct flash_img_context *img)
{
	dashio_ota_patch_end();
	if (!is_sha256(offer->sha256) || !is_sha256(offer->base_sha256) ||
	    !is_sha256(offer->image_sha256) || offer->size <= PATCH_HEADER_LEN ||
	    offer->size >= offer->image_size) {
		return -EINVAL;
	}

	const char *running = dashio_ota_running_sha256();

	if (running == NULL || strcmp(offer->base_sha256, running) != 0) {
		LOG_WRN("The patch is for another image than the running one");
		return -ENOENT;
	}
	if (!may_start(offer->sha256)) {
		return -ECANCELED;
	}
	memset(&patch, 0, sizeof(patch));
	patch.begun = true;
	patch.img = img;
	patch.patch_size = offer->size;
	patch.image_size = offer->image_size;
	memcpy(patch.image_sha256, offer->image_sha256, sizeof(patch.image_sha256));

	int ret = flash_area_open(RUNNING_SLOT, &patch.running);

	if (ret == 0) {
		ret = detools_apply_patch_init(&patch.detools, from_read, from_seek,
					       offer->size - PATCH_HEADER_LEN, to_write, NULL);
	}
	if (ret != 0) {
		dashio_ota_patch_end();
	}
	return ret;
}

/* The server's offer may say otherwise, but this patch is for another image */
static bool header_right(void)
{
	char base[DASHIO_OTA_SHA256_LEN + 1];
	const char *running = dashio_ota_running_sha256();

	(void)bin2hex(&patch.header[4], SHA256_BYTES, base, sizeof(base));
	return sys_get_le32(patch.header) == PATCH_MAGIC && running != NULL &&
	       strcmp(base, running) == 0;
}

int dashio_ota_patch_write(const uint8_t *data, size_t len)
{
	if (!patch.begun) {
		return -EINVAL;
	}
	if (patch.header_len < PATCH_HEADER_LEN) {
		size_t part = MIN(len, PATCH_HEADER_LEN - patch.header_len);

		memcpy(&patch.header[patch.header_len], data, part);
		patch.header_len += part;
		data += part;
		len -= part;
		if (patch.header_len == PATCH_HEADER_LEN && !header_right()) {
			LOG_ERR("Not a patch for the running image");
			return -EINVAL;
		}
	}
	if (len == 0) {
		return 0;
	}

	int ret = detools_apply_patch_process(&patch.detools, data, len);

	if (ret < 0) {
		LOG_ERR("The patch doesn't apply: %d", ret);
		return -EIO;
	}
	return 0;
}

int dashio_ota_patch_finish(void)
{
	char sha256[DASHIO_OTA_SHA256_LEN + 1];

	if (!patch.begun) {
		return -EINVAL;
	}

	int ret = detools_apply_patch_finalize(&patch.detools);

	if (ret < 0 || patch.image_written != patch.image_size) {
		LOG_ERR("The patch made %zu bytes of %zu: %d", patch.image_written,
			patch.image_size, ret);
		return -EIO;
	}

	/* Writing what flash_img still holds also has it forget its slot */
	const struct flash_area *slot = patch.img->flash_area;
	uint8_t slot_id = slot->fa_id;

	ret = flash_img_buffered_write(patch.img, NULL, 0, true);
	if (ret == 0) {
		ret = flash_area_open(slot_id, &slot);
	}
	if (ret != 0) {
		return ret;
	}
	ret = flash_sha256(slot, boot_get_image_start_offset(slot_id), patch.image_size, sha256);
	flash_area_close(slot);
	if (ret == 0 && strcmp(sha256, patch.image_sha256) != 0) {
		LOG_ERR("The patch made another image than the server's");
		ret = -EBADMSG;
	}
	return ret;
}

void dashio_ota_patch_end(void)
{
	if (!patch.begun) {
		return;
	}
	patch.begun = false;
	if (patch.running != NULL) {
		flash_area_close(patch.running);
		patch.running = NULL;
	}
	(void)settings_delete(STARTS_KEY);
}
