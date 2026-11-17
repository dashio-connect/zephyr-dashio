/*
 * dashio_ins_msg.c
 *
 * INS messages (CONFIG_DASHIO_INSTALLATION), in the Data Updater layout:
 * \t<id>\tDATA\tINS\t<type>\t<JSON>\n
 * - With the app: REQUEST (action INFO), answered on any connection; UPDATE, only from the app
 *   (BLE, TCP, serial), never through the Dash server, answered with STATUS SUCCESS or ERR <code>.
 *   Over BLE with security on, only an authenticated link gets this far; they go as plain text.
 * - With the Dash server: SVR_ROLE (and ERR 423) on the announce topic; SVR_ROLE's answer and
 *   SVR_MOVE on the control topic.
 * Everything here runs on the DCM queue.
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdlib.h>
#include <string.h>

#include <zephyr/data/json.h>
#include <zephyr/logging/log.h>

#include <dashio_installation.h>
#include <dashio_internals.h>

LOG_MODULE_DECLARE(dashio_installation, CONFIG_DASHIO_INSTALLATION_LOG_LEVEL);

/* Payload 2's JSON, from the app or the server. metadata is taken out whole beforehand. */
struct ins_json {
	const char *action;
	const char *prefix;
	const char *role;
	const char *status;
	struct json_obj_token lat;
	struct json_obj_token lon;
};

static const struct json_obj_descr ins_json_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct ins_json, action, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ins_json, prefix, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ins_json, role, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ins_json, status, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct ins_json, lat, JSON_TOK_FLOAT),
	JSON_OBJ_DESCR_PRIM(struct ins_json, lon, JSON_TOK_FLOAT),
};
enum {
	F_ACTION,
	F_PREFIX,
	F_ROLE,
	F_STATUS,
	F_LAT,
	F_LON
};

/* After the string that starts at @p (its opening quote), or NULL if it doesn't end */
static const char *skip_string(const char *p)
{
	for (p++; *p != '\0'; p++) {
		if (*p == '\\' && p[1] != '\0') {
			p++;
		} else if (*p == '"') {
			return p + 1;
		}
	}
	return NULL;
}

static const char *skip_space(const char *p)
{
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
		p++;
	}
	return p;
}

/*
 * The text of the top-level member @key's value, which must be an object. Zephyr's JSON parser
 * can't keep one whole. Returns 0, -ENOENT if there's no such member, or -EINVAL.
 */
static int raw_object_member(const char *json, const char *key, const char **out, size_t *out_len)
{
	size_t key_len = strlen(key);
	const char *p = json;
	int depth = 0;

	while (*p != '\0') {
		if (*p == '"') {
			const char *start = p + 1;
			const char *end = skip_string(p);

			if (end == NULL) {
				return -EINVAL;
			}
			p = skip_space(end);
			if (depth != 1 || *p != ':' || (size_t)(end - 1 - start) != key_len ||
			    strncmp(start, key, key_len) != 0) {
				continue;
			}
			p = skip_space(p + 1);
			if (*p != '{') {
				return -EINVAL;
			}
			start = p;
			for (int d = 0; *p != '\0';) {
				if (*p == '"') {
					p = skip_string(p);
					if (p == NULL) {
						return -EINVAL;
					}
					continue;
				}
				d += (*p == '{') - (*p == '}');
				p++;
				if (d == 0) {
					*out = start;
					*out_len = p - start;
					return 0;
				}
			}
			return -EINVAL;
		}
		depth += (*p == '{' || *p == '[') - (*p == '}' || *p == ']');
		p++;
	}
	return -ENOENT;
}

/* Copy @src into @dst, or return false if it doesn't fit */
static bool copy_str(char *dst, size_t size, const char *src)
{
	if (src == NULL) {
		dst[0] = '\0';
		return true;
	}
	if (strlen(src) >= size) {
		return false;
	}
	strcpy(dst, src);
	return true;
}

static bool parse_coordinate(const struct json_obj_token *tok, double *value)
{
	char number[24];
	char *end;

	if (tok->length == 0 || tok->length >= sizeof(number)) {
		return false;
	}
	memcpy(number, tok->start, tok->length);
	number[tok->length] = '\0';
	*value = strtod(number, &end);
	return *end == '\0';
}

