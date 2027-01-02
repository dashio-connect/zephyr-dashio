/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Firmware updates (CONFIG_DASHIO_DATA_OTA), as DATA OTA messages:
 *
 * - From the app: REQUEST (INFO, UPD) opens the update, then each UPDATE brings a chunk, which the
 *   device acknowledges by asking for the next one.
 * - From the Dash server: REQUEST DASH, from the app, has the device ask the server (SVR_INFO,
 *   unless the request names the version), and SVR_UPD then fetches each chunk. The server sends
 *   REQUEST DASH itself in a rollout, and REQUEST INFO to learn what the device runs.
 *
 * The server can offer a patch in place of the whole image (CONFIG_DASHIO_OTA_DELTA,
 * dashio_ota_delta.c): SVR_UPD then fetches that, and if it's no use, the whole image after all.
 *
 * The Dash server doesn't read the data topic, where the apps get the replies: what it needs goes
 * on the announce topic. That's its INFO's answer, and for an update from the server, ERR and the
 * final STATUS SUCCESS, which also go to the apps.
 *
 * The chunks go to MCUboot's update slot through Zephyr's flash_img. After the last one the
 * device marks the image for a test boot and restarts; the new firmware is confirmed at boot
 * (dashio_ota_init()) unless the application does it.
 */

#include <dashio_ota_flash_manager.h>
#include <dashio_data.h>
#include <dashio_ota_delta.h>
#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/dfu/flash_img.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/logging/log.h>
#include <string.h>
#include <stdlib.h>

LOG_MODULE_REGISTER(dashio_ota_flash_manager, CONFIG_DASHIO_DATA_LOG_LEVEL);

#define MAX_OTA_RETRIES 3 /* Bad chunks in a row before the update fails */

/*
 * The next chunk must come within this, longer for larger chunks. An update from the app ends if it
 * doesn't; one from the Dash server asks again.
 */
#define OTA_CHUNK_TIMEOUT(chunk_size) K_SECONDS(10 + (chunk_size) / 1024)

/*
 * An update from the Dash server ends when no chunk has come for SVR_STALL_LIMIT_MS, the server's
 * limit too. A new connection starts that again, up to SVR_STALL_MAX_MS after the last chunk.
 */
#define SVR_STALL_LIMIT_MS (5 * 60 * MSEC_PER_SEC)
#define SVR_STALL_MAX_MS   (30 * 60 * MSEC_PER_SEC)

/*
 * Chunks are waited for twice as long after each timeout, up to this: on a bad link one can take
 * tens of seconds, and each request brings another copy
 */
#define SVR_CHUNK_TIMEOUT_MAX_S 30

/* The largest chunk the Dash server sends */
#define SVR_CHUNK_MAX 32768

/*
 * The largest chunk of a patch to ask for. Where little has changed it can make 64 times its size
 * in image, and nothing else is handled while that's written.
 */
#define PATCH_CHUNK_MAX 1024

/*
 * Of CONFIG_DASHIO_MODEM_RX_DATA_SIZE, what a modem needs for the rest of a chunk's message: its
 * topic, header and JSON, up to 256 characters
 */
#define LTE_CHUNK_OVERHEAD 192

/*
 * The largest chunk over an A7672, which ends the connection when a message of more than 5120 bytes
 * comes, topic included (measured). A chunk's base64 is 4608 of them, and the rest is for its
 * topic, which has the account's name in it, its header and JSON.
 */
#define SIM7672_CHUNK_MAX 3456

/*
 * A connection over LTE lost this many times in a row while waiting for a chunk: perhaps the chunk
 * is too large for the modem, so smaller ones are asked for, down to SVR_CHUNK_MIN
 */
#define LTE_LOSSES_TO_STEP_DOWN 2
#define SVR_CHUNK_MIN           512

/* The last chunk's acknowledgement goes before the restart */
#define OTA_FINALIZE_DELAY K_MSEC(500)

/* The appID in the Dash server's own requests */
#define DASH_SERVER_APP_ID "dash-server"

/* JSON received and to send (dashio_data.c): DATA messages are handled on the DCM's work queue */
extern char json_to_decode[DASHIO_MAX_JSON_DECODE_LEN];
extern char json_encoded[DASHIO_MAX_JSON_ENCODED_LEN];

/* The update being downloaded */
static struct {
	bool receiving;      /* Between an accepted REQUEST (or SVR_INFO) and the last chunk */
	uint16_t next_chunk; /* From 1 */
	uint8_t retries;     /* Bad chunks in a row */
	uint32_t size;       /* What's downloaded, in bytes: the image, or a patch that makes it */
	uint32_t image_size; /* The image, from the REQUEST or SVR_INFO */
	uint32_t received;
	int64_t last_chunk_ms; /* When the last chunk came, or the update started (uptime) */
	/* From the Dash server only: */
	int64_t svr_stall_ms; /* The stall limit's start: the last chunk, or a later connection */
	uint8_t svr_timeouts; /* Since the last chunk */
	bool svr_info_starts; /* The next SVR_INFO starts an update: a REQUEST DASH asked for it */
	int svr_chunk_size;   /* SVR_UPD's chunkSize; 0: the server sends the chunks as uploaded */
	uint64_t svr_sha256; /* A hash of SVR_INFO's sha256, which tells two files apart; 0: none */
	int svr_image_chunk_size; /* As svr_chunk_size, for the whole image */
	bool svr_patch;           /* A patch is downloaded, not the whole image */
	bool svr_patch_failed;    /* It's no use: the whole image is next */
	char svr_patch_sha256[DASHIO_OTA_SHA256_LEN + 1]; /* Which patch SVR_UPD asks for */
	bool svr_chunk_asked; /* On this connection: if it's lost, the chunk may be why */
	uint8_t lte_losses;   /* Connections lost waiting for a chunk, since the last chunk */
	int svr_chunk_limit;  /* The largest to ask for after such losses; 0: no limit */
	bool svr_by_offset; /* Resumed: chunks are asked for by offset, as their size may change */
	/* The version SVR_UPD asks the server for */
	char svr_fw_version[DASHIO_MAX_SVR_UPD_FW_VERSION_LEN];
} ota;

/*
 * The Dash server's chunks stopped, and SVR_INFO has asked whether it still has the same file, to
 * carry on with. Read on other threads (dashio_ota_holds_broadcasts()).
 */
