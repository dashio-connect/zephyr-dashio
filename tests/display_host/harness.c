/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Decode stdin with dashio_display_decode() and print each message on a line: the device ID, the
 * type name, "k" for a type the receive parser knows (else "?"), then the fields, separated by
 * '|'. Then the count.
 */

#include <stdio.h>
#include <stdlib.h>

#include "dashio_display_msg.h"

/* A field, with newlines and carriage returns shown as \n and \r, so each message is one line */
static void print_field(const char *s)
{
	putchar('|');
	for (; *s != '\0'; s++) {
		if (*s == '\n') {
			fputs("\\n", stdout);
		} else if (*s == '\r') {
			fputs("\\r", stdout);
		} else {
			putchar(*s);
		}
	}
}

static void print_msg(const struct dashio_display_msg *msg, void *ctx)
{
	(void)ctx;
	printf("%s|%s|%s", msg->device_id, msg->type_name,
	       (msg->type == DASHIO_CONTROL_INVALID) ? "?" : "k");
	for (size_t i = 0; i < msg->num_fields; i++) {
		print_field(msg->fields[i]);
	}
	printf("\n");
}

int main(void)
{
	static char buf[65536];
	size_t len = fread(buf, 1, sizeof(buf) - 1, stdin);
	/* An exact-size copy, so the sanitizer catches a write past buf[len] */
	char *exact = malloc(len + 1);

	for (size_t i = 0; i < len; i++) {
		exact[i] = buf[i];
	}
	printf("count %d\n", dashio_display_decode(exact, len, print_msg, NULL));
	free(exact);
	return 0;
}
