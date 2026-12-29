/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/logging/log.h>
#include <dashio_controls.h>
#include <dashio_internals.h>
#include <dashio_rx_msg_parser.h>
#if defined(CONFIG_DASHIO_CERT)
#include <dashio_cert.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
#include <dashio_installation.h>
#endif
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>

LOG_MODULE_REGISTER(dashio_rx_msg_parser, CONFIG_DASHIO_RX_MSG_PARSER_LOG_LEVEL);

/* Shared by the parsers: each holds one only while a message is part way through */
#define DASHIO_RX_MESSAGE_BUFFER_COUNT CONFIG_DASHIO_RX_BUF_COUNT

DASHIO_MEM_SLAB_DEFINE_STATIC(dashio_rx_message_slab, DASHIO_RX_MESSAGE_BUFFER_SIZE,
			      DASHIO_RX_MESSAGE_BUFFER_COUNT, 4);

/*
 * The fewest tokens a control's message has: the device ID, the control, then the fields it can't
 * do without. A WHO alone is just "WHO".
 */
static size_t min_tokens(dashio_controls_t type)
{
	switch (type) {
	case DASHIO_CONTROL_WHO:
		return 1;
	case DASHIO_CONTROL_CLOCK:        // [req_id] time
	case DASHIO_CONTROL_CONFIG:       // req_id [screen_width]
	case DASHIO_CONTROL_CONFIG64:     // req_id [screen_width]
	case DASHIO_CONTROL_DEVICE_NAME:  // name
	case DASHIO_CONTROL_BUTTON:       // control_id
	case DASHIO_CONTROL_MENU:         // control_id
	case DASHIO_CONTROL_BUTTON_GROUP: // control_id
		return 3;
	case DASHIO_CONTROL_SECURITY: // kind value
	case DASHIO_CONTROL_DASHIO:   // username password
	case DASHIO_CONTROL_KNOB:     // control_id value
	case DASHIO_CONTROL_SLIDER:   // control_id value
	case DASHIO_CONTROL_SELECTOR: // control_id value
	case DASHIO_CONTROL_TEXT:     // control_id text
	case DASHIO_CONTROL_COLOR:    // control_id text
	case DASHIO_CONTROL_DATA:     // data_type message_type [JSON [data]]
		return 4;
	case DASHIO_CONTROL_ENCRYPTED:  // counter gcm_tag cipher
	case DASHIO_CONTROL_LOG:        // control_id req_id time
	case DASHIO_CONTROL_TIME_GRAPH: // control_id req_id time
	case DASHIO_CONTROL_MAP:        // control_id req_id time
	case DASHIO_CONTROL_WIFI:       // country_code ssid password
		return 5;
	default:
		return 2;
	}
}

/* The control's ID and its hash, which handlers are found by */
static void set_control_id(dashio_rx_msg_t *rx_msg, const char *control_id)
{
	rx_msg->control_id = (char *)control_id; // Copied with the message's other strings
	rx_msg->control_id_hash = fnv1a_hash(control_id, strlen(control_id));
}

/* A DATA message: "<id>\tDATA\t<data_type>\t<message_type>[\t<JSON>[\t<data>]]" */
static int parse_data_msg(dashio_data_msg_t *data, char **t, size_t n)
{
	char *json = (n > 4) ? t[4] : NULL;
	const char *payload = (n > 5) ? t[5] : NULL;

	data->data_type = parse_dashio_control(t[2]);
	data->data_type_str = t[2];
	data->data_message_type = parse_dashio_control(t[3]);
	data->json_str = json;

	switch (data->data_type) {
#if defined(CONFIG_DASHIO_CERT)
	case DASHIO_DATA_TYPE_CRT:
		data->json_str = NULL; // Decoded here
		return dashio_crt_msg_decode(data, json, payload);
#endif
#if defined(CONFIG_DASHIO_INSTALLATION)
	case DASHIO_DATA_TYPE_INS:
		data->json_str = NULL; // Decoded here
		return dashio_ins_msg_decode(data, json);
#endif
#if defined(CONFIG_DASHIO_TASKS)
	case DASHIO_DATA_TYPE_TSK:
		if (data->data_message_type == DASHIO_DATA_MSG_UPDATE && payload != NULL) {
			dashio_data_payload_copy(data, payload, CONFIG_DASHIO_TASK_JSON_SIZE);
		}
		return 0;
#endif
	case DASHIO_DATA_TYPE_OTA:
		return (payload != NULL) ? dashio_data_payload_decode(data, payload) : 0;
	default:
		return 0;
	}
}

