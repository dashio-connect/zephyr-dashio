/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Tasks (docs/tasks.md). A task's nodes only take inputs from
 * nodes before them, so a run is one pass in order: every node is evaluated once, then the outputs
 * act in order. Nothing here blocks or allocates.
 */

#include <errno.h>
#include <stdarg.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/data/json.h>

#include "dashio_task_engine.h"

#if defined(__ZEPHYR__)
#include <dashio_internals.h>
#define DASHIO_TASK_BSS DASHIO_PSRAM_BSS /* The parse buffer, in PSRAM where there is some */
#else
#define DASHIO_TASK_BSS
#endif

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

enum op {
	OP_INPUT,
	OP_SOURCE,
	OP_MSG,
	OP_CONST,
	OP_CTRL,
	OP_TIME,
	OP_SCALE,
	OP_ADD,
	OP_SUB,
	OP_MUL,
	OP_DIV,
	OP_MIN,
	OP_MAX,
	OP_ABS,
	OP_ROUND,
	OP_EQU,
	OP_GT,
	OP_LT,
	OP_BTW,
	OP_MATCH,
	OP_AND,
	OP_OR,
	OP_NOT,
	OP_IF,
	OP_EDGE,
	OP_MEDIAN,
	OP_GATE,
	OP_RATE,
	OP_FORMAT,
	OP_ALARM,
	OP_LOG,
	OP_SET,
	OP_STORE,
	OP_CALL,
	OP_SEND,
	OP_TMR,
	OP_COUNT,
};

static const struct {
	const char *name;
	uint8_t min_in;
	uint8_t max_in;
	bool output;
} ops[OP_COUNT] = {
	[OP_INPUT] = {"input", 0, 0, false},   [OP_SOURCE] = {"source", 0, 0, false},
	[OP_MSG] = {"msg", 0, 0, false},       [OP_CONST] = {"const", 0, 0, false},
	[OP_CTRL] = {"ctrl", 0, 0, false},     [OP_TIME] = {"time", 0, 0, false},
	[OP_SCALE] = {"scale", 1, 1, false},   [OP_ADD] = {"add", 2, 2, false},
	[OP_SUB] = {"sub", 2, 2, false},       [OP_MUL] = {"mul", 2, 2, false},
	[OP_DIV] = {"div", 2, 2, false},       [OP_MIN] = {"min", 2, 2, false},
	[OP_MAX] = {"max", 2, 2, false},       [OP_ABS] = {"abs", 1, 1, false},
	[OP_ROUND] = {"round", 1, 1, false},   [OP_EQU] = {"equ", 1, 2, false},
	[OP_GT] = {"gt", 1, 2, false},         [OP_LT] = {"lt", 1, 2, false},
	[OP_BTW] = {"btw", 1, 1, false},       [OP_MATCH] = {"match", 1, 1, false},
	[OP_AND] = {"and", 2, 4, false},       [OP_OR] = {"or", 2, 4, false},
	[OP_NOT] = {"not", 1, 1, false},       [OP_IF] = {"if", 2, 2, false},
	[OP_EDGE] = {"edge", 1, 1, false},     [OP_MEDIAN] = {"median", 1, 1, false},
	[OP_GATE] = {"gate", 1, 1, false},     [OP_RATE] = {"rate", 1, 1, false},
	[OP_FORMAT] = {"format", 0, 4, false}, [OP_ALARM] = {"alarm", 1, 2, true},
	[OP_LOG] = {"log", 1, 2, true},        [OP_SET] = {"set", 2, 2, true},
	[OP_STORE] = {"store", 2, 2, true},    [OP_CALL] = {"call", 1, 4, true},
	[OP_SEND] = {"send", 1, 2, true},      [OP_TMR] = {"tmr", 1, 2, true},
};

const char *dashio_task_op_name(int index)
{
	return (index >= 0 && index < OP_COUNT) ? ops[index].name : NULL;
}

static const char *const ctrl_names[DASHIO_TASK_CTRL_COUNT] = {
	[DASHIO_TASK_CTRL_BTTN] = "BTTN", [DASHIO_TASK_CTRL_SLDR] = "SLDR",
	[DASHIO_TASK_CTRL_KNOB] = "KNOB", [DASHIO_TASK_CTRL_TEXT] = "TEXT",
	[DASHIO_TASK_CTRL_SLCTR] = "SLCTR", [DASHIO_TASK_CTRL_CLR] = "CLR",
	[DASHIO_TASK_CTRL_DIAL] = "DIAL", [DASHIO_TASK_CTRL_DIR] = "DIR",
	[DASHIO_TASK_CTRL_BAR] = "BAR",   [DASHIO_TASK_CTRL_KBDL] = "KBDL",
	[DASHIO_TASK_CTRL_TXTC] = "TXTC", [DASHIO_TASK_CTRL_CLK] = "CLK",
};

const char *dashio_task_ctrl_name(uint8_t type)
{
	return (type > 0 && type < DASHIO_TASK_CTRL_COUNT) ? ctrl_names[type] : "";
}

int dashio_task_ctrl_parse(const char *name)
{
	if (name != NULL) {
		for (int i = 1; i < DASHIO_TASK_CTRL_COUNT; i++) {
			if (strcmp(name, ctrl_names[i]) == 0) {
				return i;
			}
		}
	}
	return DASHIO_TASK_CTRL_NONE;
}

uint8_t dashio_task_trigger_type(uint8_t msg_type)
{
	switch (msg_type) {
	case DASHIO_TASK_CTRL_BAR:
		return DASHIO_TASK_CTRL_SLDR;
	case DASHIO_TASK_CTRL_KBDL:
		return DASHIO_TASK_CTRL_KNOB;
	case DASHIO_TASK_CTRL_TXTC:
		return DASHIO_TASK_CTRL_TEXT;
	case DASHIO_TASK_CTRL_NONE:
	case DASHIO_TASK_CTRL_CLK:
		return DASHIO_TASK_CTRL_NONE;
	default:
		return msg_type < DASHIO_TASK_CTRL_COUNT ? msg_type : DASHIO_TASK_CTRL_NONE;
	}
}

static bool is_trigger_type(int type)
{
	return type >= DASHIO_TASK_CTRL_BTTN && type <= DASHIO_TASK_CTRL_DIR;
}

static bool is_message_type(int type)
{
	return type >= DASHIO_TASK_CTRL_BTTN && type <= DASHIO_TASK_CTRL_TXTC;
}

/* ================================ The JSON ================================ */

#define JSON_MAX_IN 8 /* More than a node takes, so too many is ERR 502, not a parse error */

struct tj_trigger {
	const char *type;
	const char *id;
	const char *from;
	int32_t every;
	const char *at;
	const char *dev;
};

static const struct json_obj_descr tj_trigger_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct tj_trigger, type, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_trigger, id, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_trigger, from, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_trigger, every, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct tj_trigger, at, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_trigger, dev, JSON_TOK_STRING),
};