static atomic_t svr_stalled;

/*
 * The version the last REQUEST DASH named, which SVR_INFO's answer must have; empty if none. Apart
 * from ota, which an update under way still uses.
 */
static char svr_wanted_version[DASHIO_MAX_SVR_UPD_FW_VERSION_LEN];
/* Its size, if the app gave it: the version is fetched even if the server's answer is another */
static int svr_wanted_size;

/*
 * Written through Zephyr's flash_img, which puts it where the board's MCUboot mode expects it (one
 * sector in with swap using offset, the default on Zephyr main) and erases as it goes
 * (CONFIG_IMG_ERASE_PROGRESSIVELY).
 */
static struct flash_img_context img_ctx;

/* ======================================== JSON ======================================== */

/* delta, in the Dash server's offers: a patch that makes the image */
struct ota_patch_rx {
	int size;
	char *sha256;
	char *baseSha256; /* The image it's made from */
};

static const struct json_obj_descr ota_patch_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct ota_patch_rx, size, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_patch_rx, sha256, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_patch_rx, baseSha256, JSON_TOK_STRING),
};

/* REQUEST from the app */
struct ota_request_rx {
	char *appID;
	char *action; /* INFO, UPD or DASH */
	char *devType;
	char *fwVersion;
	char *manuID;
	char *modelID;
	int size;
	int numChunks;
	char *sha256; /* From the Dash server: the whole image's */
	struct ota_patch_rx delta;
};

static const struct json_obj_descr ota_request_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct ota_request_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_rx, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_rx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_rx, fwVersion, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_rx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_rx, modelID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_rx, size, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_request_rx, numChunks, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_request_rx, sha256, JSON_TOK_STRING),
	JSON_OBJ_DESCR_OBJECT(struct ota_request_rx, delta, ota_patch_rx_descr),
};

/* The reply to a REQUEST: this device's firmware, and the chunk size it takes */
struct ota_request_tx {
	const char *appID;
	const char *action;
	const char *fwVersion;
	const char *manuID;
	const char *modelID;
	int chunkSize;
	const char *imageSha256; /* To the Dash server, if the device takes patches */
};

static const struct json_obj_descr ota_request_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct ota_request_tx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_tx, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_tx, fwVersion, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_tx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_tx, modelID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_request_tx, chunkSize, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_request_tx, imageSha256, JSON_TOK_STRING),
};

/* A chunk, from the app (UPDATE) or the server (SVR_UPD): its number and the FNV-1a hash */
struct ota_chunk_rx {
	char *appID; /* UPDATE only */
	int chunkNum;
	int offset;     /* SVR_UPD only, in place of chunkNum when it was asked for by offset */
	char *dataType; /* UPDATE only; unused */
	char *hash;
	bool delta; /* SVR_UPD only: of a patch, not the image */
};

static const struct json_obj_descr ota_chunk_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct ota_chunk_rx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_chunk_rx, chunkNum, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_chunk_rx, offset, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_chunk_rx, dataType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_chunk_rx, hash, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_chunk_rx, delta, JSON_TOK_TRUE),
};

/* UPDATE's reply to the app: the chunk wanted next (the same one again after a bad one) */
struct ota_update_tx {
	const char *appID;
	int chunkNum;
};

static const struct json_obj_descr ota_update_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct ota_update_tx, appID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_update_tx, chunkNum, JSON_TOK_NUMBER),
};

/* SVR_INFO from the server: the firmware it holds for this device */
struct ota_svr_info_rx {
	char *devType;
	char *fwVersion;
	char *manuID;
	char *modelID;
	int size;
	int chunkSize;             /* If the server cuts the file to size; an older one doesn't */
	char *sha256;              /* With chunkSize: the whole image's */
	struct ota_patch_rx delta; /* If the server has one for the image the device runs */
};

static const struct json_obj_descr ota_svr_info_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_rx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_rx, fwVersion, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_rx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_rx, modelID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_rx, size, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_rx, chunkSize, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_rx, sha256, JSON_TOK_STRING),
	JSON_OBJ_DESCR_OBJECT(struct ota_svr_info_rx, delta, ota_patch_rx_descr),
};

/* SVR_INFO to the server: which firmware this device takes, and the largest chunk */
struct ota_svr_info_tx {
	const char *devType;
	const char *manuID;
	const char *modelID;
	const char *fwVersion; /* The one running */
	int chunkSize;
};

static const struct json_obj_descr ota_svr_info_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_tx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_tx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_tx, modelID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_tx, fwVersion, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_info_tx, chunkSize, JSON_TOK_NUMBER),
};

/* SVR_UPD to the server: a chunk of a firmware version */
struct ota_svr_upd_tx {
	const char *devType;
	const char *fwVersion;
	const char *manuID;
	const char *modelID;
	int chunkNum;
	int offset;    /* In place of chunkNum */
	int chunkSize; /* Left out when the chunks are the ones the file was uploaded in */
	const char *deltaSha256; /* The patch wanted; left out for the whole image */
};

/* By number; without the last two fields, the chunk as it was uploaded */
static const struct json_obj_descr ota_svr_upd_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, fwVersion, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, modelID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, chunkNum, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, chunkSize, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, deltaSha256, JSON_TOK_STRING),
};

static const struct json_obj_descr ota_svr_upd_offset_tx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, devType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, fwVersion, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, manuID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, modelID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, offset, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, chunkSize, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct ota_svr_upd_tx, deltaSha256, JSON_TOK_STRING),
};

/* Parse json_to_decode into val, whose numbers the caller has set to the sentinel */
static dashio_data_error_code_t parse_json(const struct json_obj_descr *descr, size_t descr_len,
					   void *val)
{
	return (json_obj_parse(json_to_decode, strlen(json_to_decode), descr, descr_len, val) < 0)
		       ? DASHIO_JSON_PARSE_ERROR
		       : DASHIO_DATA_CONTINUE;
}

#define PARSE_JSON(descr, val) parse_json(descr, ARRAY_SIZE(descr), val)

typedef int (*ota_send_fn)(const dashio_connection_t *to, const char *json);