int dashio_ins_msg_decode(dashio_data_msg_t *data, char *json)
{
	struct dashio_ins_msg *ins;
	struct ins_json fields = {0};
	const char *metadata;
	size_t metadata_len;
	int64_t decoded;
	int err = dashio_data_payload_alloc(data);

	if (err != 0) {
		return err;
	}
	ins = (struct dashio_ins_msg *)data->payload;
	memset(ins, 0, sizeof(*ins));
	data->payload_len = sizeof(*ins);

	if (data->data_message_type == DASHIO_DATA_MSG_ERR) {
		ins->error = json != NULL ? strtoul(json, NULL, 10) : 0; // A number, not JSON
		return 0;
	}
	if (json == NULL || json[0] != '{') {
		ins->error = DASHIO_INS_BAD_VALUE;
		return 0;
	}
	/* Before json_obj_parse(), which writes into the JSON */
	err = raw_object_member(json, "metadata", &metadata, &metadata_len);
	if (err == 0) {
		if (metadata_len >= sizeof(ins->metadata)) {
			ins->error = DASHIO_INS_BAD_VALUE;
			return 0;
		}
		memcpy(ins->metadata, metadata, metadata_len);
		ins->metadata[metadata_len] = '\0';
	} else if (err != -ENOENT) {
		ins->error = DASHIO_INS_BAD_VALUE;
		return 0;
	}
	decoded = json_obj_parse(json, strlen(json), ins_json_descr, ARRAY_SIZE(ins_json_descr),
				 &fields);
	if (decoded < 0 || !copy_str(ins->action, sizeof(ins->action), fields.action) ||
	    !copy_str(ins->prefix, sizeof(ins->prefix), fields.prefix) ||
	    !copy_str(ins->role, sizeof(ins->role), fields.role) ||
	    !copy_str(ins->status, sizeof(ins->status), fields.status)) {
		ins->error = DASHIO_INS_BAD_VALUE;
		return 0;
	}
	ins->has_lat = decoded & BIT(F_LAT);
	ins->has_lon = decoded & BIT(F_LON);
	if ((ins->has_lat && !parse_coordinate(&fields.lat, &ins->lat)) ||
	    (ins->has_lon && !parse_coordinate(&fields.lon, &ins->lon))) {
		ins->error = DASHIO_INS_BAD_VALUE;
	}
	return 0;
}

static char DASHIO_PSRAM_BSS message[512];

/* "\t<id>\tDATA\tINS\t<type>\t<payload 2>\n" in message */
static int format(const char *type, const char *payload2)
{
	int len = snprintk(message, sizeof(message), "\t%s\tDATA\tINS\t%s\t%s\n",
			   dashio_device.device_id, type, payload2);

	return len < (int)sizeof(message) ? len : -ENOMEM;
}

static void reply(const dashio_connection_t *to, const char *type, const char *payload2)
{
	int len = format(type, payload2);

	if (len > 0) {
		(void)dashio_send_message(message, len, to);
	}
}

static void reply_err(const dashio_connection_t *to, uint16_t code)
{
	char number[8];

	snprintk(number, sizeof(number), "%u", code);
	reply(to, "ERR", number);
}

static void request_info(const dashio_connection_t *from)
{
	char json[256];

	if (dashio_ins_info_json(json, sizeof(json)) > 0) {
		reply(from, "REQUEST", json);
	}
}

/* UPDATE from the app, or SVR_MOVE from the server */
static void set_installation(const dashio_connection_t *from, const struct dashio_ins_msg *ins,
			     enum dashio_ins_change change)
{
	int err = dashio_ins_check(ins, change);

	if (err == 0) {
		err = dashio_ins_set(ins, change);
	}
	if (change == DASHIO_INS_SET_BY_MOVE) {
		if (err != 0 && err != -EALREADY) {
			LOG_WRN("Move to %s not made: %d", ins->prefix,
				-err); // The server sends it again
		}
	} else if (err != 0) {
		LOG_WRN("Installation from the app not set: %d", -err);
		reply_err(from, -err);
	} else {
		reply(from, "STATUS", "SUCCESS");
	}
	if (err == 0) {
		dashio_app_event(DASHIO_APP_EVT_INSTALLATION_SET, from, change);
	}
}

void dashio_ins_message(dashio_rx_msg_t *msg)
{
	const struct dashio_ins_msg *ins =
		(const struct dashio_ins_msg *)msg->control_data.dashio_data.payload;
	const dashio_connection_t *from = &msg->dashio_from_connection;
	bool from_server = dashio_conn_is_dash_server(from);

	if (ins == NULL) {
		return;
	}
	switch (msg->control_data.dashio_data.data_message_type) {
	case DASHIO_DATA_MSG_REQUEST:
		if (strcmp(ins->action, "INFO") == 0) {
			request_info(from);
		} else {
			LOG_WRN("INS REQUEST action %s unknown", ins->action);
		}
		break;
	case DASHIO_DATA_MSG_UPDATE:
		if (from_server) {
			LOG_WRN("INS UPDATE through the Dash server ignored: only on site");
		} else {
			set_installation(from, ins, DASHIO_INS_SET_BY_APP);
		}
		break;
	case DASHIO_DATA_MSG_SVR_ROLE:
		if (from_server) {
			dashio_ins_role_answer(ins);
		}
		break;
	case DASHIO_DATA_MSG_SVR_MOVE:
		if (from_server) {
			set_installation(from, ins, DASHIO_INS_SET_BY_MOVE);
		}
		break;
	default:
		LOG_WRN("INS message type %d not handled",
			msg->control_data.dashio_data.data_message_type);
		break;
	}
}

int dashio_ins_send_role(const char *role)
{
	char json[DASHIO_INS_ROLE_LEN + 16];

	snprintk(json, sizeof(json), "{\"role\":\"%s\"}", role);
	if (format("SVR_ROLE", json) < 0) {
		return -ENOMEM;
	}
	LOG_INF("Reporting role %s", role);
	return dashio_send_announce(message);
}

int dashio_ins_send_move_failed(void)
{
	char number[8];

	snprintk(number, sizeof(number), "%u", DASHIO_INS_MOVE_FAILED);
	if (format("ERR", number) < 0) {
		return -ENOMEM;
	}
	return dashio_send_announce(message);
}
