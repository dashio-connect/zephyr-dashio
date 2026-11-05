/*
 * dashio_crt_msg.c
 *
 * CRT messages (CONFIG_DASHIO_CERT), in the Data Updater layout:
 * \t<id>\tDATA\tCRT\t<type>\t<JSON>\t<certificate or request, base64 DER>\n
 * - With the app, over any connection: REQUEST (action INFO or CSR) and UPDATE, answered with
 *   REQUEST, STATUS SUCCESS or ERR <code>. Over BLE with security on, only an authenticated link
 *   gets this far (dashio_ble_sec_handle()); they go as plain text, being public and too long for
 *   ENC.
 * - With the Dash server: SVR_CSR and SVR_STATUS on the announce topic, SVR_CRT or ERR back on the
 *   control topic.
 * Everything here runs on the DCM queue, which owns the buffers.
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdlib.h>
#include <string.h>

#include <zephyr/data/json.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/base64.h>

#include <dashio_cert.h>
#include <dashio_internals.h>

LOG_MODULE_DECLARE(dashio_cert, CONFIG_DASHIO_CERT_LOG_LEVEL);

/* A P-256 request is about 240 bytes */
#define CSR_MAX_LEN 512

static const char *const state_names[] = {
	[DASHIO_CERT_STATE_PASSWORD] = "PASSWORD",
	[DASHIO_CERT_STATE_PENDING] = "PENDING",
	[DASHIO_CERT_STATE_CERT] = "CERT",
};

static uint8_t csr_der[CSR_MAX_LEN];
static char DASHIO_PSRAM_BSS message[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];
BUILD_ASSERT(CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH >= DASHIO_BASE64_LEN(CSR_MAX_LEN) + 160,
	     "CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH: too short for a certificate request");

/* Payload 2's JSON, from the app or the server */
struct crt_json {
	const char *action;
	const char *keyType;
	bool newKey;
	const char *caCert;
};

static const struct json_obj_descr crt_json_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct crt_json, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct crt_json, keyType, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct crt_json, newKey, JSON_TOK_TRUE),
	JSON_OBJ_DESCR_PRIM(struct crt_json, caCert, JSON_TOK_STRING),
};

int dashio_crt_msg_decode(dashio_data_msg_t *data, char *json, const char *base64)
{
	struct dashio_crt_msg *crt;
	int err = dashio_data_payload_alloc(data);

	if (err != 0) {
		return err;
	}
	crt = (struct dashio_crt_msg *)data->payload;
	memset(crt, 0, offsetof(struct dashio_crt_msg, crt));
	data->payload_len = sizeof(*crt);

	if (data->data_message_type == DASHIO_DATA_MSG_ERR) {
		crt->error = json != NULL ? strtoul(json, NULL, 10) : 0; // A number, not JSON
		return 0;
	}
	if (json != NULL && json[0] == '{') {
		struct crt_json fields = {0};

		if (json_obj_parse(json, strlen(json), crt_json_descr, ARRAY_SIZE(crt_json_descr),
				   &fields) < 0) {
			crt->error = DASHIO_CRT_INVALID;
			return 0;
		}
		if (fields.action != NULL) {
			snprintk(crt->action, sizeof(crt->action), "%s", fields.action);
		}
		if (fields.keyType != NULL) {
			snprintk(crt->key_type, sizeof(crt->key_type), "%s", fields.keyType);
		}
		crt->new_key = fields.newKey;
		if (fields.caCert != NULL &&
		    base64_decode(crt->ca, sizeof(crt->ca), &crt->ca_len,
				  (const uint8_t *)fields.caCert, strlen(fields.caCert)) != 0) {
			crt->ca_len = 0;
			crt->error = DASHIO_CRT_INVALID; // Not base64, or longer than DASHIO_CERT_MAX_SIZE
		}
	}
	if (base64 != NULL && base64[0] != '\0' &&
	    base64_decode(crt->crt, sizeof(crt->crt), &crt->crt_len, (const uint8_t *)base64,
			  strlen(base64)) != 0) {
		crt->crt_len = 0;
		crt->error = DASHIO_CRT_INVALID;
	}
	return 0;
}

/* The certificate status: REQUEST INFO's reply and SVR_STATUS. Returns its length, or -ENOMEM */
static int status_json(char *out, int size, bool with_action)
{
	struct dashio_cert_info info;
	int len;

	dashio_cert_get_info(&info);
	len = snprintk(out, size, "{%s\"state\":\"%s\",\"keyTypes\":[\"" DASHIO_CERT_KEY_TYPE "\"]",
		       with_action ? "\"action\":\"INFO\"," : "", state_names[info.state]);
	if (info.has_key && len < size) {
		len += snprintk(out + len, size - len, ",\"keyType\":\"" DASHIO_CERT_KEY_TYPE "\"");
	}
	if (info.has_cert && len < size) {
		len += snprintk(out + len, size - len, ",\"serial\":\"%s\",\"notAfter\":%lld",
				info.serial, (long long)info.not_after);
	}
	if (len < size) {
		len += snprintk(out + len, size - len, ",\"lastError\":%u}", info.last_error);
	}
	return len < size ? len : -ENOMEM;
}

/* "\t<id>\tDATA\tCRT\t<type>\t<payload 2>[\t<payload 3>]\n" in message */
static int format(const char *type, const char *payload2, const char *payload3)
{
	int len = snprintk(message, sizeof(message), "\t%s\tDATA\tCRT\t%s\t%s%s%s\n",
			   dashio_device.device_id, type, payload2, payload3 ? "\t" : "",
			   payload3 ? payload3 : "");

	return len < (int)sizeof(message) ? len : -ENOMEM;
}

