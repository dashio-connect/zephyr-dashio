/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Host harness for the receive parser. run.sh extracts dashio_rx_feed() and the code it calls from
 * the library's sources into extracted.inc, which this file builds with stand-ins for Zephyr.
 *
 * Usage: harness <chunk size> < stream
 *   Feeds the stream in chunks of that size (0: all at once), and prints each message handed to
 *   the DCM on a line of its own, then "handed <n>".
 * Usage: harness splits < stream
 *   Feeds the stream as two chunks, split at every position, and checks each gives the same
 *   messages as feeding it all at once.
 * Usage: harness pool
 *   Two connections share the one-buffer slab: while A holds it part way through a message, B's
 *   message is dropped; once A's message ends, B's next one is received.
 */

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <dashio.h>

#define LOG_ERR(...)       (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#define LOG_WRN(...)       LOG_ERR(__VA_ARGS__)
#define LOG_DBG(...)       ((void)0)
#define K_NO_WAIT          0
#define timeutil_timegm    timegm
#define FNV_PRIME_64        0x100000001b3ULL
#define FNV_OFFSET_BASIS_64 0xcbf29ce484222325ULL

#define DASHIO_RX_MESSAGE_BUFFER_SIZE 1024

/*
 * One parser's slab: an exact-size heap block, so the address sanitizer sees any overrun. It starts
 * zeroed, and must be zeroed again when it's freed: a message's bytes may be secret.
 */
struct k_mem_slab {
	int used;
};
static struct k_mem_slab dashio_rx_message_slab;

static int k_mem_slab_alloc(struct k_mem_slab *slab, void **mem, int timeout)
{
	(void)timeout;
	if (slab->used) {
		return -ENOMEM;
	}
	*mem = calloc(1, DASHIO_RX_MESSAGE_BUFFER_SIZE);
	slab->used = 1;
	return 0;
}

static void k_mem_slab_free(struct k_mem_slab *slab, void *mem)
{
	const unsigned char *bytes = mem;

	for (size_t i = 0; i < DASHIO_RX_MESSAGE_BUFFER_SIZE; i++) {
		if (bytes[i] != 0) {
			fprintf(stderr, "rx buffer freed with byte %zu not cleared\n", i);
			abort();
		}
	}
	free(mem);
	slab->used = 0;
}

static FILE *out;

static void print_str(const char *name, const char *str)
{
	fprintf(out, " %s=%s", name, str ? str : "(null)");
}

int send_rx_msg_to_dcm(const dashio_rx_msg_t *msg)
{
	const dashio_credentials_t *cred = &msg->control_data.credentials;

	fprintf(out, "type=%d dev=%016llx id=%016llx", msg->control_type,
		(unsigned long long)msg->device_id_hash, (unsigned long long)msg->control_id_hash);
	if (msg->control_id != NULL) {
		fprintf(out, " cid=%s", msg->control_id);
	}
	switch (msg->control_type) {
	case DASHIO_CONTROL_KNOB:
	case DASHIO_CONTROL_SLIDER:
		fprintf(out, " float=%g", msg->control_data.rx_float_value);
		break;
	case DASHIO_CONTROL_SELECTOR:
		fprintf(out, " int=%d", msg->control_data.rx_int_value);
		break;
	case DASHIO_CONTROL_TEXT:
	case DASHIO_CONTROL_COLOR:
	case DASHIO_CONTROL_DEVICE_NAME:
	case DASHIO_CONTROL_BUTTON:
		print_str("text", msg->control_data.text);
		break;
	case DASHIO_CONTROL_CONFIG:
	case DASHIO_CONTROL_CONFIG64:
		print_str("req", msg->control_data.cfg_request.req_id);
		fprintf(out, " width=%u", msg->control_data.cfg_request.screen_width);
		break;
	case DASHIO_CONTROL_LOG:
	case DASHIO_CONTROL_TIME_GRAPH:
	case DASHIO_CONTROL_MAP:
	case DASHIO_CONTROL_CLOCK:
		print_str("req", msg->control_data.dsm_request.req_id);
		fprintf(out, " time=%lld", (long long)msg->control_data.dsm_request.from_time);
		break;
	case DASHIO_CONTROL_WIFI:
	case DASHIO_CONTROL_DASHIO:
		print_str("country", cred->country_code);
		print_str("cred", cred->credential);
		print_str("pass", cred->password);
		break;
	case DASHIO_CONTROL_CONNECT:
		print_str("nonce", msg->control_data.sec_connect.nonce);
		print_str("pub", msg->control_data.sec_connect.public_key);
		break;
	case DASHIO_CONTROL_SECURITY:
		print_str("kind", msg->control_data.sec.kind);
		print_str("value", msg->control_data.sec.value);
		break;
	case DASHIO_CONTROL_PROVISIONING:
		print_str("setting", msg->control_data.prov.setting);
		print_str("value", msg->control_data.prov.value);
		print_str("value2", msg->control_data.prov.value2);
		break;
	case DASHIO_CONTROL_BUS:
		fprintf(out, " argc=%u", msg->control_data.bus.argc);
		for (size_t i = 0; i < msg->control_data.bus.argc; i++) {
			print_str("arg", msg->control_data.bus.args[i]);
		}
		break;
	case DASHIO_CONTROL_TIMER:
		fprintf(out, " argc=%u", msg->control_data.tmr.argc);
		for (size_t i = 0; i < msg->control_data.tmr.argc; i++) {
			print_str("arg", msg->control_data.tmr.args[i]);
		}
		break;
	case DASHIO_CONTROL_ENCRYPTED:
		print_str("counter", msg->control_data.enc.counter);
		print_str("tag", msg->control_data.enc.gcm_tag);
		print_str("cipher", msg->control_data.enc.cipher);
		break;
	case DASHIO_CONTROL_DATA:
		fprintf(out, " data=%d msg=%d", msg->control_data.dashio_data.data_type,
			msg->control_data.dashio_data.data_message_type);
		print_str("json", msg->control_data.dashio_data.json_str);
		break;
	default:
		break;
	}
	fputc('\n', out);
	return 0;
}