/*
 * Parse a message's tokens into dm->completed_msg. Its strings point at the tokens in
 * dm->message: no copies. 0, or -ENOTSUP for an unknown control, or -EBADMSG.
 */
static int parse_tokens_to_rx_msg(dashio_rx_message_t *dm)
{
	dashio_rx_msg_t *rx_msg = &dm->completed_msg;
	char **t = dm->msg_tokens;
	size_t n = dm->token_len;

	dashio_rx_msg_init(rx_msg);
	rx_msg->dashio_from_connection = dm->dashio_connection;
	rx_msg->remote = dm->remote;
	rx_msg->hops = dm->hops;
	rx_msg->encrypted = dm->encrypted;
	if (n == 0) {
		return -EBADMSG;
	}

	/* A WHO has one token, "WHO"; the control is otherwise the second token, after the ID */
	rx_msg->control_type = parse_dashio_control(t[(n == 1) ? 0 : 1]);
	if (rx_msg->control_type == DASHIO_CONTROL_INVALID) {
		return -ENOTSUP;
	}
	/* The Dash app asks for a factory reset with RST FRST */
	if (rx_msg->control_type == DASHIO_CONTROL_RESET && n >= 3 && strcmp(t[2], "FRST") == 0) {
		rx_msg->control_type = DASHIO_CONTROL_FACTORY_RESET;
	}
	if (n < min_tokens(rx_msg->control_type)) {
		return -EBADMSG;
	}
	if (rx_msg->control_type == DASHIO_CONTROL_WHO) {
		return 0; // Asks for the device's ID, so it may not have one
	}
	rx_msg->device_id_hash = fnv1a_hash(t[0], strlen(t[0]));

	switch (rx_msg->control_type) {
	case DASHIO_CONTROL_PROVISIONING:
		/*
		 * The app opening the provisioning menu. Its "control ID" is PROV, the parent of
		 * the controls in the menu. A setting from the menu adds setting + value [+
		 * value2], e.g. PROV GNSS ONE 30.
		 */
		set_control_id(rx_msg, "PROV");
		if (n >= 4) {
			rx_msg->control_data.prov.setting = t[2];
			rx_msg->control_data.prov.value = t[3];
			rx_msg->control_data.prov.value2 = (n >= 5) ? t[4] : NULL;
		}
		break;
	case DASHIO_CONTROL_BUS:
		/* [subcommand [arguments]]: the secure bus's handler reads them */
		if (n > 3 + DASHIO_BUS_MAX_ARGS) {
			return -EBADMSG;
		}
		if (n >= 3) {
			set_control_id(rx_msg, t[2]);
		}
		for (size_t i = 3; i < n; i++) {
			rx_msg->control_data.bus.args[rx_msg->control_data.bus.argc++] = t[i];
		}
		break;
	case DASHIO_CONTROL_TIMER:
		/* [subcommand [arguments]]: the clock's entries (dashio_tasks_clock.c) */
		if (n > 3 + DASHIO_TMR_MAX_ARGS) {
			return -EBADMSG;
		}
		if (n >= 3) {
			set_control_id(rx_msg, t[2]);
		}
		for (size_t i = 3; i < n; i++) {
			rx_msg->control_data.tmr.args[rx_msg->control_data.tmr.argc++] = t[i];
		}
		break;
	case DASHIO_CONTROL_STORE_AND_FORWARD:
		/* END [+ count], from the Dash server after the held commands */
		if (n >= 3) {
			set_control_id(rx_msg, t[2]);
		}
		break;
	case DASHIO_CONTROL_CONNECT:
		/* [nonce + public_key]: the BLE security handshake */
		if (n >= 4) {
			rx_msg->control_data.sec_connect.nonce = t[2];
			rx_msg->control_data.sec_connect.public_key = t[3];
		}
		break;
	case DASHIO_CONTROL_SECURITY: // SEC TAG <tag>, SEC KEY <key>
		rx_msg->control_data.sec.kind = t[2];
		rx_msg->control_data.sec.value = t[3];
		break;
	case DASHIO_CONTROL_ENCRYPTED:
		rx_msg->control_data.enc.counter = t[2];
		rx_msg->control_data.enc.gcm_tag = t[3];
		rx_msg->control_data.enc.cipher = t[4];
		break;
	case DASHIO_CONTROL_LOG:
	case DASHIO_CONTROL_TIME_GRAPH:
	case DASHIO_CONTROL_MAP:
		set_control_id(rx_msg, t[2]);
		rx_msg->control_data.dsm_request.req_id = t[3];
		rx_msg->control_data.dsm_request.from_time = parse_iso8601_utc(t[4]);
		break;
	case DASHIO_CONTROL_CLOCK:
		/* req_id + time from the app, or the epoch seconds alone from the Dash server */
		if (n >= 4) {
			rx_msg->control_data.dsm_request.req_id = t[2];
		}
		if (safe_parse_time(t[(n >= 4) ? 3 : 2],
				    &rx_msg->control_data.dsm_request.from_time) < 0) {
			return -EBADMSG;
		}
		break;
	case DASHIO_CONTROL_CONFIG:
	case DASHIO_CONTROL_CONFIG64:
		rx_msg->control_data.cfg_request.req_id = t[2];
		if (n >= 4) {
			(void)safe_parse_uint8(t[3],
					       &rx_msg->control_data.cfg_request.screen_width);
		}
		break;
	case DASHIO_CONTROL_DASHIO:
		rx_msg->control_data.credentials.credential = t[2];
		rx_msg->control_data.credentials.password = t[3];
		rx_msg->control_data.credentials.country_code = NULL;
		break;
	case DASHIO_CONTROL_WIFI:
		rx_msg->control_data.credentials.country_code = t[2];
		rx_msg->control_data.credentials.credential = t[3];
		rx_msg->control_data.credentials.password = t[4];
		break;
	case DASHIO_CONTROL_BUTTON:
		/* A press from the app; ON or OFF from another device's task */
		set_control_id(rx_msg, t[2]);
		if (n >= 4) {
			if (strcmp(t[3], "ON") != 0 && strcmp(t[3], "OFF") != 0) {
				return -EBADMSG;
			}
			rx_msg->control_data.text = t[3];
		}
		break;
	case DASHIO_CONTROL_MENU:
	case DASHIO_CONTROL_BUTTON_GROUP:
		set_control_id(rx_msg, t[2]);
		break;
	case DASHIO_CONTROL_KNOB:
	case DASHIO_CONTROL_SLIDER:
		set_control_id(rx_msg, t[2]);
		if (safe_parse_float(t[3], &rx_msg->control_data.rx_float_value) < 0) {
			return -EBADMSG;
		}
		break;
	case DASHIO_CONTROL_SELECTOR:
		set_control_id(rx_msg, t[2]);
		if (safe_parse_int(t[3], &rx_msg->control_data.rx_int_value) < 0) {
			return -EBADMSG;
		}
		break;
	case DASHIO_CONTROL_TEXT:
	case DASHIO_CONTROL_COLOR:
		set_control_id(rx_msg, t[2]);
		rx_msg->control_data.text = t[3];
		break;
	case DASHIO_CONTROL_DEVICE_NAME:
		rx_msg->control_data.text = t[2];
		break;
	case DASHIO_CONTROL_DATA:
		rx_msg->control_id_hash = 0;
		return parse_data_msg(&rx_msg->control_data.dashio_data, t, n);
	default:
		break; // The control alone, e.g. STATUS
	}
	return 0;
}

