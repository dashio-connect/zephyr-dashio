#!/bin/bash
# Check the screen's code on the host: the message decoder (src/dash_display/dashio_display_msg.c),
# with the address and undefined behaviour sanitizers, on plain messages, framing, and PKG messages
# made by python-dashio's make_packages(); and the layout tables' generator
# (scripts/dashio_display_gen.py), whose tables must compile for every sample's layouts. Needs a C
# compiler, gperf and python3.
#
# PYTHON_DASHIO  defaults to ../python-dashio
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
PYTHON_DASHIO=${PYTHON_DASHIO:-$REPO/../python-dashio}
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT

gperf -t --output-file="$OUT/dashio_controls_lookup.c" "$REPO/src/dashio_controls.gperf"
cc -std=gnu11 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	-I"$OUT" -I"$REPO/include" -I"$REPO/src/dash_display" -o "$OUT/harness" "$HERE/harness.c" \
	"$REPO/src/dash_display/dashio_display_msg.c" "$REPO/src/dashio_controls.c"
python3 -I "$HERE/check_display_msg.py" "$OUT/harness" "$PYTHON_DASHIO/dashio/package.py"
python3 -I "$HERE/check_display_gen.py"
