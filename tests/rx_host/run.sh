#!/bin/bash
# Check the receive parser, dashio_rx_feed(), on the host.
#
# Builds dashio_rx_feed() and the code it calls from src/ into a host program, with the address
# sanitizer, and feeds it the message streams in check_rx.py: whole, in chunks, and split at every
# position. Needs a C compiler, gperf and python3.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT

gperf -t --output-file="$OUT/dashio_controls_lookup.c" "$REPO/src/dashio_controls.gperf"

python3 -I - "$REPO" "$OUT/extracted.inc" <<'PY'
import sys

repo, out = sys.argv[1:3]
read = lambda path: open(f"{repo}/{path}").read()

def func(src, header):
    a = src.index(header)
    depth = 0
    for k in range(src.index("{", a), len(src)):
        depth += {"{": 1, "}": -1}.get(src[k], 0)
        if depth == 0:
            return src[a:k + 1]

internals, utils = read("include/dashio_internals.h"), read("src/dashio_utils.c")
parser = read("src/dashio_rx_msg_parser.c")
parts = [
    next(line for line in internals.splitlines() if line.startswith("#define DASHIO_RX_MAX_TOKENS")),
    internals[internals.index("typedef struct {\n\tchar *message;"):internals.index("} dashio_rx_message_t;")]
    + "} dashio_rx_message_t;",
]
parts += [func(utils, h) for h in (
    "uint64_t fnv1a_hash(", "time_t parse_iso8601_utc(", "static int parse_integer(",
    "int safe_parse_int(",
    "int safe_parse_float(", "int safe_parse_uint8(", "int safe_parse_time(",
    "void dashio_rx_msg_init(")]
parts.append(parser[parser.index("/*\n * The fewest tokens a control's message has"):])
open(out, "w").write("\n\n".join(parts) + "\n")
PY

mkdir -p "$OUT/stub/zephyr/posix/sys"
echo '#include <sys/time.h>' > "$OUT/stub/zephyr/posix/sys/time.h"
cc -std=gnu11 -g -Wall -Werror -Wno-unused-function -fsanitize=address,undefined \
	-I"$OUT/stub" -I"$OUT" -I"$REPO/include" -I"$REPO/src" -o "$OUT/harness" "$HERE/harness.c"
python3 -I "$HERE/check_rx.py" "$OUT/harness" "$REPO/include/dashio_controls.h" "$REPO/src/dashio_controls.gperf"
