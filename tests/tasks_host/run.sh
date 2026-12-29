#!/bin/bash
# Check the task engine (src/tasks/dashio_task_engine.c) and the clock (dashio_task_clock.c) on
# the host, with Zephyr's JSON library, the address sanitizer and the undefined behaviour
# sanitizer. Needs a C compiler; the time zones are checked against the host's libc.
#
# ZEPHYR_BASE    defaults to ../dash_device_workspace/zephyr
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
ZEPHYR_BASE=${ZEPHYR_BASE:-$REPO/../dash_device_workspace/zephyr}
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT

# json.c's few kernel headers
mkdir -p "$OUT/stub/zephyr/sys"
printf '#include <stdio.h>\n#include <inttypes.h>\n#define snprintk snprintf\n' \
	> "$OUT/stub/zephyr/sys/printk.h"
printf '#include <assert.h>\n#define __ASSERT(c, ...) assert(c)\n#define __ASSERT_NO_MSG(c) assert(c)\n' \
	> "$OUT/stub/zephyr/sys/__assert.h"

# CONFIG_RISCV: any architecture Zephyr's toolchain header knows, for its macros
cc -std=gnu11 -g -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=address,undefined \
	-DCONFIG_RISCV=1 -DCONFIG_JSON_LIBRARY=1 \
	-I"$OUT/stub" -I"$ZEPHYR_BASE/include" -I"$REPO/include" -I"$REPO/src/tasks" \
	-o "$OUT/test_tasks" "$HERE/test_tasks.c" "$REPO/src/tasks/dashio_task_engine.c" \
	"$REPO/src/tasks/dashio_task_clock.c" \
	"$ZEPHYR_BASE/lib/utils/json.c" -lm
"$OUT/test_tasks"
