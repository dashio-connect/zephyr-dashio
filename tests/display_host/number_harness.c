/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* For each "<value> <precision>" argument pair, print dashio_display_number()'s text on a line */

#include <stdio.h>
#include <stdlib.h>

#include "dashio_display_number.h"

int main(int argc, char **argv)
{
	char buf[32];

	for (int i = 1; i + 1 < argc; i += 2) {
		dashio_display_number(buf, sizeof(buf), strtod(argv[i], NULL),
				      (uint8_t)atoi(argv[i + 1]));
		printf("%s\n", buf);
	}
	return 0;
}