/* Every op's fields: a node uses those its op has. Numbers absent are INT32_MIN. */
struct tj_node {
	const char *op;
	int32_t in[JSON_MAX_IN];
	size_t in_len;
	int32_t field;
	const char *msg;
	struct json_obj_token value;
	const char *text;
	const char *type;
	const char *id;
	const char *part;
	bool local; /* time's: in the clock's time zone */
	struct json_obj_token scale;
	struct json_obj_token offset;
	struct json_obj_token p1;
	struct json_obj_token p2;
	struct json_obj_token reset;
	int32_t dp;
	const char *on;
	int32_t n;
	const char *mode;
	int32_t s;
	const char *title;
	int32_t color;
	const char *line;
	const char *name;
	const char *axis;
	const char *dev;
	const char *do_; /* tmr's "do" */
};

static const struct json_obj_descr tj_node_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct tj_node, op, JSON_TOK_STRING),
	JSON_OBJ_DESCR_ARRAY(struct tj_node, in, JSON_MAX_IN, in_len, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct tj_node, field, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct tj_node, msg, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, value, JSON_TOK_FLOAT),
	JSON_OBJ_DESCR_PRIM(struct tj_node, text, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, type, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, id, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, part, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, local, JSON_TOK_TRUE),
	JSON_OBJ_DESCR_PRIM(struct tj_node, scale, JSON_TOK_FLOAT),
	JSON_OBJ_DESCR_PRIM(struct tj_node, offset, JSON_TOK_FLOAT),
	JSON_OBJ_DESCR_PRIM(struct tj_node, p1, JSON_TOK_FLOAT),
	JSON_OBJ_DESCR_PRIM(struct tj_node, p2, JSON_TOK_FLOAT),
	JSON_OBJ_DESCR_PRIM(struct tj_node, reset, JSON_TOK_FLOAT),
	JSON_OBJ_DESCR_PRIM(struct tj_node, dp, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct tj_node, on, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, n, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct tj_node, mode, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, s, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct tj_node, title, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, color, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct tj_node, line, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, name, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, axis, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct tj_node, dev, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM_NAMED(struct tj_node, "do", do_, JSON_TOK_STRING),
};

/* One more node than a task may have, so too many is ERR 503, not a parse error */
#define JSON_MAX_NODES (CONFIG_DASHIO_TASK_MAX_TASK_NODES + 1)

struct tj_task {
	struct tj_trigger trigger;
	struct tj_node nodes[JSON_MAX_NODES];
	size_t nodes_len;
};

static const struct json_obj_descr tj_task_descr[] = {
	JSON_OBJ_DESCR_OBJECT(struct tj_task, trigger, tj_trigger_descr),
	JSON_OBJ_DESCR_OBJ_ARRAY(struct tj_task, nodes, JSON_MAX_NODES, nodes_len, tj_node_descr,
				 ARRAY_LEN(tj_node_descr)),
};

static DASHIO_TASK_BSS struct tj_task parsed;

static void parsed_init(void)
{
	memset(&parsed, 0, sizeof(parsed));
	parsed.trigger.every = INT32_MIN;
	for (size_t i = 0; i < ARRAY_LEN(parsed.nodes); i++) {
		struct tj_node *n = &parsed.nodes[i];

		n->field = n->dp = n->n = n->s = n->color = INT32_MIN;
	}
}

/* A JSON number token: false if absent or not a number */
static bool token_float(const struct json_obj_token *tok, float *out)
{
	char buf[32];
	char *end;

	if (tok->start == NULL || tok->length == 0 || tok->length >= sizeof(buf)) {
		return false;
	}
	memcpy(buf, tok->start, tok->length);
	buf[tok->length] = '\0';
	*out = strtof(buf, &end);
	return *end == '\0' && isfinite(*out);
}

/* ================================ Compiling ================================ */

static void put_utf8(char **out, unsigned int cp)
{
	if (cp < 0x80) {
		*(*out)++ = (char)cp;
	} else if (cp < 0x800) {
		*(*out)++ = (char)(0xc0 | (cp >> 6));
		*(*out)++ = (char)(0x80 | (cp & 0x3f));
	} else if (cp < 0x10000) {
		*(*out)++ = (char)(0xe0 | (cp >> 12));
		*(*out)++ = (char)(0x80 | ((cp >> 6) & 0x3f));
		*(*out)++ = (char)(0x80 | (cp & 0x3f));
	} else {
		*(*out)++ = (char)(0xf0 | (cp >> 18));
		*(*out)++ = (char)(0x80 | ((cp >> 12) & 0x3f));
		*(*out)++ = (char)(0x80 | ((cp >> 6) & 0x3f));
		*(*out)++ = (char)(0x80 | (cp & 0x3f));
	}
}

/* A \u escape's four hex digits at src: the code unit, or -1 */
static int hex4(const char *src)
{
	char hex[5] = {0};
	char *end;

	if (strnlen(src, 4) < 4) {
		return -1;
	}
	memcpy(hex, src, 4);
	unsigned long v = strtoul(hex, &end, 16);

	return (end == &hex[4]) ? (int)v : -1;
}

/*
 * Copy a JSON string's text (its escapes still in it) into the set's text, unescaped. Tabs and
 * line ends become spaces: they would end a DashIO message or field. UTF-8 in the JSON is copied
 * as it is, and a \u escape (a surrogate pair too) becomes UTF-8. Its offset + 1 in *at.
 */
static int add_text(struct dashio_task_set *set, const char *src, size_t max_len, uint16_t *at)
{
	size_t room = sizeof(set->text) - set->text_used;
	char *start = &set->text[set->text_used];
	char *out = start;

	/*
	 * Each byte copied gives one byte, and an escape no more bytes than it takes (\uXXXX at
	 * most 3, a pair 4 for 12), so the escaped length bounds the result
	 */
	if (strlen(src) + 1 > room) {
		return DASHIO_TASK_ERR_LIMITS;
	}
	while (*src != '\0') {
		unsigned int c = (unsigned char)*src++;

		if (c >= 0x80) {
			*out++ = (char)c; /* Part of a UTF-8 character already */
			continue;
		}
		if (c == '\\' && *src != '\0') {
			c = (unsigned char)*src++;
			switch (c) {
			case 'b':
			case 'f':
			case 'n':
			case 'r':
			case 't':
				c = ' ';
				break;
			case 'u': {
				int u = hex4(src);

				if (u < 0) {
					return DASHIO_TASK_ERR_JSON;
				}
				src += 4;
				c = (unsigned int)u;
				if (c >= 0xd800 && c <= 0xdbff && src[0] == '\\' && src[1] == 'u') {
					int lo = hex4(&src[2]);

					if (lo >= 0xdc00 && lo <= 0xdfff) {
						/* A pair: a character outside the basic plane */
						c = 0x10000 + ((c - 0xd800) << 10) +
						    ((unsigned int)lo - 0xdc00);
						src += 6;
					}
				}
				if (c >= 0xd800 && c <= 0xdfff) {
					c = '?'; /* Half a pair */
				}
				break;
			}
			default:
				break; /* \" \\ \/ */
			}
		}
		if (c < 0x20) {
			c = ' ';
		}
		put_utf8(&out, c);
	}
	*out = '\0';
	if ((size_t)(out - start) > max_len) {
		return DASHIO_TASK_ERR_LIMITS;
	}
	*at = set->text_used + 1;
	set->text_used += (uint16_t)(out - start + 1);
	return 0;
}