static dashio_data_error_code_t send_json(ota_send_fn send, const dashio_connection_t *to,
					  const struct json_obj_descr *descr, size_t descr_len,
					  const void *val)
{
	if (json_obj_encode_buf(descr, descr_len, val, json_encoded, sizeof(json_encoded)) != 0) {
		return DASHIO_JSON_ENCODE_ERROR;
	}
	return (send(to, json_encoded) == 0) ? DASHIO_DATA_CONTINUE : DASHIO_DATA_REQUEST_ERROR;
}

#define SEND_JSON(send, to, descr, val) send_json(send, to, descr, ARRAY_SIZE(descr), val)

/* ================================ The update in progress ================================ */

/*
 * From the update's REQUEST until the device restarts into the new firmware, or the update ends:
 * its chunks stopped coming, the app cancelled it, or it failed. Broadcasts are held back
 * meanwhile, except while the Dash server's chunks have stopped (dashio_ota_holds_broadcasts()).
 */
static atomic_t ota_active;

static void ota_timeout_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(ota_timeout_work, ota_timeout_handler);

static void ota_finalize_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(ota_finalize_work, ota_finalize_handler);

static void ota_reset(bool receiving)
{
	memset(&ota, 0, sizeof(ota));
	atomic_set(&svr_stalled, 0);
	ota.receiving = receiving;
	ota.next_chunk = 1;
}

/* The largest chunk to take on a connection */
static int chunk_size(const dashio_connection_t *conn)
{
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	if (conn->connection == DASHIO_LTE_CONN) {
		int most =
			MIN(CONFIG_DASHIO_OTA_CHUNK_SIZE,
			    ROUND_DOWN(CONFIG_DASHIO_MODEM_RX_DATA_SIZE - LTE_CHUNK_OVERHEAD, 4));

		return IS_ENABLED(CONFIG_DASHIO_MODEM_SIM7672_SUPPORT)
			       ? MIN(most, SIM7672_CHUNK_MAX)
			       : most;
	}
#else
	ARG_UNUSED(conn);
#endif
	return CONFIG_DASHIO_OTA_CHUNK_SIZE;
}

/* The largest chunk the Dash server may send, on the connection to it now */
static int svr_chunk_max(void)
{
	dashio_connection_t server;

	dashio_conn_dash_server_init(&server, DASHIO_MQTT_MSG_ANNOUNCE);
	return MIN(chunk_size(&server), SVR_CHUNK_MAX);
}

/* @size, or less after connections lost waiting for a chunk */
static int svr_chunk_limited(int size)
{
	return (ota.svr_chunk_limit > 0) ? MIN(size, ota.svr_chunk_limit) : size;
}

bool dashio_ota_in_progress(void)
{
	return atomic_get(&ota_active);
}

bool dashio_ota_holds_broadcasts(void)
{
	return atomic_get(&ota_active) && !atomic_get(&svr_stalled);
}

/* An update started, or a chunk came: wait for the next one */
static void ota_begin(const dashio_connection_t *from)
{
	if (!atomic_set(&ota_active, 1)) {
		dashio_app_event(DASHIO_APP_EVT_OTA_STARTED, from, 0);
	}
	ota.last_chunk_ms = k_uptime_get();
	ota.svr_stall_ms = ota.last_chunk_ms;
	ota.svr_timeouts = 0;
	ota.lte_losses = 0;
	atomic_set(&svr_stalled, 0);
	dashio_work_reschedule(&ota_timeout_work, OTA_CHUNK_TIMEOUT(chunk_size(from)));
}

void dashio_ota_end(int reason)
{
	(void)k_work_cancel_delayable(&ota_timeout_work);
	dashio_ota_patch_end();
	if (atomic_set(&ota_active, 0)) {
		LOG_WRN("Firmware update ended: %d", reason);
		dashio_app_event(DASHIO_APP_EVT_OTA_ENDED, NULL, reason);
	}
}

/* An update from the Dash server is waiting for a chunk */
static bool svr_download_under_way(void)
{
	return atomic_get(&ota_active) && ota.receiving && ota.svr_fw_version[0] != '\0' &&
	       ota.received < ota.size;
}

static dashio_data_error_code_t send_svr_info(void);

/* Wait for what the Dash server was asked for */
static void svr_wait(void)
{
	int seconds = (10 + svr_chunk_max() / 1024) << MIN(ota.svr_timeouts, 4);

	dashio_work_reschedule(&ota_timeout_work, K_SECONDS(MIN(seconds, SVR_CHUNK_TIMEOUT_MAX_S)));
}

static bool svr_stall_over(void)
{
	int64_t now = k_uptime_get();

	return now - ota.svr_stall_ms >= SVR_STALL_LIMIT_MS ||
	       now - ota.last_chunk_ms >= SVR_STALL_MAX_MS;
}

/*
 * The Dash server's chunks stopped, or the connection to it is new: ask for the file's details
 * again. The answer carries the update on (resume_svr_download()); without one, ask again.
 */
static void svr_download_ask_again(void)
{
	atomic_set(&svr_stalled, 1);
#if IS_ENABLED(CONFIG_DASHIO_DASH_SERVER)
	dashio_server_retry_now(); /* If it isn't connected: a reconnect's backoff grows to 5 min */
#endif
	(void)send_svr_info();
	svr_wait();
}

static void ota_timeout_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	if (svr_download_under_way() && !svr_stall_over()) {
		ota.svr_timeouts++;
		LOG_INF("No chunk from the Dash server: asking again from byte %u", ota.received);
		svr_download_ask_again();
		return;
	}
	ota_reset(false);
	dashio_ota_end(-ETIMEDOUT);
}

/* The whole image is written: have MCUboot test it at the next boot, and restart */
static void ota_finalize_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	int ret = boot_request_upgrade(BOOT_UPGRADE_TEST);

	if (ret != 0) {
		LOG_ERR("The update can't be marked for the next boot: %d", ret);
		ota.receiving = false;
		dashio_ota_end(-EIO);
		return;
	}
	dashio_app_event(DASHIO_APP_EVT_REBOOTING, NULL, DASHIO_REBOOT_OTA);
	k_sleep(K_MSEC(100)); /* For the event's handlers and the log */
	sys_reboot(SYS_REBOOT_COLD);
}

