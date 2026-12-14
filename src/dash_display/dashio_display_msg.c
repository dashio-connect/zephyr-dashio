/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Decoding the device's messages for the screen. A message is a device ID, a type and fields,
 * split by tabs, between a leading tab and a newline. A PKG message,
 * "\t<device ID>\tPKG\tJAOS\t<JSON array of strings>\n", holds messages without their device ID and
 * newline, each a JSON string (python-dashio's package.py).
 *
 * The PKG array is read here rather than with Zephyr's JSON library, which leaves JSON_TOK_STRING
 * strings escaped and needs a fixed most number of elements.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "dashio_display_msg.h"

/* Split a message in place at its tabs, from tok onwards, into msg's type and fields */
static int split_fields(char *tok, struct dashio_display_msg *msg)
{
	char *tab;

	msg->type_name = tok;
	msg->num_fields = 0;
	/* The last field keeps the rest, tabs and all: a Chart's values, a long Selector's items */
	while (msg->num_fields < DASHIO_DISPLAY_MAX_FIELDS && (tab = strchr(tok, '\t')) != NULL) {
		*tab = '\0';
		tok = tab + 1;
		msg->fields[msg->num_fields++] = tok;
	}
	msg->type = parse_dashio_control(msg->type_name);
	return (*msg->type_name == '\0') ? -EBADMSG : 0;
}

static int hex4(const char *s, uint32_t *val)
{
	*val = 0;
	for (int i = 0; i < 4; i++) {
		char c = s[i];
		uint32_t d;

		if (c >= '0' && c <= '9') {
			d = c - '0';
		} else if (c >= 'a' && c <= 'f') {
			d = c - 'a' + 10;
		} else if (c >= 'A' && c <= 'F') {
			d = c - 'A' + 10;
		} else {
			return -EBADMSG;
		}
		*val = (*val << 4) | d;
	}
	return 0;
}

/* Write a code point as UTF-8 at out. Returns the number of bytes. */
static size_t put_utf8(char *out, uint32_t cp)
{
	if (cp < 0x80) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		out[0] = (char)(0xC0 | (cp >> 6));
		out[1] = (char)(0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp < 0x10000) {
		out[0] = (char)(0xE0 | (cp >> 12));
		out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		out[2] = (char)(0x80 | (cp & 0x3F));
		return 3;
	}
	out[0] = (char)(0xF0 | (cp >> 18));
	out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
	out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
	out[3] = (char)(0x80 | (cp & 0x3F));
	return 4;
}

/* A \u escape at in (after the backslash and 'u'), with its low surrogate if it needs one */
static int unescape_u(const char **in, const char *end, uint32_t *cp)
{
	const char *p = *in;
	uint32_t lo;

	if (end - p < 4 || hex4(p, cp) != 0) {
		return -EBADMSG;
	}
	p += 4;
	if (*cp >= 0xD800 && *cp < 0xDC00) {
		if (end - p < 6 || p[0] != '\\' || p[1] != 'u' || hex4(p + 2, &lo) != 0 ||
		    lo < 0xDC00 || lo >= 0xE000) {
			return -EBADMSG;
		}
		*cp = 0x10000 + ((*cp - 0xD800) << 10) + (lo - 0xDC00);
		p += 6;
	} else if (*cp >= 0xDC00 && *cp < 0xE000) {
		return -EBADMSG;
	}
	*in = p;
	return 0;
}

/*
 * Unescape the JSON string from s up to end (its closing quote) in place, and null-terminate it.
 * The result is never longer than the escaped string, so it fits.
 */
static int unescape(char *s, const char *end)
{
	const char *in = s;
	char *out = s;

	while (in < end) {
		char c = *in++;

		if (c != '\\') {
			*out++ = c;
			continue;
		}
		if (in == end) {
			return -EBADMSG;
		}
		c = *in++;
		switch (c) {
		case '"':
		case '\\':
		case '/':
			*out++ = c;
			break;
		case 'b':
			*out++ = '\b';
			break;
		case 'f':
			*out++ = '\f';
			break;
		case 'n':
			*out++ = '\n';
			break;
		case 'r':
			*out++ = '\r';
			break;
		case 't':
			*out++ = '\t';
			break;
		case 'u': {
			uint32_t cp;

			if (unescape_u(&in, end, &cp) != 0 || cp == 0) {
				return -EBADMSG;
			}
			out += put_utf8(out, cp);
			break;
		}
		default:
			return -EBADMSG;
		}
	}
	*out = '\0';
	return 0;
}

static const char *skip_space(const char *p)
{
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
		p++;
	}
	return p;
}

/*
 * Unpack a PKG's JSON array of strings, calling fn for each message in it. A bad string is
 * skipped; a bad array ends the package there.
 */
static int unpack(char *json, const char *device_id, dashio_display_msg_fn fn, void *ctx)
{
	char *p = (char *)skip_space(json);
	int count = 0;

	if (*p++ != '[') {
		return 0;
	}
	p = (char *)skip_space(p);
	if (*p == ']') {
		return 0;
	}
	while (*p == '"') {
		char *start = ++p;

		while (*p != '"') {
			if (*p == '\0') {
				return count; // Unterminated
			}
			if (*p == '\\' && p[1] != '\0') {
				p++;
			}
			p++;
		}
		char *close = p++;
		struct dashio_display_msg msg = {.device_id = device_id};

		if (unescape(start, close) == 0 && split_fields(start, &msg) == 0) {
			fn(&msg, ctx);
			count++;
		}
		p = (char *)skip_space(p);
		if (*p != ',') {
			break;
		}
		p = (char *)skip_space(p + 1);
	}
	return count;
}

/* Decode one message, line, without its newline */
static int decode_line(char *line, dashio_display_msg_fn fn, void *ctx)
{
	struct dashio_display_msg msg;

	if (*line == '\t') {
		line++;
	}
	char *tab = strchr(line, '\t');

	if (tab == NULL) {
		return 0; // No type
	}
	*tab = '\0';
	msg.device_id = line;
	if (split_fields(tab + 1, &msg) != 0) {
		return 0;
	}
	if (strcmp(msg.type_name, "PKG") == 0) {
		if (msg.num_fields != 2 || strcmp(msg.fields[0], "JAOS") != 0) {
			return 0;
		}
		return unpack((char *)msg.fields[1], msg.device_id, fn, ctx);
	}
	fn(&msg, ctx);
	return 1;
}

int dashio_display_decode(char *buf, size_t len, dashio_display_msg_fn fn, void *ctx)
{
	char *end = buf + len;
	int count = 0;

	while (buf < end) {
		char *nl = memchr(buf, '\n', end - buf);
		char *line_end = (nl != NULL) ? nl : end;
		char *next = (nl != NULL) ? nl + 1 : end;

		if (line_end > buf && line_end[-1] == '\r') {
			line_end--;
		}
		/* A line holding a NUL is bad: its strings would end early */
		if (line_end > buf && memchr(buf, '\0', line_end - buf) == NULL) {
			*line_end = '\0';
			count += decode_line(buf, fn, ctx);
		}
		buf = next;
	}
	return count;
}