static const char *text_at(const struct dashio_task_set *set, uint16_t at)
{
	return at == 0 ? NULL : &set->text[at - 1];
}

/* A required string field: ERR 500 if it's missing */
static int need_text(struct dashio_task_set *set, const char *src, size_t max_len, uint16_t *at)
{
	return src == NULL ? DASHIO_TASK_ERR_JSON : add_text(set, src, max_len, at);
}

static int opt_text(struct dashio_task_set *set, const char *src, size_t max_len, uint16_t *at)
{
	return src == NULL ? 0 : add_text(set, src, max_len, at);
}

/* A device ID for `dev`: another device's, on a device with tasks between devices */
static bool dev_ok(const char *dev, const struct dashio_task_io *io)
{
	return io->send != NULL && dev[0] != '\0' && strlen(dev) <= DASHIO_TASK_DEV_LEN &&
	       (io->device_id == NULL || strcmp(dev, io->device_id()) != 0);
}

static int compile_trigger(const struct dashio_task_set *set, const struct tj_trigger *tj,
			   struct dashio_task_trigger *trig, const struct dashio_task_io *io)
{
	int type = dashio_task_ctrl_parse(tj->type);

	memset(trig, 0, sizeof(*trig));
	trig->at_s = -1;
	if (type == DASHIO_TASK_CTRL_CLK && tj->id == NULL && tj->every == INT32_MIN &&
	    tj->at == NULL) {
		/* The clock's task: on a device with the clock, once */
		if (io->timer == NULL || tj->dev != NULL || tj->from != NULL) {
			return DASHIO_TASK_ERR_TRIGGER;
		}
		trig->type = (uint8_t)type;
		return (dashio_task_find(set, NULL, DASHIO_TASK_CTRL_CLK, "") >= 0)
			       ? DASHIO_TASK_ERR_DUPLICATE
			       : 0;
	}
	if (!(is_trigger_type(type) || type == DASHIO_TASK_CTRL_CLK) || tj->id == NULL ||
	    tj->id[0] == '\0' || strlen(tj->id) > DASHIO_TASK_ID_LEN) {
		return DASHIO_TASK_ERR_TRIGGER;
	}
	trig->type = (uint8_t)type;
	strcpy(trig->id, tj->id);

	if (type == DASHIO_TASK_CTRL_CLK) {
		bool every = tj->every != INT32_MIN;

		if (tj->dev != NULL) {
			return DASHIO_TASK_ERR_TRIGGER;
		}

		if (every == (tj->at != NULL)) {
			return DASHIO_TASK_ERR_TRIGGER; /* Neither or both */
		}
		if (every) {
			if (tj->every < 1 || tj->every > 86400) {
				return DASHIO_TASK_ERR_TRIGGER;
			}
			trig->every_s = (uint32_t)tj->every;
		} else {
			unsigned int h, m, s = 0;
			char end;
			int n = sscanf(tj->at, "%2u:%2u:%2u%c", &h, &m, &s, &end);

			if ((n != 2 && n != 3) || h > 23 || m > 59 || s > 59 ||
			    strlen(tj->at) != (n == 2 ? 5U : 8U)) {
				return DASHIO_TASK_ERR_TRIGGER;
			}
			trig->at_s = (int32_t)(h * 3600 + m * 60 + s);
		}
	} else {
		if (tj->every != INT32_MIN || tj->at != NULL) {
			return DASHIO_TASK_ERR_TRIGGER;
		}
		if (tj->dev != NULL) {
			/* Another device's control: its states, so no `from` */
			if (!dev_ok(tj->dev, io) || tj->from != NULL) {
				return DASHIO_TASK_ERR_TRIGGER;
			}
			strcpy(trig->dev, tj->dev);
			trig->from = DASHIO_TASK_FROM_REMOTE;
		} else if (tj->from == NULL || strcmp(tj->from, "device") == 0) {
			trig->from = DASHIO_TASK_FROM_DEVICE;
		} else if (strcmp(tj->from, "app") == 0) {
			trig->from = DASHIO_TASK_FROM_APP;
		} else if (strcmp(tj->from, "both") == 0) {
			trig->from = DASHIO_TASK_FROM_DEVICE | DASHIO_TASK_FROM_APP;
		} else {
			return DASHIO_TASK_ERR_TRIGGER;
		}
	}
	for (int i = 0; i < set->task_count; i++) {
		const struct dashio_task_trigger *other = &set->tasks[i].trigger;

		if (other->type == trig->type && strcmp(other->id, trig->id) == 0 &&
		    strcmp(other->dev, trig->dev) == 0) {
			return DASHIO_TASK_ERR_DUPLICATE;
		}
	}
	return 0;
}

static int compile_node(struct dashio_task_set *set, const struct tj_node *tj, int index,
			struct dashio_task_node *node, const struct dashio_task_io *io)
{
	int op = -1;
	int err;

	for (int i = 0; tj->op != NULL && i < OP_COUNT; i++) {
		if (strcmp(tj->op, ops[i].name) == 0) {
			op = i;
		}
	}
	if (tj->op == NULL) {
		return DASHIO_TASK_ERR_JSON;
	}
	if (op < 0) {
		return DASHIO_TASK_ERR_OP;
	}
	memset(node, 0, sizeof(*node));
	node->op = (uint8_t)op;
	if (tj->in_len < ops[op].min_in || tj->in_len > ops[op].max_in) {
		return DASHIO_TASK_ERR_INPUTS;
	}
	for (size_t i = 0; i < tj->in_len; i++) {
		if (tj->in[i] < 0 || tj->in[i] >= index) {
			return DASHIO_TASK_ERR_INPUTS; /* Only earlier nodes: no loops */
		}
		node->in[i] = (uint8_t)tj->in[i];
	}
	node->input_count = (uint8_t)tj->in_len;

	const size_t text_len = CONFIG_DASHIO_TASK_MAX_TEXT_LEN;
	int field = (tj->field == INT32_MIN) ? 0 : tj->field;

