#!/bin/bash
# Check the STATUS reply's PKG packaging against python-dashio's make_packages().
#
# Builds pkg_is_empty() and pkg_add() from src/dashio_tx_msg_manager.c, with Zephyr's own
# json_escape(), into a host program, and compares its output with python-dashio.
#
# ZEPHYR_BASE    defaults to ../dash_device_workspace/zephyr
# PYTHON_DASHIO  defaults to ../python-dashio
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
ZEPHYR_BASE=${ZEPHYR_BASE:-$REPO/../dash_device_workspace/zephyr}
PYTHON_DASHIO=${PYTHON_DASHIO:-$REPO/../python-dashio}
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT

python3 -I - "$REPO/src/dashio_tx_msg_manager.c" "$ZEPHYR_BASE/lib/utils/json.c" "$OUT/extracted.inc" <<'PY'
import sys

def func(src, header):
    a = src.index(header)
    depth = 0
    for k in range(src.index("{", a), len(src)):
        depth += {"{": 1, "}": -1}.get(src[k], 0)
        if depth == 0:
            return src[a:k + 1]

tx, js = (open(p).read() for p in sys.argv[1:3])
parts = [func(js, h) for h in ("static char escape_as(char chr)", "size_t json_calc_escaped_len(", "ssize_t json_escape(")]
parts += [func(tx, h) for h in ("static bool pkg_is_empty(", "static int pkg_add(")]
open(sys.argv[3], "w").write("\n\n".join(parts) + "\n")
PY
cc -Wall -Werror -Wno-sign-compare -I"$OUT" -o "$OUT/harness" "$HERE/harness.c"
python3 -I "$HERE/check_pkg.py" "$OUT/harness" "$PYTHON_DASHIO/dashio/package.py"
