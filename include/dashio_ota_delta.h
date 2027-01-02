/*
 * Copyright (c) 2027 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Delta updates (CONFIG_DASHIO_OTA_DELTA): the new image, rebuilt in the update slot from the
 * running one and a patch (src/data_control/ota/dashio_ota_delta.c)
 */

#ifndef DASHIO_OTA_DELTA_H
#define DASHIO_OTA_DELTA_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/dfu/flash_img.h>
#include <zephyr/sys/util.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A SHA-256 as the messages have it: 64 lower-case hex digits */
#define DASHIO_OTA_SHA256_LEN 64

/* A patch the Dash server offers */
struct dashio_ota_patch {
	size_t size;              /* With its header */
	const char *sha256;       /* The patch's */
	const char *base_sha256;  /* The image it's made from */
	size_t image_size;        /* The image it makes */
	const char *image_sha256; /* That image's */
};

#if IS_ENABLED(CONFIG_DASHIO_OTA_DELTA)

/* The running image's SHA-256, as the signed file it was installed from has; NULL if not known */
const char *dashio_ota_running_sha256(void);

/*
 * Start a patch, whose image goes to img, just initialised. An error if it isn't for the running
 * image, its details are incomplete, or it was started twice already without getting to its end:
 * the whole image is fetched instead.
 */
int dashio_ota_patch_begin(const struct dashio_ota_patch *patch, struct flash_img_context *img);

/* The patch's next bytes: applied. After an error the patch is no use. */
int dashio_ota_patch_write(const uint8_t *data, size_t len);

/* The whole patch is in: 0 if the image in the update slot is the one the server described */
int dashio_ota_patch_finish(void);

/* The patch is done with, applied or not */
void dashio_ota_patch_end(void);

#else

static inline const char *dashio_ota_running_sha256(void)
{
	return NULL;
}

static inline int dashio_ota_patch_begin(const struct dashio_ota_patch *patch,
					 struct flash_img_context *img)
{
	ARG_UNUSED(patch);
	ARG_UNUSED(img);
	return -ENOTSUP;
}

static inline int dashio_ota_patch_write(const uint8_t *data, size_t len)
{
	ARG_UNUSED(data);
	ARG_UNUSED(len);
	return -ENOTSUP;
}

static inline int dashio_ota_patch_finish(void)
{
	return -ENOTSUP;
}

static inline void dashio_ota_patch_end(void)
{
}

#endif

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_OTA_DELTA_H */