	switch (op) {
	case OP_INPUT:
		if (field < 0 || field >= DASHIO_TASK_MAX_FIELDS) {
			return DASHIO_TASK_ERR_JSON;
		}
		node->field = (int8_t)field;
		if (tj->msg != NULL) {
			int type = dashio_task_ctrl_parse(tj->msg);

			if (!is_message_type(type)) {
				return DASHIO_TASK_ERR_JSON;
			}
			node->kind = (uint8_t)type;
		}
		return 0;
	case OP_SOURCE:
	case OP_MSG:
		return 0;
	case OP_CONST:
		if (tj->text != NULL && tj->value.start == NULL) {
			node->kind = DASHIO_TASK_TEXT;
			return add_text(set, tj->text, text_len, &node->str1);
		}
		if (tj->text == NULL && token_float(&tj->value, &node->p1)) {
			node->kind = DASHIO_TASK_NUMBER;
			return 0;
		}
		return DASHIO_TASK_ERR_JSON;
	case OP_CTRL: {
		int type = dashio_task_ctrl_parse(tj->type);

		if (!is_message_type(type) || field < 0 || field >= DASHIO_TASK_MAX_FIELDS) {
			return DASHIO_TASK_ERR_JSON;
		}
		node->kind = (uint8_t)type;
		node->field = (int8_t)field;
		if (tj->dev != NULL) {
			/* Another device's: checked against the remote triggers later */
			if (!dev_ok(tj->dev, io)) {
				return DASHIO_TASK_ERR_CTRL;
			}
			err = add_text(set, tj->dev, DASHIO_TASK_DEV_LEN, &node->str2);
			if (err != 0) {
				return err;
			}
		}
		return need_text(set, tj->id, DASHIO_TASK_ID_LEN, &node->str1);
	}
	case OP_TIME:
		if (tj->part != NULL && strcmp(tj->part, "day_s") == 0) {
			node->kind = 0;
		} else if (tj->part != NULL && strcmp(tj->part, "weekday") == 0) {
			node->kind = 1;
		} else {
			return DASHIO_TASK_ERR_JSON;
		}
		/* Local time needs the clock's time zone */
		node->field = tj->local ? 1 : 0;
		return (tj->local && io->local_offset == NULL) ? DASHIO_TASK_ERR_JSON : 0;
	case OP_SCALE:
		node->p1 = 1.0f;
		if ((tj->scale.start != NULL && !token_float(&tj->scale, &node->p1)) ||
		    (tj->offset.start != NULL && !token_float(&tj->offset, &node->p2))) {
			return DASHIO_TASK_ERR_JSON;
		}
		return 0;
	case OP_ROUND:
		node->field = (int8_t)((tj->dp == INT32_MIN) ? 0 : tj->dp);
		return (tj->dp != INT32_MIN && (tj->dp < 0 || tj->dp > 6)) ? DASHIO_TASK_ERR_JSON
									    : 0;
	case OP_EQU:
	case OP_GT:
	case OP_LT:
	case OP_BTW:
		if (node->input_count == 1 && !token_float(&tj->p1, &node->p1)) {
			return DASHIO_TASK_ERR_JSON; /* A threshold, from p1 or a second input */
		}
		if (op == OP_BTW && !token_float(&tj->p2, &node->p2)) {
			return DASHIO_TASK_ERR_JSON;
		}
		if (tj->reset.start != NULL &&
		    (op == OP_EQU || !token_float(&tj->reset, &node->reset) || node->reset < 0)) {
			return DASHIO_TASK_ERR_JSON;
		}
		return 0;
	case OP_MATCH:
		return need_text(set, tj->text, text_len, &node->str1);
	case OP_EDGE: {
		static const char *const kinds[] = {"rise", "fall", "change"};

		for (size_t i = 0; tj->on != NULL && i < ARRAY_LEN(kinds); i++) {
			if (strcmp(tj->on, kinds[i]) == 0) {
				node->kind = (uint8_t)i;
				return 0;
			}
		}
		return DASHIO_TASK_ERR_JSON;
	}
	case OP_MEDIAN:
		if (tj->n < 3 || tj->n > DASHIO_TASK_MEDIAN_MAX || tj->n % 2 == 0) {
			return DASHIO_TASK_ERR_JSON;
		}
		if (set->median_count >= CONFIG_DASHIO_TASK_MEDIAN_FILTERS) {
			return DASHIO_TASK_ERR_LIMITS;
		}
		node->field = (int8_t)tj->n;
		node->extra = set->median_count++;
		return 0;
	case OP_GATE: {
		static const char *const modes[] = {"slow", "fast", "noisy"};

		for (size_t i = 0; tj->mode != NULL && i < ARRAY_LEN(modes); i++) {
			if (strcmp(tj->mode, modes[i]) == 0) {
				node->kind = (uint8_t)i;
				return 0;
			}
		}
		return DASHIO_TASK_ERR_JSON;
	}
	case OP_RATE:
		if (tj->s < 1) {
			return DASHIO_TASK_ERR_JSON;
		}
		node->p1 = (float)tj->s;
		return 0;
	case OP_FORMAT:
		return need_text(set, tj->text, text_len, &node->str1);
	case OP_ALARM:
	case OP_LOG:
		if (node->input_count == 1 && tj->text == NULL) {
			return DASHIO_TASK_ERR_JSON; /* The text, from text or a second input */
		}
		node->extra = (int16_t)((tj->color == INT32_MIN) ? -1 : tj->color);
		err = need_text(set, tj->id, DASHIO_TASK_ID_LEN, &node->str1);
		if (err == 0 && node->input_count == 1) {
			err = add_text(set, tj->text, text_len, &node->str2);
		}
		if (err == 0 && op == OP_ALARM) {
			err = opt_text(set, tj->title, text_len, &node->str3);
		}
		return err;
	case OP_SET: {
		int type = dashio_task_ctrl_parse(tj->type);

		if (!(is_trigger_type(type) && type != DASHIO_TASK_CTRL_CLR)) {
			return DASHIO_TASK_ERR_JSON;
		}
		node->kind = (uint8_t)type;
		return need_text(set, tj->id, DASHIO_TASK_ID_LEN, &node->str1);
	}
	case OP_STORE:
		if (tj->axis != NULL && strcmp(tj->axis, "L") != 0 && strcmp(tj->axis, "R") != 0) {
			return DASHIO_TASK_ERR_JSON;
		}
		node->kind = (tj->axis != NULL) ? (uint8_t)tj->axis[0] : 'L';
		node->extra = (int16_t)((tj->color == INT32_MIN) ? -1 : tj->color);
		err = need_text(set, tj->id, DASHIO_TASK_ID_LEN, &node->str1);
		if (err == 0) {
			err = need_text(set, tj->line, DASHIO_TASK_ID_LEN, &node->str2);
		}
		if (err == 0) {
			err = opt_text(set, tj->name, text_len, &node->str3);
		}
		return err;
	case OP_CALL: {
		int call = (tj->name != NULL && io->call_find != NULL) ? io->call_find(tj->name) : -1;

		if (tj->name == NULL) {
			return DASHIO_TASK_ERR_JSON;
		}
		if (call < 0) {
			return DASHIO_TASK_ERR_CALL;
		}
		node->extra = (int16_t)call;
		return 0;
	}
	case OP_SEND: {
		int type = dashio_task_ctrl_parse(tj->type);
		bool takes_commands =
			type == DASHIO_TASK_CTRL_BTTN || type == DASHIO_TASK_CTRL_SLDR ||
			type == DASHIO_TASK_CTRL_KNOB || type == DASHIO_TASK_CTRL_TEXT ||
			type == DASHIO_TASK_CTRL_SLCTR || type == DASHIO_TASK_CTRL_CLR;

		if (tj->dev == NULL || !dev_ok(tj->dev, io) || !takes_commands ||
		    (node->input_count == 1 && type != DASHIO_TASK_CTRL_BTTN)) {
			return DASHIO_TASK_ERR_SEND; /* Only a button's can be a press */
		}
		node->kind = (uint8_t)type;
		err = add_text(set, tj->dev, DASHIO_TASK_DEV_LEN, &node->str2);
		return (err != 0) ? err : need_text(set, tj->id, DASHIO_TASK_ID_LEN, &node->str1);
	}
	case OP_TMR:
		if (io->timer == NULL || tj->do_ == NULL ||
		    (strcmp(tj->do_, "start") != 0 && strcmp(tj->do_, "stop") != 0)) {
			return DASHIO_TASK_ERR_TMR;
		}
		node->kind = (tj->do_[2] == 'a'); /* 1: start */
		/* An unknown ID isn't refused: the entries change without the tasks */
		return need_text(set, tj->id, DASHIO_TASK_ID_LEN, &node->str1);
	default: /* Arithmetic, logic */
		return 0;
	}
}