/* Whether version ("major.minor.patch[+tweak]") is newer than the running firmware */
static bool newer_than_running(const char *version)
{
	static const uint32_t running[] = {APP_VERSION_MAJOR, APP_VERSION_MINOR, APP_PATCHLEVEL,
					   APP_TWEAK};
	static const char separator[] = {'.', '.', '+'};
	uint32_t offered[ARRAY_SIZE(running)] = {0};
	const char *p = version;

	if (version == NULL) {
		return false;
	}
	for (size_t i = 0; i < ARRAY_SIZE(offered); i++) {
		char *end;

		offered[i] = strtoul(p, &end, 10);
		if (end == p) {
			return false;
		}
		if (i == ARRAY_SIZE(separator) || (i == 2 && *end == '\0')) {
			break; /* The tweak is optional */
		}
		if (*end != separator[i]) {
			return false;
		}
		p = end + 1;
	}
	for (size_t i = 0; i < ARRAY_SIZE(running); i++) {
		if (offered[i] != running[i]) {
			return offered[i] > running[i];
		}
	}
	return false;
}

static bool equal(const char *received, const char *ours)
{
	return (received != NULL) && (strcmp(received, ours) == 0);
}

/* An update is for this device (type, manufacturer, model) and newer than what runs */
static dashio_data_error_code_t check_update(const char *dev_type, const char *manu_id,
					     const char *model_id, const char *fw_version)
{
	if (!equal(dev_type, dashio_device.device_type) ||
	    !equal(manu_id, CONFIG_DASHIO_OTA_MANUFACTURER_ID) ||
	    !equal(model_id, CONFIG_DASHIO_OTA_MODEL_ID)) {
		return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
	}
	return newer_than_running(fw_version) ? DASHIO_DATA_CONTINUE : DASHIO_DATA_REVISION_ERROR;
}

/*
 * The update has passed its checks: open the update slot and take its chunks. Until then chunks
 * are refused, so none is written for an update the device turned down. An image bigger than
 * the slot is refused before anything is written; one without a size (the sentinel, or any
 * negative) isn't checked.
 */
static dashio_data_error_code_t ota_receive(int size, const dashio_connection_t *from)
{
	dashio_ota_patch_end();

	int ret = flash_img_init(&img_ctx); /* Erases nothing: chunks erase as they're written */

	if (ret != 0) {
		LOG_ERR("Update slot not opened: %d", ret);
		return DASHIO_DATA_REQUEST_ERROR;
	}
	if (size > 0 && (size_t)size > img_ctx.flash_area->fa_size) {
		LOG_ERR("Update of %d bytes is bigger than the %zu-byte slot", size,
			(size_t)img_ctx.flash_area->fa_size);
		return DASHIO_OTA_IMAGE_TOO_BIG;
	}
	ota_reset(true);
	ota.size = size;
	ota.image_size = size;
	ota_begin(from);
	return DASHIO_DATA_CONTINUE;
}

static float progress_percent(void)
{
	return (ota.size > 0) ? (float)ota.received * 100 / ota.size : 0;
}

/*
 * A chunk (UPDATE or SVR_UPD): written if it's the one wanted and its hash matches, which moves
 * ota.next_chunk on; a bad one is asked for again, up to MAX_OTA_RETRIES in a row. After the
 * last chunk, DASHIO_DATA_FINISHED: the device restarts into the update shortly. A patch that's no
 * use sets ota.svr_patch_failed.
 */
static dashio_data_error_code_t take_chunk(const struct ota_chunk_rx *rx, const uint8_t *chunk,
					   size_t chunk_len, const dashio_connection_t *from)
{
	if (!ota.receiving) {
		return DASHIO_DATA_NOT_RECEIVING_ERROR; /* No update accepted */
	}
	if (rx->chunkNum != ota.next_chunk) {
		return DASHIO_DATA_CHUNK_ORDER_ERROR;
	}

	uint64_t hash = fnv1a_hash((const char *)chunk, chunk_len);
	bool good = (chunk != NULL) && (chunk_len > 0) && (rx->hash != NULL) &&
		    (hex_string_to_uint64(rx->hash) == hash);

	LOG_DBG("Chunk %d: %zu bytes, hash %llx, sent %s", rx->chunkNum, chunk_len, hash,
		(rx->hash != NULL) ? rx->hash : "none");
	if (!good) {
		if (++ota.retries == MAX_OTA_RETRIES) {
			ota.retries = 0;
			return DASHIO_DATA_NOT_RECEIVING_ERROR;
		}
		return DASHIO_DATA_CONTINUE; /* Ask for it again */
	}

	int ret = ota.svr_patch ? dashio_ota_patch_write(chunk, chunk_len)
				: flash_img_buffered_write(&img_ctx, chunk, chunk_len, false);

	if (ret != 0 && ota.svr_patch) {
		ota.svr_patch_failed = true;
		return DASHIO_DATA_CONTINUE;
	}
	if (ret != 0) {
		LOG_ERR("Chunk %d not written: %d", rx->chunkNum, ret);
		ota.receiving = false;
		return DASHIO_DATA_NOT_RECEIVING_ERROR;
	}
	ota.retries = 0;
	ota.next_chunk++;
	ota.received += chunk_len;
	ota_begin(from);
	if (ota.received != ota.size) {
		return DASHIO_DATA_CONTINUE;
	}

	/* The last chunk: write what flash_img still holds, then restart into it */
	if (ota.svr_patch) {
		if (dashio_ota_patch_finish() != 0) {
			ota.svr_patch_failed = true;
			return DASHIO_DATA_CONTINUE;
		}
		dashio_ota_patch_end();
		ret = 0;
	} else {
		ret = flash_img_buffered_write(&img_ctx, NULL, 0, true);
	}
	if (ret != 0) {
		LOG_ERR("The end of the update not written: %d", ret);
		ota.receiving = false;
		return DASHIO_DATA_NOT_RECEIVING_ERROR;
	}
	LOG_INF("Update downloaded: %u bytes", ota.received);
	(void)k_work_cancel_delayable(&ota_timeout_work);
	dashio_work_schedule(&ota_finalize_work, OTA_FINALIZE_DELAY);
	return DASHIO_DATA_FINISHED;
}

/* After a chunk: progress to the app, or SUCCESS after the last one */
static dashio_data_error_code_t send_progress(const dashio_connection_t *to, bool finished)
{
	int err = finished ? dashio_send_ota_status_msg(to, "SUCCESS")
			   : dashio_send_ota_status_percent(to, progress_percent());

	return (err == 0) ? DASHIO_DATA_CONTINUE : DASHIO_DATA_REQUEST_ERROR;
}

