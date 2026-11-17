/*
 * dashio_installation.h
 *
 * Installations (CONFIG_DASHIO_INSTALLATION): a device on certificates can fill a role in an
 * installation, an account of its own named inst-<12 hex>. Its topics then go under that account
 * instead of its owner's username, and it reports its role to the Dash server each time it
 * connects. See dash_docs Installations/DashIO_Installations.md and docs/installations.md.
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <dashio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* "inst-" and 12 lowercase hex digits, and the NUL */
#define DASHIO_INS_PREFIX_LEN   18
/* 1 to 32 letters, digits, '-', '_' or '.', and the NUL */
#define DASHIO_INS_ROLE_LEN     33
/* A JSON object of at most 512 characters, and the NUL */
#define DASHIO_INS_METADATA_LEN 513

/* The Dash server's last answer to the role report (SVR_ROLE), in
 * DASHIO_APP_EVT_INSTALLATION_STATUS */
enum dashio_ins_status {
	DASHIO_INS_STATUS_NONE,             // No answer yet
	DASHIO_INS_STATUS_ASSIGNED,         // The device fills its role
	DASHIO_INS_STATUS_TAKEN,            // Another device fills it: unassigned
	DASHIO_INS_STATUS_NO_ROLE,          // The installation has no such role: unassigned
	DASHIO_INS_STATUS_NOT_INSTALLATION, // The prefix isn't an installation account
	DASHIO_INS_STATUS_MOVE_FAILED,      // The broker refused a new prefix: back on the old one
};

/* How the installation changed, in DASHIO_APP_EVT_INSTALLATION_SET */
enum dashio_ins_change {
	DASHIO_INS_SET_BY_APP,  // Written on site by the Dash app (INS UPDATE)
	DASHIO_INS_SET_BY_MOVE, // Moved by the Dash server (SVR_MOVE)
	DASHIO_INS_SET_BACK,    // The broker refused the new prefix: back on the previous one
	DASHIO_INS_SET_CLEARED, // Left, with a new Dash login from the app
};

/* The INS error codes, sent in ERR messages */
enum dashio_ins_err {
	DASHIO_INS_NO_CERT = 420,      // Not in the certificate state CERT
	DASHIO_INS_BAD_VALUE = 421,    // A prefix, role, coordinate or metadata value isn't valid
	DASHIO_INS_STORE_FAILED = 422, // Couldn't store the values
	DASHIO_INS_MOVE_FAILED = 423,  // The broker refused the new prefix's control topic
};

struct dashio_installation {
	char prefix[DASHIO_INS_PREFIX_LEN]; // The installation account, "" for none
	char role[DASHIO_INS_ROLE_LEN];     // "" for none
	bool has_location;                  // lat and lon were given
	double lat;                         // Decimal degrees, WGS 84
	double lon;
	enum dashio_ins_status status;
	bool moving;                             // A move (or an UPDATE) not yet confirmed
	char moving_from[DASHIO_INS_PREFIX_LEN]; // While moving: the previous prefix, "" for the
						 // owner's
};

/**
 * dashio_installation_get() - The device's installation.
 * @ins: filled in; prefix and role are "" when the device isn't in one
 *
 * Return: true if the device is in an installation.
 */
bool dashio_installation_get(struct dashio_installation *ins);

/**
 * dashio_installation_metadata() - The metadata the Dash app gave with the installation.
 * @buf: where to write it, a JSON object and its NUL
 * @size: its size, DASHIO_INS_METADATA_LEN for any
 *
 * Return: its length, 0 for none, or -ENOMEM if @buf is too short.
 */
int dashio_installation_metadata(char *buf, size_t size);

/* What the library calls */

/* Load the stored installation, at dashio_init() */
void dashio_installation_init(void);

/**
 * dashio_installation_topic_prefix() - The prefix a certificate session's topics go under.
 * @out: where to copy it
 * @size: its size, DASHIO_INS_PREFIX_LEN
 *
 * Return: 0, or -ENOENT outside an installation: the owner's username, as before.
 */