void dashio_task_set_clear(struct dashio_task_set *set)
{
	set->task_count = 0;
	set->node_count = 0;
	set->text_used = 0;
	set->median_count = 0;
}

int dashio_task_add(struct dashio_task_set *set, char *json, size_t len,
		    const struct dashio_task_io *io)
{
	/* Put back on failure */
	const uint16_t node_count = set->node_count;
	const uint16_t text_used = set->text_used;
	const uint8_t median_count = set->median_count;
	int err;

	if (set->task_count >= CONFIG_DASHIO_TASK_MAX_TASKS) {
		return DASHIO_TASK_ERR_LIMITS;
	}
	parsed_init();
	int fields = json_obj_parse(json, len, tj_task_descr, ARRAY_LEN(tj_task_descr), &parsed);

	if (fields < 0 || (fields & 3) != 3) {
		return DASHIO_TASK_ERR_JSON; /* trigger and nodes are required */
	}
	if (parsed.nodes_len == 0) {
		return DASHIO_TASK_ERR_JSON;
	}
	if (parsed.nodes_len > CONFIG_DASHIO_TASK_MAX_TASK_NODES ||
	    set->node_count + parsed.nodes_len > CONFIG_DASHIO_TASK_MAX_NODES) {
		return DASHIO_TASK_ERR_LIMITS;
	}

	struct dashio_task *task = &set->tasks[set->task_count];

	err = compile_trigger(set, &parsed.trigger, &task->trigger, io);
	for (size_t i = 0; err == 0 && i < parsed.nodes_len; i++) {
		err = compile_node(set, &parsed.nodes[i], (int)i,
				   &set->nodes[set->node_count + i], io);
	}
	if (err != 0) {
		set->node_count = node_count;
		set->text_used = text_used;
		set->median_count = median_count;
		return err;
	}
	task->first = set->node_count;
	task->count = (uint8_t)parsed.nodes_len;
	set->node_count += (uint16_t)parsed.nodes_len;
	set->task_count++;
	return 0;
}

int dashio_task_find(const struct dashio_task_set *set, const char *dev, uint8_t msg_type,
		     const char *id)
{
	uint8_t type = (msg_type == DASHIO_TASK_CTRL_CLK) ? msg_type
							  : dashio_task_trigger_type(msg_type);

	if (type == DASHIO_TASK_CTRL_NONE || id == NULL) {
		return -1;
	}
	for (int i = 0; i < set->task_count; i++) {
		const struct dashio_task_trigger *t = &set->tasks[i].trigger;

		if (t->type == type && strcmp(t->id, id) == 0 &&
		    strcmp(t->dev, dev != NULL ? dev : "") == 0) {
			return i;
		}
	}
	return -1;
}

int dashio_task_set_check(const struct dashio_task_set *set)
{
	for (int i = 0; i < set->node_count; i++) {
		const struct dashio_task_node *node = &set->nodes[i];

		if (node->op == OP_CTRL && node->str2 != 0 &&
		    dashio_task_find(set, text_at(set, node->str2), node->kind,
				     text_at(set, node->str1)) < 0) {
			return DASHIO_TASK_ERR_CTRL;
		}
	}
	return 0;
}

/* ================================ Running ================================ */

static struct dashio_task_value values[CONFIG_DASHIO_TASK_MAX_TASK_NODES];
static uint8_t out_hops;                               /* The run's outputs' hop count */
static char scratch[CONFIG_DASHIO_TASK_RUN_TEXT_SIZE]; /* Texts made during a run */
static size_t scratch_used;

static char *scratch_take(size_t len)
{
	if (scratch_used + len > sizeof(scratch)) {
		return NULL;
	}
	char *p = &scratch[scratch_used];

	scratch_used += len;
	return p;
}

static const struct dashio_task_value nothing = {.type = DASHIO_TASK_NOTHING};

static struct dashio_task_value number(float f)
{
	if (!isfinite(f)) {
		return nothing;
	}
	return (struct dashio_task_value){.type = DASHIO_TASK_NUMBER, .number = f};
}

static struct dashio_task_value text(const char *s)
{
	return (s == NULL) ? nothing : (struct dashio_task_value){.type = DASHIO_TASK_TEXT, .text = s};
}

bool dashio_task_value_number(const struct dashio_task_value *v, float *f)
{
	char *end;

	switch (v->type) {
	case DASHIO_TASK_NUMBER:
		*f = v->number;
		return true;
	case DASHIO_TASK_TEXT:
		if (v->text[0] == '\0') {
			return false;
		}
		*f = strtof(v->text, &end);
		return *end == '\0' && isfinite(*f);
	default:
		return false;
	}
}

/* A number as python-dashio's format_value() writes it */
static void number_text(float f, char *buf, size_t len)
{
	snprintf(buf, len, "%.5g", (double)f);
}

/* A value as text; NULL when out of room */
static const char *as_text(const struct dashio_task_value *v)
{
	if (v->type == DASHIO_TASK_TEXT) {
		return v->text;
	}
	if (v->type != DASHIO_TASK_NUMBER) {
		return NULL;
	}
	char *buf = scratch_take(16);

	if (buf != NULL) {
		number_text(v->number, buf, 16);
	}
	return buf;
}

static bool truth(const struct dashio_task_value *v)
{
	switch (v->type) {
	case DASHIO_TASK_NUMBER:
		return v->number != 0.0f;
	case DASHIO_TASK_TEXT:
		return v->text[0] != '\0';
	default:
		return false;
	}
}

static uint32_t hash32(const char *s)
{
	uint32_t h = 2166136261u;

	while (*s != '\0') {
		h = (h ^ (unsigned char)*s++) * 16777619u;
	}
	return h;
}

static int64_t uptime(const struct dashio_task_io *io)
{
	return io->uptime_ms != NULL ? io->uptime_ms() : 0;
}