static void reply(const dashio_connection_t *to, const char *type, const char *payload2,
		  const char *payload3)
{
	int len = format(type, payload2, payload3);

	if (len > 0) {
		(void)dashio_send_message(message, len, to);
	}
}

static void reply_err(const dashio_connection_t *to, uint16_t code)
{
	char number[8];

	snprintk(number, sizeof(number), "%u", code);
	reply(to, "ERR", number, NULL);
}

/*
 * A message carrying the device's request (base64) after @json, in message. Returns its length,
 * or a negative CRT error.
 */
static int format_request(const char *type, const char *json, bool new_key)
{
	static char b64[DASHIO_BASE64_LEN(CSR_MAX_LEN) + 1];
	size_t b64_len;
	int len = dashio_cert_make_request(new_key, csr_der, sizeof(csr_der));

	if (len < 0) {
		return len;
	}
	if (base64_encode(b64, sizeof(b64), &b64_len, csr_der, len) != 0) {
		return -DASHIO_CRT_CSR_ERR;
	}
	len = format(type, json, b64);
	return len > 0 ? len : -DASHIO_CRT_CSR_ERR;
}

/* REQUEST CSR from the app: reply with a request for the key, made first if need be */
static void request_csr(const dashio_connection_t *from, const struct dashio_crt_msg *crt)
{
	int len;

	if (crt->key_type[0] != '\0' && strcmp(crt->key_type, DASHIO_CERT_KEY_TYPE) != 0) {
		LOG_WRN("Key type %s not supported", crt->key_type);
		reply_err(from, DASHIO_CRT_NOT_SUPPORTED);
		return;
	}
	len = format_request("REQUEST", "{\"action\":\"CSR\",\"keyType\":\"" DASHIO_CERT_KEY_TYPE "\"}",
			     crt->new_key);
	if (len < 0) {
		dashio_cert_set_last_error(-len);
		reply_err(from, -len);
		return;
	}
	(void)dashio_send_message(message, len, from);
}

static void request_info(const dashio_connection_t *from)
{
	char json[192];

	if (status_json(json, sizeof(json), true) > 0) {
		reply(from, "REQUEST", json, NULL);
	}
}

/* UPDATE from the app, or SVR_CRT from the server: check and keep the certificate */
static void install(const dashio_connection_t *from, const struct dashio_crt_msg *crt,
		    bool from_server)
{
	struct dashio_cert_info info;
	int err;

	if (crt->error != 0) {
		err = -crt->error;
	} else if (crt->crt_len == 0) {
		err = -DASHIO_CRT_INVALID;
	} else {
		err = dashio_cert_install(crt->crt, crt->crt_len, crt->ca_len > 0 ? crt->ca : NULL,
					  crt->ca_len);
	}
	if (err != 0) {
		LOG_WRN("Certificate from %s not installed: %d", from_server ? "the server" : "the app",
			-err);
		dashio_cert_set_last_error(-err);
		if (!from_server) {
			reply_err(from, -err);
		}
		return;
	}
	if (!from_server) {
		reply(from, "STATUS", "SUCCESS", NULL);
	}
	dashio_cert_get_info(&info);
	dashio_app_event(DASHIO_APP_EVT_CERT_INSTALLED, from, info.state);
}

void dashio_crt_message(dashio_rx_msg_t *msg)
{
	const struct dashio_crt_msg *crt =
		(const struct dashio_crt_msg *)msg->control_data.dashio_data.payload;
	const dashio_connection_t *from = &msg->dashio_from_connection;
	bool from_server = dashio_conn_is_dash_server(from);

	if (crt == NULL) {
		return;
	}
	switch (msg->control_data.dashio_data.data_message_type) {
	case DASHIO_DATA_MSG_REQUEST:
		if (strcmp(crt->action, "INFO") == 0) {
			request_info(from);
		} else if (strcmp(crt->action, "CSR") == 0) {
			request_csr(from, crt);
		} else {
			LOG_WRN("CRT REQUEST action %s unknown", crt->action);
		}
		break;
	case DASHIO_DATA_MSG_UPDATE:
		install(from, crt, false);
		break;
	case DASHIO_DATA_MSG_SVR_CRT:
		if (from_server) {
			install(from, crt, true);
		}
		break;
	case DASHIO_DATA_MSG_ERR:
		if (from_server) {
			LOG_WRN("The server refused the certificate request: %u", crt->error);
			dashio_cert_set_last_error(crt->error);
			dashio_app_event(DASHIO_APP_EVT_CERT_REFUSED, from, crt->error);
		}
		break;
	default:
		LOG_WRN("CRT message type %d not handled",
			msg->control_data.dashio_data.data_message_type);
		break;
	}
}

int dashio_cert_send_server_request(bool renew)
{
	const char *json = renew ? "{\"keyType\":\"" DASHIO_CERT_KEY_TYPE "\",\"renew\":true}"
				 : "{\"keyType\":\"" DASHIO_CERT_KEY_TYPE "\",\"renew\":false}";
	struct dashio_cert_info info;
	int len;

	/* A first certificate after one was given up for a new login: a new key, as the old
	 * certificate may have been revoked for it */
	dashio_cert_get_info(&info);
	len = format_request("SVR_CSR", json, !renew && info.has_cert);

	if (len < 0) {
		dashio_cert_set_last_error(-len);
		return -EIO;
	}
	LOG_INF("Asking the server for a certificate%s", renew ? " (renewal)" : "");
	return dashio_send_announce(message);
}

int dashio_cert_send_server_status(void)
{
	char json[192];
	int len = status_json(json, sizeof(json), false);

	if (len < 0 || format("SVR_STATUS", json, NULL) < 0) {
		return -ENOMEM;
	}
	return dashio_send_announce(message);
}