/* =================================== From the app =================================== */

/* UPDATE: a chunk; the reply asks for the next */
static dashio_data_error_code_t update_handler(const uint8_t *chunk, size_t chunk_len,
					       const dashio_connection_t *from)
{
	struct ota_chunk_rx rx = {.chunkNum = DASHIO_JSON_OPTIONAL_INT_SENTINEL};
	dashio_data_error_code_t err = PARSE_JSON(ota_chunk_rx_descr, &rx);

	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	if (rx.chunkNum == DASHIO_JSON_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	err = take_chunk(&rx, chunk, chunk_len, from);
	if (err == DASHIO_DATA_CONTINUE) {
		struct ota_update_tx tx = {
			.appID = (rx.appID != NULL) ? rx.appID : "",
			.chunkNum = ota.next_chunk,
		};

		err = SEND_JSON(dashio_send_ota_update, from, ota_update_tx_descr, &tx);
	}
	if (err == DASHIO_DATA_CONTINUE || err == DASHIO_DATA_FINISHED) {
		bool finished = (err == DASHIO_DATA_FINISHED);

		err = send_progress(from, finished);
		if (err == DASHIO_DATA_CONTINUE && finished) {
			err = DASHIO_DATA_FINISHED;
		}
	}
	return err;
}

/* ================================ From the Dash server ================================ */

/* Ask the server which firmware it holds for this device: it answers SVR_INFO */
static dashio_data_error_code_t send_svr_info(void)
{
	struct ota_svr_info_tx tx = {
		.devType = dashio_device.device_type,
		.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID,
		.modelID = CONFIG_DASHIO_OTA_MODEL_ID,
		.fwVersion = APP_VERSION_TWEAK_STRING,
		.chunkSize = svr_chunk_limited(svr_chunk_max()),
	};
	dashio_connection_t server;

	dashio_conn_dash_server_init(&server, DASHIO_MQTT_MSG_ANNOUNCE);
	return SEND_JSON(dashio_send_ota_svr_info, &server, ota_svr_info_tx_descr, &tx);
}

/* Ask the server for the chunk wanted next of ota.svr_fw_version */
static dashio_data_error_code_t send_svr_upd(void)
{
	struct ota_svr_upd_tx tx = {
		.devType = dashio_device.device_type,
		.fwVersion = ota.svr_fw_version,
		.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID,
		.modelID = CONFIG_DASHIO_OTA_MODEL_ID,
		.chunkNum = ota.next_chunk,
		.offset = ota.received,
		.chunkSize = ota.svr_chunk_size,
		.deltaSha256 = ota.svr_patch_sha256,
	};
	size_t left_out = ota.svr_patch ? 0 : 1;
	dashio_connection_t server;

	ota.svr_chunk_asked = true;
	dashio_conn_dash_server_init(&server, DASHIO_MQTT_MSG_ANNOUNCE);
	if (ota.svr_by_offset) {
		return send_json(dashio_send_ota_svr_upd, &server, ota_svr_upd_offset_tx_descr,
				 ARRAY_SIZE(ota_svr_upd_offset_tx_descr) - left_out, &tx);
	}
	if (ota.svr_chunk_size == 0) {
		left_out = 2;
	}
	return send_json(dashio_send_ota_svr_upd, &server, ota_svr_upd_tx_descr,
			 ARRAY_SIZE(ota_svr_upd_tx_descr) - left_out, &tx);
}

/* Firmware the Dash server holds for this device */
struct svr_offer {
	const char *fw_version;
	int size;
	int chunk_size; /* 0: the chunks are the ones the file was uploaded in */
	const char *sha256;
	const struct ota_patch_rx *patch; /* Its size is 0 if there's none */
};

static int patch_chunk_size(int image_chunk_size)
{
	return MIN(image_chunk_size, PATCH_CHUNK_MAX);
}

/* Download the patch in place of the image, if there's one this device can use */
static void try_patch(const struct svr_offer *offer)
{
	if (offer->patch == NULL || offer->patch->size <= 0 || offer->chunk_size <= 0) {
		return;
	}

	const struct dashio_ota_patch patch = {
		.size = offer->patch->size,
		.sha256 = offer->patch->sha256,
		.base_sha256 = offer->patch->baseSha256,
		.image_size = offer->size,
		.image_sha256 = offer->sha256,
	};
	int ret = dashio_ota_patch_begin(&patch, &img_ctx);

	if (ret != 0) {
		LOG_INF("The patch isn't used (%d): the whole image is fetched", ret);
		return;
	}
	LOG_INF("A patch of %zu bytes makes the %zu-byte image", patch.size, patch.image_size);
	ota.svr_patch = true;
	ota.size = patch.size;
	ota.svr_chunk_size = patch_chunk_size(offer->chunk_size);
	safe_string_copy(ota.svr_patch_sha256, sizeof(ota.svr_patch_sha256), patch.sha256,
			 strlen(patch.sha256));
}

/* Download what the server offers: open the slot and ask for the first chunk */
static dashio_data_error_code_t start_svr_download(const struct svr_offer *offer,
						   const dashio_connection_t *from,
						   const dashio_connection_t *progress_to)
{
	dashio_data_error_code_t err = ota_receive(offer->size, from);

	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	ota.svr_chunk_size = offer->chunk_size;
	ota.svr_image_chunk_size = offer->chunk_size;
	ota.svr_sha256 =
		(offer->sha256 != NULL) ? fnv1a_hash(offer->sha256, strlen(offer->sha256)) : 0;
	safe_string_copy(ota.svr_fw_version, sizeof(ota.svr_fw_version), offer->fw_version,
			 strlen(offer->fw_version));
	try_patch(offer);
	err = send_svr_upd();
	return (err == DASHIO_DATA_CONTINUE) ? send_progress(progress_to, false) : err;
}

/* The patch is no use: the same update goes on with the whole image, from its first chunk */
static dashio_data_error_code_t fetch_whole_image(const dashio_connection_t *from)
{
	const dashio_connection_t everyone = {.connection = DASHIO_ALL_CONN};
	char fw_version[sizeof(ota.svr_fw_version)];
	uint64_t svr_sha256 = ota.svr_sha256;
	const struct svr_offer offer = {
		.fw_version = fw_version,
		.size = ota.image_size,
		.chunk_size = ota.svr_image_chunk_size,
	};

	LOG_WRN("The patch is no use: the whole image is fetched");
	memcpy(fw_version, ota.svr_fw_version, sizeof(fw_version));

	dashio_data_error_code_t err = start_svr_download(&offer, from, &everyone);

	ota.svr_sha256 = svr_sha256;
	return err;
}

/* The server still has the file whose download stopped */
static bool same_svr_file(const struct ota_svr_info_rx *rx, uint64_t sha256)
{
	return equal(rx->fwVersion, ota.svr_fw_version) && (uint32_t)rx->size == ota.image_size &&
	       (sha256 == ota.svr_sha256 || sha256 == 0 || ota.svr_sha256 == 0);
}

/*
 * Carry on with a download that stopped, from what's written. The chunks may have another size on
 * this connection, so they're asked for by offset; an older server sends the same ones as before,
 * by number.
 */
static dashio_data_error_code_t resume_svr_download(int svr_chunk_size,
						    const dashio_connection_t *from)
{
	if (ota.svr_patch && svr_chunk_size == 0) {
		ota.svr_image_chunk_size = 0;
		return fetch_whole_image(from); /* An older server, which has no patches */
	}
	LOG_INF("Update resumed from byte %u of %u", ota.received, ota.size);
	atomic_set(&svr_stalled, 0);
	svr_chunk_size = svr_chunk_limited(svr_chunk_size); /* The answer to an earlier question */
	ota.svr_image_chunk_size = svr_chunk_size;
	if (ota.svr_patch) {
		/* Its bytes are asked for by its hash, whatever patch the server offers now */
		svr_chunk_size = patch_chunk_size(svr_chunk_size);
	}
	ota.svr_chunk_size = svr_chunk_size;
	ota.svr_by_offset = (svr_chunk_size > 0);
	svr_wait();

	const dashio_connection_t everyone = {.connection = DASHIO_ALL_CONN};
	dashio_data_error_code_t err = send_svr_upd();

	/* The apps see that it's going again */
	return (err == DASHIO_DATA_CONTINUE) ? send_progress(&everyone, false) : err;
}

/*
 * SVR_INFO: the firmware the server holds; download it if it's for this device and newer, and the
 * version the app chose if it chose one. Without a size the download would never end.
 */
static dashio_data_error_code_t svr_info_handler(const dashio_connection_t *from)
{
	struct ota_svr_info_rx rx = {.size = DASHIO_JSON_OPTIONAL_INT_SENTINEL};
	int most = svr_chunk_max();
	dashio_data_error_code_t err = PARSE_JSON(ota_svr_info_rx_descr, &rx);

	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	if (rx.size <= 0 || rx.chunkSize < 0 || rx.chunkSize > most) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	err = check_update(rx.devType, rx.manuID, rx.modelID, rx.fwVersion);
	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}

	const dashio_connection_t everyone = {.connection = DASHIO_ALL_CONN};

	if (svr_wanted_version[0] != '\0' && !equal(rx.fwVersion, svr_wanted_version)) {
		if (svr_wanted_size <= 0) {
			LOG_WRN("The server offers %s, not %s", rx.fwVersion, svr_wanted_version);
			return DASHIO_DATA_REVISION_ERROR;
		}
		/* The app chose an older one of the server's files, which has no patch */
		if (svr_download_under_way() && !ota.svr_info_starts) {
			return atomic_get(&svr_stalled) ? resume_svr_download(rx.chunkSize, from)
							: DASHIO_DATA_CONTINUE;
		}

		const struct svr_offer wanted = {
			.fw_version = svr_wanted_version,
			.size = svr_wanted_size,
			.chunk_size = most,
		};

		return start_svr_download(&wanted, from, &everyone);
	}

	uint64_t sha256 = (rx.sha256 != NULL) ? fnv1a_hash(rx.sha256, strlen(rx.sha256)) : 0;

	if (svr_download_under_way() && !ota.svr_info_starts && same_svr_file(&rx, sha256)) {
		if (!atomic_get(&svr_stalled)) {
			/* A late chunk carried the update on already */
			return DASHIO_DATA_CONTINUE;
		}
		return resume_svr_download(rx.chunkSize, from);
	}

	const struct svr_offer offer = {
		.fw_version = rx.fwVersion,
		.size = rx.size,
		.chunk_size = rx.chunkSize,
		.sha256 = rx.sha256,
		.patch = &rx.delta,
	};

	return start_svr_download(&offer, from, &everyone);
}