/* The Modbus maps' Adaptive Transmit Gate, with its rate limit counted at each run */
static const struct {
	float beta;  /* How fast the noise estimate follows */
	float alpha; /* How fast the band follows */
	float k;     /* The band, in noise */
	float clamp; /* The largest step counted as noise, in noise */
	float rate_s;
	float rate_max_s;
} gate_params[] = {
	{0.05f, 0.02f, 1.5f, 3.0f, 20, 80}, /* slow */
	{0.15f, 0.08f, 2.0f, 3.0f, 5, 30},  /* fast */
	{0.30f, 0.15f, 3.0f, 3.0f, 5, 30},  /* noisy */
};

#define GATE_MIN_NOISE 0.001f

static bool gate(struct dashio_task_node *node, float x, int64_t now_ms)
{
	__typeof__(node->state.gate) *g = &node->state.gate;
	const __typeof__(gate_params[0]) *p = &gate_params[node->kind];

	if (!g->started) {
		g->started = true;
		g->last = g->last_sent = x;
		g->noise = -1.0f;
		g->band = GATE_MIN_NOISE * p->k;
		g->at_ms = now_ms;
		return true; /* The first value always passes */
	}
	g->counter_s -= (float)(now_ms - g->at_ms) / 1000.0f;
	g->counter_s = fmaxf(g->counter_s, 0.0f);
	g->at_ms = now_ms;

	float delta = fabsf(x - g->last);

	if (g->noise < 0.0f) {
		g->noise = fmaxf(delta, GATE_MIN_NOISE);
	} else {
		delta = fminf(delta, p->clamp * g->noise);
		g->noise = fmaxf(p->beta * delta + (1.0f - p->beta) * g->noise, GATE_MIN_NOISE);
	}
	g->band += p->alpha * (g->noise * p->k - g->band);
	g->last = x;
	if (fabsf(x - g->last_sent) >= g->band) {
		g->last_sent = x;
		g->pending = true;
	}
	if (g->pending && g->counter_s < p->rate_max_s) {
		g->counter_s += p->rate_s;
		g->pending = false;
		return true;
	}
	return false;
}

static struct dashio_task_value median(struct dashio_task_set *set, struct dashio_task_node *node,
				       float x)
{
	float *window = set->median[node->extra];
	float sorted[DASHIO_TASK_MEDIAN_MAX];
	int n = node->field;

	window[node->state.median.next] = x;
	node->state.median.next = (uint8_t)((node->state.median.next + 1) % n);
	if (node->state.median.count < n) {
		node->state.median.count++;
		if (node->state.median.count < n) {
			return nothing;
		}
	}
	for (int i = 0; i < n; i++) { /* Insertion sort: n is at most 9 */
		int j = i;

		while (j > 0 && sorted[j - 1] > window[i]) {
			sorted[j] = sorted[j - 1];
			j--;
		}
		sorted[j] = window[i];
	}
	return number(sorted[n / 2]);
}

static struct dashio_task_value edge(struct dashio_task_node *node,
				     const struct dashio_task_value *v)
{
	__typeof__(node->state.edge) *e = &node->state.edge;
	bool t = truth(v);
	uint32_t h = (v->type == DASHIO_TASK_TEXT) ? hash32(v->text) : 0;
	float f = (v->type == DASHIO_TASK_NUMBER) ? v->number : 0.0f;
	bool fired = false;

	if (e->seen) {
		switch (node->kind) {
		case 0:
			fired = t && !e->truth;
			break;
		case 1:
			fired = !t && e->truth;
			break;
		default:
			fired = e->type != v->type || e->number != f || e->text_hash != h;
			break;
		}
	}
	e->seen = true;
	e->truth = t;
	e->type = (uint8_t)v->type;
	e->number = f;
	e->text_hash = h;
	return fired ? number(1.0f) : nothing;
}

/* A comparison with a threshold, and a reset (hysteresis) once it's on */
static struct dashio_task_value compare(struct dashio_task_node *node, float x, float thr)
{
	bool on = node->state.on;
	float r = node->reset;
	bool result;

	switch (node->op) {
	case OP_EQU:
		result = x == thr;
		break;
	case OP_GT:
		result = on ? x > thr - r : x > thr;
		break;
	case OP_LT:
		result = on ? x < thr + r : x < thr;
		break;
	default: /* OP_BTW */
		result = on ? (x > node->p1 - r && x < node->p2 + r) : (x > node->p1 && x < node->p2);
		break;
	}
	node->state.on = result;
	return number(result ? 1.0f : 0.0f);
}

static struct dashio_task_value format(const struct dashio_task_set *set,
				       const struct dashio_task_node *node,
				       const struct dashio_task_value *in)
{
	const size_t max = CONFIG_DASHIO_TASK_MAX_TEXT_LEN;
	const char *tmpl = text_at(set, node->str1);
	char *out = scratch_take(max + 1);
	size_t len = 0;

	if (out == NULL) {
		return nothing;
	}
	for (const char *c = tmpl; *c != '\0' && len < max; c++) {
		if (c[0] == '{' && c[1] >= '0' && c[1] < '0' + node->input_count && c[2] == '}') {
			const struct dashio_task_value *v = &in[c[1] - '0'];
			char num[16];
			const char *part = v->text;

			if (v->type == DASHIO_TASK_NUMBER) {
				number_text(v->number, num, sizeof(num));
				part = num;
			}
			size_t n = strlen(part);

			n = (n > max - len) ? max - len : n;
			memcpy(&out[len], part, n);
			len += n;
			c += 2;
		} else {
			out[len++] = *c;
		}
	}
	out[len] = '\0';
	scratch_used -= max - len; /* Give back what it didn't use */
	return text(out);
}

/* What the source and msg nodes give */
static const char *source_name(const struct dashio_task_msg *msg)
{
	if (msg == NULL || (msg->source & DASHIO_TASK_FROM_CLK)) {
		return "clk";
	}
	return (msg->source & DASHIO_TASK_FROM_REMOTE) ? "remote"
	       : (msg->source & DASHIO_TASK_FROM_APP)  ? "app"
						       : "device";
}

static const char *msg_name(const struct dashio_task_msg *msg)
{
	return msg == NULL ? "CLK" : dashio_task_ctrl_name(msg->type);
}

