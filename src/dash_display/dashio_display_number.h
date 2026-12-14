/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_DISPLAY_NUMBER_H
#define DASHIO_DISPLAY_NUMBER_H

#include <stddef.h>
#include <stdint.h>

#ifndef MIN
#define MIN(a, b) (((a) < (b)) ? (a) : (b))
#endif

/*
 * value as the Dash app shows it: precision significant figures (0, precision off, is 8),
 * scientific from 10000 up and below 0.001
 */
void dashio_display_number(char *buf, size_t size, double value, uint8_t precision);

/*
 * The same, scientific from 10^sci_digits up and below 10 / 10^sci_digits (FormatNumber's
 * engNotationPrecision): a chart's x axis labels use 5
 */
void dashio_display_number_sci(char *buf, size_t size, double value, uint8_t precision,
			       int sci_digits);

#endif /* DASHIO_DISPLAY_NUMBER_H */