/*
 * A chunk already taken, as it was asked for more than once, or one asked for by number before the
 * download went on by offset. The one wanted is taken however late it is.
 */
static bool svr_chunk_stale(const struct ota_chunk_rx *rx)
{
	if (!svr_download_under_way()) {
		return false;
	}
	if (rx->delta != ota.svr_patch) {
		return true; /* Of the patch given up, or asked for before it */
	}
	return (ota.svr_by_offset ? rx->offset != (int)ota.received
				  : rx->chunkNum < ota.next_chunk);
}

/*
 * SVR_UPD: a chunk from the server; ask for the next. Progress goes to every connection, and
 * SUCCESS to the server too: first, as the device restarts soon after.
 */
static dashio_data_error_code_t svr_upd_handler(const uint8_t *chunk, size_t chunk_len,
						const dashio_connection_t *from)
{
	struct ota_chunk_rx rx = {
		.chunkNum = DASHIO_JSON_OPTIONAL_INT_SENTINEL,
		.offset = DASHIO_JSON_OPTIONAL_INT_SENTINEL,
	};
	dashio_data_error_code_t err = PARSE_JSON(ota_chunk_rx_descr, &rx);
	const dashio_connection_t everyone = {.connection = DASHIO_ALL_CONN};

	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	if (rx.chunkNum == DASHIO_JSON_OPTIONAL_INT_SENTINEL &&
	    rx.offset == DASHIO_JSON_OPTIONAL_INT_SENTINEL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	if (svr_chunk_stale(&rx)) {
		LOG_DBG("A chunk that isn't wanted any more");
		return DASHIO_DATA_CONTINUE;
	}
	if (ota.svr_by_offset) {
		rx.chunkNum = ota.next_chunk; /* Its offset is right */
	}
	err = take_chunk(&rx, chunk, chunk_len, from);
	if (ota.svr_patch_failed) {
		return fetch_whole_image(from);
	}
	if (err == DASHIO_DATA_CONTINUE) {
		err = send_svr_upd();
	}
	if (err == DASHIO_DATA_CONTINUE || err == DASHIO_DATA_FINISHED) {
		bool finished = (err == DASHIO_DATA_FINISHED);

		if (finished) {
			dashio_connection_t server;

			dashio_conn_dash_server_init(&server, DASHIO_MQTT_MSG_ANNOUNCE);
			(void)send_progress(&server, true);
		}
		err = send_progress(&everyone, finished);
		if (err == DASHIO_DATA_CONTINUE && finished) {
			err = DASHIO_DATA_FINISHED;
		}
	}
	return err;
}

/* ===================================== REQUEST ===================================== */

/* An ID in a request that may leave it out: this device's if it's there */
static bool ours_if_given(const char *received, const char *ours)
{
	return (received == NULL) || (strcmp(received, ours) == 0);
}

/*
 * REQUEST from the app or the Dash server. INFO: this device's firmware; it needs no devType, as
 * the server asks before it knows the device. UPD: an update from the app, opened if it's for this
 * device and newer. DASH: an update from the Dash server: the version named in the request, if the
 * request is for this device and the version is newer, or else the one found with SVR_INFO. A
 * request that names the version but not its size, as the Dash apps', needs SVR_INFO for the size.
 * Sets *from_server for DASH.
 */
static dashio_data_error_code_t request_handler(const dashio_connection_t *from, bool *from_server)
{
	struct ota_request_rx rx = {
		.size = DASHIO_JSON_OPTIONAL_INT_SENTINEL,
		.numChunks = DASHIO_JSON_OPTIONAL_INT_SENTINEL,
	};
	dashio_data_error_code_t err = PARSE_JSON(ota_request_rx_descr, &rx);

	if (err != DASHIO_DATA_CONTINUE) {
		return err;
	}
	if (rx.action == NULL) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	dashio_controls_t action = parse_dashio_control(rx.action);

	*from_server = (action == DASHIO_DATA_ACTION_DASH);
	if (rx.devType == NULL && action != DASHIO_DATA_ACTION_INFO) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	switch (action) {
	case DASHIO_DATA_ACTION_INFO:
		break;
	case DASHIO_DATA_ACTION_DASH:
		/* No reply: the server's chunks, and progress, follow */
		svr_wanted_version[0] = '\0';
		svr_wanted_size = 0;
		ota.svr_info_starts = true; /* A new update, not the one under way */
		if (rx.fwVersion == NULL) {
			return send_svr_info(); /* The server's answer is checked */
		}
		if (!equal(rx.devType, dashio_device.device_type) ||
		    !ours_if_given(rx.manuID, CONFIG_DASHIO_OTA_MANUFACTURER_ID) ||
		    !ours_if_given(rx.modelID, CONFIG_DASHIO_OTA_MODEL_ID)) {
			return DASHIO_DATA_INVALID_DEVICE_TYPE_ERROR;
		}
		if (!newer_than_running(rx.fwVersion)) {
			return DASHIO_DATA_REVISION_ERROR;
		}
		safe_string_copy(svr_wanted_version, sizeof(svr_wanted_version), rx.fwVersion,
				 strlen(rx.fwVersion));
		if (rx.size <= 0) {
			return send_svr_info();
		}
		if (!equal(rx.appID, DASH_SERVER_APP_ID) && dashio_ota_running_sha256() != NULL) {
			/* An app doesn't know whether the server has a patch */
			svr_wanted_size = rx.size;
			return send_svr_info();
		}

		/* A server that doesn't cut the file to size ignores the chunk size */
		const struct svr_offer offer = {
			.fw_version = rx.fwVersion,
			.size = rx.size,
			.chunk_size = svr_chunk_max(),
			.sha256 = rx.sha256,
			.patch = &rx.delta,
		};

		return start_svr_download(&offer, from, from);
	case DASHIO_DATA_ACTION_UPD:
		err = check_update(rx.devType, rx.manuID, rx.modelID, rx.fwVersion);
		if (err == DASHIO_DATA_CONTINUE) {
			err = ota_receive(rx.size, from);
		}
		if (err != DASHIO_DATA_CONTINUE) {
			return err;
		}
		break;
	default:
		LOG_WRN("OTA REQUEST action %s unknown", rx.action);
		return DASHIO_DATA_NOT_SUPPORTED;
	}

	struct ota_request_tx tx = {
		.appID = (rx.appID != NULL) ? rx.appID : "BRDCST",
		.action = rx.action,
		.fwVersion = APP_VERSION_TWEAK_STRING,
		.manuID = CONFIG_DASHIO_OTA_MANUFACTURER_ID,
		.modelID = CONFIG_DASHIO_OTA_MODEL_ID,
		.chunkSize = chunk_size(from),
	};

	dashio_connection_t to = *from;
	size_t fields = ARRAY_SIZE(ota_request_tx_descr) - 1;

	if (action == DASHIO_DATA_ACTION_INFO && dashio_conn_is_dash_server(from) &&
	    equal(rx.appID, DASH_SERVER_APP_ID)) {
		dashio_conn_dash_server_init(&to, DASHIO_MQTT_MSG_ANNOUNCE);
		tx.imageSha256 = dashio_ota_running_sha256();
		if (tx.imageSha256 != NULL) {
			fields++;
		}
	}
	return send_json(dashio_send_ota_request, &to, ota_request_tx_descr, fields, &tx);
}

/*
 * ERR from the Dash server: it has no such file or chunk. Its code goes to the apps as it is, and
 * ends the update, unless it's about a patch.
 */
static dashio_data_error_code_t svr_err_handler(const char *code, const dashio_connection_t *from)
{
	int err;

	if (safe_parse_int(code, &err) != 0 || err <= DASHIO_DATA_FINISHED || err > 999) {
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	LOG_WRN("The Dash server's answer: ERR %d", err);
	if (err == DASHIO_DATA_NO_CHUNKS_ERROR && ota.svr_patch && svr_download_under_way()) {
		return fetch_whole_image(from); /* It no longer has the patch */
	}
	return (dashio_data_error_code_t)err;
}

/*
 * An OTA message failed: ERR to asker, whose REQUEST or UPDATE it was. NULL: it was an answer from
 * the Dash server, and the app that's waiting may be on any connection, so they all get the ERR, as
 * they do the progress. Also to the Dash server itself if the update is its.
 */
static void ota_failed(const dashio_connection_t *asker, dashio_data_error_code_t err,
		       bool from_server)
{
	if (asker != NULL) {
		(void)dashio_send_ota_error(asker, err);
	} else {
		(void)dashio_send_ota_error_all(err);
	}
	if (from_server) {
		dashio_connection_t server;

		dashio_conn_dash_server_init(&server, DASHIO_MQTT_MSG_ANNOUNCE);
		(void)dashio_send_ota_error(&server, err);
	}
	dashio_ota_end(-EIO);
}

void dashio_ota_message(const dashio_data_msg_t *data, const dashio_connection_t *from)
{
	const char *json_str = (data->json_str != NULL) ? data->json_str : ""; /* CANCEL has none */
	const dashio_connection_t *asker = from; /* NULL: an answer from the Dash server */
	bool from_server = false;                /* About an update from the Dash server */
	dashio_data_error_code_t err;

	/* json_obj_parse() writes into the text it parses */
	safe_string_copy(json_to_decode, sizeof(json_to_decode), json_str, strlen(json_str));

	switch (data->data_message_type) {
	case DASHIO_DATA_MSG_CANCEL:
		/* The app stopped the update: forget it; the next REQUEST starts again */
		LOG_INF("Firmware update cancelled");
		svr_wanted_version[0] = '\0';
		svr_wanted_size = 0;
		ota_reset(false);
		dashio_ota_end(-ECANCELED);
		return;
	case DASHIO_DATA_MSG_REQUEST:
		err = request_handler(from, &from_server);
		break;
	case DASHIO_DATA_MSG_UPDATE:
		err = update_handler(data->payload, data->payload_len, from);
		break;
	case DASHIO_DATA_MSG_SVR_INFO:
		asker = NULL;
		from_server = true;
		err = svr_info_handler(from);
		break;
	case DASHIO_DATA_MSG_SVR_UPD:
		asker = NULL;
		from_server = true;
		err = svr_upd_handler(data->payload, data->payload_len, from);
		break;
	case DASHIO_DATA_MSG_ERR:
		if (dashio_conn_is_dash_server(from)) {
			asker = NULL;
			from_server = true;
			err = svr_err_handler(json_str, from);
			break;
		}
		__fallthrough;
	default:
		err = DASHIO_DATA_MESSAGE_ERROR;
		break;
	}

	if (err == DASHIO_DATA_NOT_SUPPORTED) {
		/* An action this firmware doesn't have: an update under way goes on */
		dashio_data_not_supported(from, "OTA", data->data_message_type);
	} else if (err != DASHIO_DATA_CONTINUE && err != DASHIO_DATA_FINISHED) {
		ota_failed(asker, err, from_server);
	}
}

/*
 * The LTE connection went. A modem may drop it when a message is too large for it, and would do so
 * each time the chunk is asked for again: after LTE_LOSSES_TO_STEP_DOWN, ask for half as much. Not
 * over WiFi, where the size doesn't matter and smaller chunks only take longer.
 */
static void lte_lost(void)
{
	bool chunk_asked = ota.svr_chunk_asked;

	ota.svr_chunk_asked = false;
	if (!chunk_asked || !svr_download_under_way() || ota.svr_chunk_size <= SVR_CHUNK_MIN ||
	    ++ota.lte_losses < LTE_LOSSES_TO_STEP_DOWN) {
		return;
	}
	ota.lte_losses = 0;
	ota.svr_chunk_limit = MAX(ROUND_DOWN(ota.svr_chunk_size / 2, 4), SVR_CHUNK_MIN);
	LOG_WRN("LTE lost %d times waiting for %d bytes: asking for %d", LTE_LOSSES_TO_STEP_DOWN,
		ota.svr_chunk_size, ota.svr_chunk_limit);
}

/* Connected to the Dash server again: an update from it carries on at once */
static void ota_event(const struct dashio_app_event_msg *evt)
{
	if (evt->event == DASHIO_APP_EVT_LTE_DISCONNECTED) {
		lte_lost();
		return;
	}
	if ((evt->event == DASHIO_APP_EVT_MQTT_CONNECTED ||
	     evt->event == DASHIO_APP_EVT_LTE_CONNECTED) &&
	    svr_download_under_way()) {
		ota.svr_stall_ms = k_uptime_get();
		ota.svr_timeouts = 0;
		svr_download_ask_again();
	}
}
/* After the server's (0): ONLINE and WHO go first */
DASHIO_EVENT_HANDLER_DEFINE(ota, 5, ota_event);

/* ====================================== At boot ====================================== */

bool dashio_ota_pending(void)
{
	return !boot_is_img_confirmed();
}

/* Keep the running firmware: MCUboot no longer reverts it at the next restart */
int dashio_ota_confirm(void)
{
	if (!dashio_ota_pending()) {
		return 0;
	}

	int ret = boot_write_img_confirmed();

	if (ret != 0) {
		LOG_ERR("Can't confirm the firmware: %d", ret);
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

/*
 * Firmware booted for MCUboot's test, after an update, is confirmed now, after
 * CONFIG_DASHIO_OTA_CONFIRM_DELAY s up, or by the application (CONFIG_DASHIO_OTA_CONFIRM_BY_APP).
 */
void dashio_ota_init(void)
{
	if (!dashio_ota_pending()) {
		return;
	}
	LOG_WRN("Booted into new firmware, not yet confirmed");
	if (IS_ENABLED(CONFIG_DASHIO_OTA_CONFIRM_BY_APP)) {
		LOG_WRN("The application confirms it (dashio_ota_confirm())");
		return;
	}
#if CONFIG_DASHIO_OTA_CONFIRM_DELAY > 0
	/* Counted from boot, as MCUboot's test is */
	int64_t wait_ms = (int64_t)CONFIG_DASHIO_OTA_CONFIRM_DELAY * MSEC_PER_SEC - k_uptime_get();

	LOG_WRN("Confirmed after %d s up", CONFIG_DASHIO_OTA_CONFIRM_DELAY);
	dashio_work_schedule(&confirm_work, K_MSEC(MAX(wait_ms, 0)));
#else
	if (dashio_ota_confirm() != 0) {
		LOG_ERR("New firmware not confirmed: it's reverted at the next restart");
	}
#endif
}