static struct dashio_task_value evaluate(struct dashio_task_set *set,
					 struct dashio_task_node *node, const struct dashio_task_value *base,
					 const struct dashio_task_msg *msg,
					 const struct dashio_task_io *io)
{
	struct dashio_task_value in[DASHIO_TASK_MAX_INPUTS];
	float a = 0.0f;
	float b = 0.0f;
	bool any_nothing = false;

	for (int i = 0; i < node->input_count; i++) {
		in[i] = base[node->in[i]];
		any_nothing |= (in[i].type == DASHIO_TASK_NOTHING);
	}
	if (node->op == OP_AND || node->op == OP_OR) {
		bool all = true;
		bool some = false;

		for (int i = 0; i < node->input_count; i++) { /* Nothing counts as false */
			all &= truth(&in[i]);
			some |= truth(&in[i]);
		}
		return number((node->op == OP_AND ? all : some) ? 1.0f : 0.0f);
	}
	if (any_nothing) {
		return nothing;
	}
	/* The ops on numbers */
	if ((node->op >= OP_SCALE && node->op <= OP_BTW) || node->op == OP_MEDIAN ||
	    node->op == OP_GATE) {
		if (!dashio_task_value_number(&in[0], &a) ||
		    (node->input_count > 1 && !dashio_task_value_number(&in[1], &b))) {
			return nothing;
		}
	}

	switch (node->op) {
	case OP_INPUT:
		if (msg == NULL || (node->kind != 0 && msg->type != node->kind) ||
		    node->field >= msg->field_count) {
			return nothing;
		}
		return text(msg->fields[node->field]);
	case OP_SOURCE:
		return text(source_name(msg));
	case OP_MSG:
		return text(msg_name(msg));
	case OP_CONST:
		return node->kind == DASHIO_TASK_TEXT ? text(text_at(set, node->str1))
						      : number(node->p1);
	case OP_CTRL: {
		char *buf = scratch_take(CONFIG_DASHIO_TASK_MAX_TEXT_LEN + 1);

		if (buf == NULL || io->ctrl == NULL ||
		    io->ctrl(text_at(set, node->str2), node->kind, text_at(set, node->str1),
			     node->field, buf, CONFIG_DASHIO_TASK_MAX_TEXT_LEN + 1) < 0) {
			return nothing;
		}
		return text(buf);
	}
	case OP_TIME: {
		int64_t utc;

		if (io->now == NULL || !io->now(&utc)) {
			return nothing;
		}
		int64_t t = (node->field == 1) ? utc + io->local_offset(utc) : utc;
		int64_t day = t / 86400;

		/* 1 January 1970 was a Thursday: weekday 3, counting from Monday */
		return number(node->kind == 0 ? (float)(t - day * 86400) : (float)((day + 3) % 7));
	}
	case OP_SCALE:
		return number(a * node->p1 + node->p2);
	case OP_ADD:
		return number(a + b);
	case OP_SUB:
		return number(a - b);
	case OP_MUL:
		return number(a * b);
	case OP_DIV:
		return (b == 0.0f) ? nothing : number(a / b);
	case OP_MIN:
		return number(fminf(a, b));
	case OP_MAX:
		return number(fmaxf(a, b));
	case OP_ABS:
		return number(fabsf(a));
	case OP_ROUND: {
		float scale = powf(10.0f, (float)node->field);

		return number(roundf(a * scale) / scale);
	}
	case OP_EQU:
	case OP_GT:
	case OP_LT:
	case OP_BTW:
		return compare(node, a, node->input_count > 1 ? b : node->p1);
	case OP_MATCH: {
		const char *s = as_text(&in[0]);

		return number((s != NULL && strcmp(s, text_at(set, node->str1)) == 0) ? 1.0f : 0.0f);
	}
	case OP_NOT:
		return number(truth(&in[0]) ? 0.0f : 1.0f);
	case OP_IF:
		return truth(&in[0]) ? in[1] : nothing;
	case OP_EDGE:
		return edge(node, &in[0]);
	case OP_MEDIAN:
		return median(set, node, a);
	case OP_GATE:
		return gate(node, a, uptime(io)) ? number(a) : nothing;
	case OP_RATE: {
		int64_t now = uptime(io);

		if (node->state.rate.passed &&
		    now - node->state.rate.at_ms < (int64_t)(node->p1 * 1000.0f)) {
			return nothing;
		}
		node->state.rate.passed = true;
		node->state.rate.at_ms = now;
		return in[0];
	}
	case OP_FORMAT:
		return format(set, node, in);
	default: /* Outputs act after every node is evaluated */
		return nothing;
	}
}

/* An output's action, if its inputs say so: what it did */
static enum dashio_task_out act(struct dashio_task_set *set, const struct dashio_task_node *node,
				const struct dashio_task_io *io)
{
	struct dashio_task_value in[DASHIO_TASK_MAX_INPUTS];

	for (int i = 0; i < node->input_count; i++) {
		in[i] = values[node->in[i]];
		if (in[i].type == DASHIO_TASK_NOTHING) {
			return DASHIO_TASK_OUT_NOTHING;
		}
	}
	if (!truth(&in[0])) {
		return DASHIO_TASK_OUT_FALSE;
	}
	const char *id = text_at(set, node->str1);

	switch (node->op) {
	case OP_ALARM:
	case OP_LOG: {
		const char *body = (node->input_count > 1) ? as_text(&in[1]) : text_at(set, node->str2);

		if (body == NULL) {
			return DASHIO_TASK_OUT_UNUSABLE;
		}
		if (node->op == OP_ALARM && io->alarm != NULL) {
			const char *title = text_at(set, node->str3);

			io->alarm(id, title != NULL ? title : "", body);
		} else if (node->op == OP_LOG && io->log != NULL) {
			io->log(id, node->extra, body);
		}
		break;
	}
	case OP_SET:
		if (io->set != NULL) {
			io->set(node->kind, id, &in[1], out_hops);
		}
		break;
	case OP_SEND:
		if (io->send != NULL) {
			io->send(text_at(set, node->str2), node->kind, id,
				 node->input_count > 1 ? &in[1] : NULL, out_hops);
		}
		break;
	case OP_STORE: {
		float f;
		const char *line = text_at(set, node->str2);
		const char *name = text_at(set, node->str3);

		if (!dashio_task_value_number(&in[1], &f)) {
			return DASHIO_TASK_OUT_UNUSABLE;
		}
		if (io->store != NULL) {
			io->store(id, line, name != NULL ? name : line, node->extra, (char)node->kind,
				  f);
		}
		break;
	}
	case OP_CALL:
		if (io->call != NULL) {
			io->call(node->extra, in, node->input_count);
		}
		break;
	case OP_TMR: {
		float secs = 0.0f;

		if (node->kind && node->input_count > 1 &&
		    (!dashio_task_value_number(&in[1], &secs) || secs < 1.0f || secs > 86400.0f)) {
			return DASHIO_TASK_OUT_UNUSABLE; /* A time the clock can't take */
		}
		if (io->timer != NULL) {
			io->timer(id, node->kind, (uint32_t)secs);
		}
		break;
	}
	default:
		break;
	}
	return DASHIO_TASK_OUT_ACTED;
}

/* ================================ What happened ================================ */

/* The ring's size: 1 when there's no record (CONFIG_DASHIO_TASK_RUNS 0), which nothing uses */
#define RUNS_N                                                                                     \
	((int)(sizeof(((struct dashio_task_record *)0)->runs) / sizeof(struct dashio_task_run_rec)))

void dashio_task_record_clear(struct dashio_task_record *rec)
{
	memset(rec, 0, sizeof(*rec));
}

/* A new run in the ring, the oldest given up when it's full */
static struct dashio_task_run_rec *record_run(struct dashio_task_record *rec, int index,
					      const struct dashio_task_msg *msg,
					      const struct dashio_task_io *io)
{
	struct dashio_task_run_rec *r = &rec->runs[rec->next];
	int64_t utc;

	memset(r, 0, sizeof(*r));
	r->ms = uptime(io);
	r->utc = (io->now != NULL && io->now(&utc)) ? utc : -1;
	r->source = source_name(msg);
	r->msg = msg_name(msg);
	r->task = (uint8_t)index;
	r->hops = (msg != NULL) ? msg->hops : 0;
	rec->next = (uint16_t)((rec->next + 1) % RUNS_N);
	if (rec->count < RUNS_N) {
		rec->count++;
	}
	return r;
}

