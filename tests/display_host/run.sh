#!/bin/bash
# Check the screen's code on the host: the message decoder (src/dash_display/dashio_display_msg.c),
# with the address and undefined behaviour sanitizers, on plain messages, framing, and PKG messages
# made by python-dashio's make_packages(); numbers formatted as the Dash app shows them
# (dashio_display_number.c), and a TextBox's formats (dashio_display_text.c); the layout tables'
# generator (scripts/dashio_display_gen.py), whose tables must compile for every sample's layouts;
# and the app's icons and their rasteriser (scripts/dashio_svg.py), against Inkscape where it's
# installed. Needs a C compiler, gperf and python3.
#
# PYTHON_DASHIO  defaults to ../python-dashio
# INKSCAPE       defaults to inkscape on the PATH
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
cc -std=gnu11 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$REPO/src/dash_display" \
	-o "$OUT/number_harness" "$HERE/number_harness.c" "$REPO/src/dash_display/dashio_display_number.c" -lm
python3 -I "$HERE/check_display_number.py" "$OUT/number_harness"
cc -std=gnu11 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$REPO/include" \
	-I"$REPO/src/dash_display" -o "$OUT/text_harness" "$HERE/text_harness.c" \
	"$REPO/src/dash_display/dashio_display_text.c" "$REPO/src/dash_display/dashio_display_number.c" -lm
python3 -I "$HERE/check_display_text.py" "$OUT/text_harness"
python3 -I "$HERE/check_icons.py"
