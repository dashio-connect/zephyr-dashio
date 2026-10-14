#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

/* Just enough of net_buf for pkg_add() */
struct net_buf { uint8_t *data; size_t len; size_t size; };
static void *net_buf_add(struct net_buf *b, size_t n) { void *t = b->data + b->len; b->len += n; return t; }
static void net_buf_add_u8(struct net_buf *b, uint8_t v) { b->data[b->len++] = v; }
static void net_buf_add_mem(struct net_buf *b, const void *m, size_t n) { memcpy(net_buf_add(b, n), m, n); }
static size_t net_buf_tailroom(const struct net_buf *b) { return b->size - b->len; }
static void *net_buf_tail(struct net_buf *b) { return b->data + b->len; }

#include "extracted.inc"

#define PKG_SIZE 1024
static uint8_t store[PKG_SIZE];

static void start(struct net_buf *b, const char *id)
{
	b->data = store; b->size = PKG_SIZE; b->len = 0;
	b->len = snprintf((char *)b->data, b->size, "\t%.12s\tPKG\tJAOS\t[", id);
}
static void emit(struct net_buf *b) { net_buf_add_mem(b, "]\n", 2); fwrite(b->data, 1, b->len, stdout); }

/* Same flow as status_add(): message list on stdin, one per line (each ends "\n") */
int main(int argc, char **argv)
{
	static char line[8192];

	if (argc != 2) {
		fprintf(stderr, "usage: %s <device_id>\n", argv[0]);
		return 2;
	}
	struct net_buf b;
	start(&b, argv[1]);
	while (fgets(line, sizeof(line), stdin)) {
		size_t n = strlen(line);
		int err = pkg_add(&b, line, n);
		if (err == -ENOSPC) {
			if (pkg_is_empty(&b)) { fwrite(line, 1, n, stdout); continue; }
			emit(&b); start(&b, argv[1]);
			if (pkg_add(&b, line, n) == -ENOSPC) { fwrite(line, 1, n, stdout); }
		} else if (err) { fprintf(stderr, "err %d\n", err); return 1; }
	}
	if (!pkg_is_empty(&b)) emit(&b);
	return 0;
}