/* The longest start of text that fits in max bytes without cutting a character */
static size_t utf8_cut(const char *text, size_t max)
{
	size_t n = strlen(text);

	if (n <= max) {
		return n;
	}
	while (max > 0 && ((unsigned char)text[max] & 0xC0) == 0x80) {
		max--; /* Back to the start of the character it would cut */
	}
	return max;
}

/* The task's node values, kept for TRACE */
static void record_trace(struct dashio_task_record *rec, const struct dashio_task *task, int index,
			 const struct dashio_task_run_rec *r)
{
	rec->last[index].ran = true;
	rec->last[index].ms = r->ms;
	rec->last[index].utc = r->utc;
	for (int i = 0; i < task->count; i++) {
		struct dashio_task_trace_value *t = &rec->values[task->first + i];

		t->type = values[i].type;
		t->number = values[i].number;
		t->text[0] = '\0';
		if (values[i].type == DASHIO_TASK_TEXT && values[i].text != NULL) {
			size_t n = utf8_cut(values[i].text, CONFIG_DASHIO_TASK_TRACE_TEXT);

			memcpy(t->text, values[i].text, n);
			t->text[n] = '\0';
		}
	}
}

/* Appends to a JSON reply; false once it's out of room */
struct json_out {
	char *buf;
	size_t len;
	size_t used;
	bool full;
};

static void out_printf(struct json_out *o, const char *fmt, ...)
{
	va_list ap;

	if (o->full) {
		return;
	}
	va_start(ap, fmt);
	int n = vsnprintf(&o->buf[o->used], o->len - o->used, fmt, ap);

	va_end(ap);
	if (n < 0 || (size_t)n >= o->len - o->used) {
		o->full = true;
	} else {
		o->used += (size_t)n;
	}
}

static void out_text(struct json_out *o, const char *text)
{
	char esc[CONFIG_DASHIO_TASK_TRACE_TEXT * 6 + 1];
	size_t n = strlen(text);

	if (n >= sizeof(esc)) {
		o->full = true;
		return;
	}
	memcpy(esc, text, n + 1);
	if (json_escape(esc, &n, sizeof(esc)) != 0) {
		o->full = true;
		return;
	}
	esc[n] = '\0';
	out_printf(o, "\"%s\"", esc);
}

/* "ms":..[,"utc":..] */
static void out_when(struct json_out *o, int64_t ms, int64_t utc)
{
	out_printf(o, "\"ms\":%lld", (long long)ms);
	if (utc >= 0) {
		out_printf(o, ",\"utc\":%lld", (long long)utc);
	}
}

static void out_run(struct json_out *o, const struct dashio_task_run_rec *r)
{
	static const char codes[] = "01-!";

	out_printf(o, "{");
	out_when(o, r->ms, r->utc);
	out_printf(o, ",\"task\":%u,\"source\":\"%s\",\"msg\":\"%s\",\"hops\":%u,\"out\":\"",
		   r->task, r->source, r->msg, r->hops);
	for (int i = 0; i < r->out_count; i++) {
		out_printf(o, "%c", codes[(r->out >> (2 * i)) & 3]);
	}
	out_printf(o, "\"%s}", r->stopped ? ",\"stopped\":\"hops\"" : "");
}

int dashio_task_runs_json(const struct dashio_task_record *rec, int64_t now_ms, int64_t now_utc,
			  char *buf, size_t len)
{
	/* Leave out the oldest runs until the rest fit */
	for (int skip = 0; skip <= rec->count; skip++) {
		struct json_out o = {.buf = buf, .len = len};
		int oldest = (rec->next + RUNS_N - rec->count) % RUNS_N;

		out_printf(&o, "{\"action\":\"RUNS\",");
		out_when(&o, now_ms, now_utc);
		out_printf(&o, ",\"runs\":[");
		for (int i = skip; i < rec->count; i++) {
			out_printf(&o, "%s", i > skip ? "," : "");
			out_run(&o, &rec->runs[(oldest + i) % RUNS_N]);
		}
		out_printf(&o, "]}");
		if (!o.full) {
			return (int)o.used;
		}
	}
	return -ENOMEM;
}

int dashio_task_trace_json(const struct dashio_task_set *set, const struct dashio_task_record *rec,
			   int task, char *buf, size_t len)
{
	if (task < 0 || task >= set->task_count) {
		return -EINVAL;
	}
	const struct dashio_task *t = &set->tasks[task];
	struct json_out o = {.buf = buf, .len = len};

	out_printf(&o, "{\"action\":\"TRACE\",\"task\":%d,", task);
	if (rec->last[task].ran) {
		out_when(&o, rec->last[task].ms, rec->last[task].utc);
		out_printf(&o, ",");
	}
	out_printf(&o, "\"values\":[");
	for (int i = 0; rec->last[task].ran && i < t->count; i++) {
		const struct dashio_task_trace_value *v = &rec->values[t->first + i];

		out_printf(&o, "%s", i ? "," : "");
		if (v->type == DASHIO_TASK_TEXT) {
			out_text(&o, v->text);
		} else if (v->type != DASHIO_TASK_NUMBER) {
			out_printf(&o, "null");
		} else { /* Always finite: number() makes nothing of the rest */
			out_printf(&o, "%.7g", (double)v->number);
		}
	}
	out_printf(&o, "]}");
	return o.full ? -ENOMEM : (int)o.used;
}

void dashio_task_run(struct dashio_task_set *set, int index, const struct dashio_task_msg *msg,
		     const struct dashio_task_io *io, struct dashio_task_record *rec)
{
	if (index < 0 || index >= set->task_count) {
		return;
	}
	struct dashio_task_run_rec *r = (rec != NULL && CONFIG_DASHIO_TASK_RUNS > 0)
						? record_run(rec, index, msg, io)
						: NULL;

	if (msg != NULL && msg->hops >= DASHIO_TASK_MAX_HOPS) {
		if (r != NULL) {
			r->stopped = true; /* A chain of tasks across devices ends */
		}
		return;
	}
	const struct dashio_task *task = &set->tasks[index];
	struct dashio_task_node *nodes = &set->nodes[task->first];

	scratch_used = 0;
	out_hops = (uint8_t)((msg != NULL ? msg->hops : 0) + 1);
	for (int i = 0; i < task->count; i++) {
		values[i] = evaluate(set, &nodes[i], values, msg, io);
	}
	for (int i = 0; i < task->count; i++) {
		if (ops[nodes[i].op].output) {
			enum dashio_task_out did = act(set, &nodes[i], io);

			if (r != NULL && r->out_count < DASHIO_TASK_RUN_OUTS) {
				r->out |= (uint64_t)did << (2 * r->out_count);
				r->out_count++;
			}
		}
	}
	if (r != NULL) {
		record_trace(rec, task, index, r);
	}
}