void dashio_rx_message_init(dashio_rx_message_t *dm)
{
	memset(dm, 0, sizeof(*dm));
}

void dashio_rx_message_reset(dashio_rx_message_t *dm)
{
	/* Clear what the message held: it may be secret (a password, a join code) */
	if (dm->message != NULL) {
		memset(dm->message, 0, dm->message_length);
	}
	dm->message_length = 0;
	dm->token_len = 0;
	dm->last_token_start = 0;
	dm->discarding = false;
}

void dashio_rx_message_free(dashio_rx_message_t *dm)
{
	dashio_rx_message_reset(dm);
	if (dm->message != NULL) {
		k_mem_slab_free(&dashio_rx_message_slab, dm->message);
		dm->message = NULL;
	}
}

/* Drop the message being received, up to its '\n', at ch */
static void discard_message(dashio_rx_message_t *dm, char ch, int err)
{
	LOG_WRN("Received message dropped: %d", err);
	dashio_rx_message_reset(dm);
	dm->discarding = (ch != '\n');
}

/* End the token being received, at the '\t' or '\n' just stored at the end of the buffer */
static int end_token(dashio_rx_message_t *dm)
{
	if (dm->token_len >= DASHIO_RX_MAX_TOKENS) {
		return -EBADMSG; // More tokens than any DashIO message has
	}
	dm->message[dm->message_length - 1] = '\0';
	dm->msg_tokens[dm->token_len++] = dm->message + dm->last_token_start;
	dm->last_token_start = dm->message_length;
	return 0;
}

