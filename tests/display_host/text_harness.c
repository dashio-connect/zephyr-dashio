/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * For each "<format> <precision> <offset minutes> <raw>" argument group, print
 * dashio_display_text_format()'s text on a line, then "+units" if the units follow it. SUBS
 * replaces "1" with "One" and "0" with "Zero". Format 100 prints dashio_display_text_epoch()'s
 * seconds for raw ("no" if it isn't a date and time), 101 dashio_display_text_nice_time()'s text
 * for raw seconds, 102 the same with the seconds.
 */

#include <stdio.h>
#include <stdlib.h>

#include "dashio_display_text.h"

int main(int argc, char **argv)
{
	static const char *const replace[] = {"1", "One", "0", "Zero"};
	char buf[96];

	for (int i = 1; i + 3 < argc; i += 4) {
		struct dashio_display_text p = {
			.units = "kW",
			.replace = replace,
			.num_replace = 2,
			.format = (uint8_t)atoi(argv[i]),
			.precision = (uint8_t)atoi(argv[i + 1]),
		};
		bool units;
		int64_t secs;

		if (p.format == 100) {
			if (dashio_display_text_epoch(argv[i + 3], &secs)) {
				printf("%lld\n", (long long)secs);
			} else {
				printf("no\n");
			}
			continue;
		}
		if (p.format == 101 || p.format == 102) {
			dashio_display_text_nice_time(buf, sizeof(buf),
						      strtoll(argv[i + 3], NULL, 10),
						      atoi(argv[i + 2]), p.format == 102);
			printf("%s\n", buf);
			continue;
		}
		dashio_display_text_format(buf, sizeof(buf), argv[i + 3], &p, atoi(argv[i + 2]),
					   &units);
		printf("%s%s\n", buf, units ? "+units" : "");
	}
	return 0;
}