int dashio_data_payload_decode(dashio_data_msg_t *data, const char *base64)
{
	(void)data;
	fprintf(out, "ota %s\n", base64);
	return 0;
}

void dashio_rx_msg_release(dashio_rx_msg_t *msg)
{
	(void)msg;
}

void dashio_conn_all_init(dashio_connection_t *conn)
{
	conn->connection = DASHIO_ALL_CONN;
}

dashio_controls_t parse_dashio_control(const char *str);

#include "extracted.inc"
#include "dashio_controls.c"

/* Feed data in chunks of chunk bytes (0: all at once) to a new parser; return what it printed */
static char *run(const char *data, size_t len, size_t chunk)
{
	dashio_rx_message_t dm;
	char *text = NULL;
	size_t text_len = 0;
	int handed = 0;

	out = open_memstream(&text, &text_len);
	dashio_rx_message_init(&dm);
	if (chunk == 0) {
		chunk = len;
	}
	for (size_t i = 0; i < len; i += chunk) {
		handed += dashio_rx_feed(&dm, data + i, (len - i < chunk) ? len - i : chunk);
	}
	dashio_rx_message_free(&dm);
	fprintf(out, "handed %d\n", handed);
	fclose(out);
	return text;
}

int main(int argc, char **argv)
{
	static char data[64 * 1024];
	size_t len = fread(data, 1, sizeof(data), stdin);

	if (argc != 2) {
		return 2;
	}
	if (strcmp(argv[1], "pool") == 0) {
		dashio_rx_message_t a, b;
		int handed = 0;

		out = stdout;
		dashio_rx_message_init(&a);
		dashio_rx_message_init(&b);
		handed += dashio_rx_feed(&a, "\tA\tSTA", strlen("\tA\tSTA"));
		handed += dashio_rx_feed(&b, "\tB\tSTATUS\n", strlen("\tB\tSTATUS\n"));
		handed += dashio_rx_feed(&a, "TUS\n", strlen("TUS\n"));
		handed += dashio_rx_feed(&b, "\tB\tCONNECT\n", strlen("\tB\tCONNECT\n"));
		printf("handed %d, buffer in use %d\n", handed, dashio_rx_message_slab.used);
		return 0;
	}
	if (strcmp(argv[1], "splits") != 0) {
		char *text = run(data, len, strtoul(argv[1], NULL, 10));

		fputs(text, stdout);
		free(text);
		return 0;
	}

	char *whole = run(data, len, 0);
	int failed = 0;

	for (size_t k = 1; k < len; k++) {
		dashio_rx_message_t dm;
		char *text = NULL;
		size_t text_len = 0;
		int handed = 0;

		out = open_memstream(&text, &text_len);
		dashio_rx_message_init(&dm);
		handed += dashio_rx_feed(&dm, data, k);
		handed += dashio_rx_feed(&dm, data + k, len - k);
		dashio_rx_message_free(&dm);
		fprintf(out, "handed %d\n", handed);
		fclose(out);
		if (strcmp(text, whole) != 0) {
			printf("split at %zu differs:\n%s", k, text);
			failed = 1;
		}
		free(text);
	}
	free(whole);
	return failed;
}