/* A message has ended: parse it and hand it to the DCM. Returns 1 if it was handed on. */
static int end_message(dashio_rx_message_t *dm)
{
	int err;

	if (dm->message_length == 1) {
		return 0; // A blank line
	}
	err = end_token(dm);
	if (err == 0) {
		err = parse_tokens_to_rx_msg(dm);
	}
	if (err == 0) {
		/* Taking the message, the DCM or deliver() takes what it owns */
		err = (dm->deliver != NULL) ? dm->deliver(&dm->completed_msg)
					    : send_rx_msg_to_dcm(&dm->completed_msg);
		if (err != 0) {
			dashio_rx_msg_release(&dm->completed_msg);
		}
	}
	if (err == -ENOTSUP) {
		/* The control's name is never secret, even in a decrypted message */
		LOG_WRN("Received message for unknown control %s dropped",
			dm->msg_tokens[(dm->token_len == 1) ? 0 : 1]);
		return 0;
	}
	if (err < 0) {
		LOG_WRN("Received message dropped: %d", err);
		return 0;
	}
	return 1;
}

int dashio_rx_feed(dashio_rx_message_t *dm, const char *data, size_t len)
{
	int handed_on = 0;

	for (size_t i = 0; i < len; i++) {
		char ch = data[i];

		if (dm->discarding) {
			if (ch == '\n') {
				dashio_rx_message_reset(dm);
			}
			continue;
		}
		if (dm->message_length == 0 && ch == '\t') {
			continue; // A message starts with a tab: tokens are between tabs
		}
		if (dm->message == NULL &&
		    k_mem_slab_alloc(&dashio_rx_message_slab, (void **)&dm->message, K_NO_WAIT) !=
			    0) {
			LOG_ERR("No rx buffer");
			discard_message(dm, ch, -ENOMEM);
			continue;
		}
		if (dm->message_length >= DASHIO_RX_MESSAGE_BUFFER_SIZE) {
			discard_message(dm, ch, -EMSGSIZE);
			continue;
		}
		dm->message[dm->message_length++] = ch;

		if (ch == '\t') {
			if (end_token(dm) < 0) {
				discard_message(dm, ch, -EBADMSG);
			}
		} else if (ch == '\n') {
			if (dm->message_length >= 2 &&
			    dm->message[dm->message_length - 2] == '\r') {
				dm->message[--dm->message_length - 1] = '\n';
				/* Where the '\n' was: past the length that reset() clears */
				dm->message[dm->message_length] = '\0';
			}
			handed_on += end_message(dm);
			dashio_rx_message_reset(dm);
		}
	}
	if (dm->message_length == 0 && dm->message != NULL) {
		/* Between messages: give the buffer back for other connections */
		k_mem_slab_free(&dashio_rx_message_slab, dm->message);
		dm->message = NULL;
	}
	return handed_on;
}

int dashio_rx_feed_remote(dashio_rx_message_t *dm, const char *data, size_t len, uint8_t hops)
{
	int handed_on;

	/* A message ending in this feed is another device's */
	dm->remote = true;
	dm->hops = hops;
	handed_on = dashio_rx_feed(dm, data, len);
	dm->remote = false;
	dm->hops = 0;
	return handed_on;
}