int dashio_installation_topic_prefix(char *out, size_t size);

/**
 * dashio_installation_topic_refused() - The broker refused the control topic under the prefix.
 *
 * From the Dash server connection's thread. During a move the device goes back to its previous
 * prefix and reconnects at once; otherwise it stays, and the connection backs off (to an hour).
 *
 * Return: true if it goes back, so the connection can try again soon.
 */
bool dashio_installation_topic_refused(void);

/*
 * A message from the Dash server, on the DCM: the control topic under the prefix works. Some modems
 * can't report a refused subscription (the SIM7672's +CMQTTSUB gives only an operation error), so
 * during a move, nothing from the server within DASHIO_INS_MOVE_SILENCE_S of connecting counts as a
 * refusal. The server answers the device's CLK request at once on every connection.
 */
#define DASHIO_INS_MOVE_SILENCE_S 60
void dashio_installation_server_heard(void);

/* A new Dash login from the app: the owner has taken the device back */
void dashio_installation_clear(void);

/*
 * INS messages (\t<id>\tDATA\tINS\t<type>\t<JSON>\n), in dashio_ins_msg.c. The parser decodes one
 * into this, in the message's payload block: the metadata doesn't fit a received message's
 * strings.
 */
struct dashio_ins_msg {
	uint16_t error; // DASHIO_INS_BAD_VALUE if the JSON didn't decode or fit
	char action[8]; // REQUEST's action: INFO
	char prefix[DASHIO_INS_PREFIX_LEN];
	char role[DASHIO_INS_ROLE_LEN];
	char status[20]; // SVR_ROLE's answer
	bool has_lat;
	bool has_lon;
	double lat;
	double lon;
	char metadata[DASHIO_INS_METADATA_LEN]; // "" for none
};

/**
 * dashio_ins_msg_decode() - Decode an INS message's JSON into a payload block.
 * @data: the DATA message, whose data_message_type is set
 * @json: its JSON (decoded in place), or NULL
 *
 * Return: 0, or -ENOMEM if the block is in use (the message is dropped).
 */
int dashio_ins_msg_decode(dashio_data_msg_t *data, char *json);

/* Handle an INS message, on the DCM */
void dashio_ins_message(dashio_rx_msg_t *msg);

/* What dashio_installation.c does with them, on the DCM */

/* Check the values from an UPDATE or SVR_MOVE (whose prefix "" is home). Return: 0, or
 * -DASHIO_INS_BAD_VALUE */
int dashio_ins_check(const struct dashio_ins_msg *ins, enum dashio_ins_change change);

/**
 * dashio_ins_set() - Join an installation, from the app's UPDATE or the server's SVR_MOVE.
 * @ins: checked values
 * @change: DASHIO_INS_SET_BY_APP or DASHIO_INS_SET_BY_MOVE
 *
 * Keeps the last confirmed prefix as the previous one (the current one, unless a move is still
 * unconfirmed), until the first answer to the role report under the new one, then reconnects under
 * the new prefix. A move to the prefix the device is already
 * moving to is ignored.
 *
 * Return: 0, -DASHIO_INS_NO_CERT, -DASHIO_INS_STORE_FAILED, or -EALREADY when ignored.
 */
int dashio_ins_set(const struct dashio_ins_msg *ins, enum dashio_ins_change change);

/* The server's answer to the role report (SVR_ROLE) */
void dashio_ins_role_answer(const struct dashio_ins_msg *ins);

/* REQUEST INFO's JSON. Return: its length, or -ENOMEM */
int dashio_ins_info_json(char *out, size_t size);

/* Send SVR_ROLE, or ERR 423, to the Dash server (dashio_ins_msg.c) */
int dashio_ins_send_role(const char *role);
int dashio_ins_send_move_failed(void);

#ifdef __cplusplus
}
#endif
