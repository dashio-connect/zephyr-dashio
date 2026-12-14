/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A number as the Dash app shows it (KBGraphs' FormatNumber): rounded to the control's precision
 * in significant figures (8 when it's off), half to even, without trailing zeros; scientific from
 * 10000 up and below 0.001: 21.5 at one figure is "20", 123456 is "1.23456e+5", 0.0005 is "5e-4".
 * No LVGL and no floating point printf, so it's checked on the host (tests/display_host).
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dashio_display_number.h"

#define OFF_DIGITS 8     // Precision off
#define SCI_DIGITS 4     // Scientific from 10^4 up, and below 10 / 10^4
#define ZERO_BELOW 1e-16 // Shown as 0
#define MAX_DIGITS 17
#define ZEROS      "0000000000000000" // As many as a plain number pads with

/* The power of ten of a's first significant digit: floor(log10(a)), right at the powers of ten */
static int exponent_of(double a)
{
	int e = (int)floor(log10(a));

	if (pow(10, e + 1) <= a) {
		e++;
	} else if (pow(10, e) > a) {
		e--;
	}
	return e;
}

/* n's digits, at least min_digits of them (leading zeros): returns how many */
static int digits_of(uint64_t n, int min_digits, char *out)
{
	char rev[MAX_DIGITS + 4];
	int len = 0;

	do {
		rev[len++] = (char)('0' + n % 10);
		n /= 10;
	} while ((n != 0 || len < min_digits) && len < (int)sizeof(rev));
	for (int i = 0; i < len; i++) {
		out[i] = rev[len - 1 - i];
	}
	out[len] = '\0';
	return len;
}

/* n with decimals decimal places, the trailing zeros (and a bare point) taken off */
static void fixed(char *out, uint64_t n, int decimals)
{
	char d[MAX_DIGITS + 4];
	int len = digits_of(n, decimals + 1, d);
	int whole = len - decimals;

	memcpy(out, d, whole);
	out[whole] = '\0';
	if (decimals > 0) {
		int last = len - 1;

		while (last >= whole && d[last] == '0') {
			last--;
		}
		if (last >= whole) {
			out[whole] = '.';
			memcpy(&out[whole + 1], &d[whole], last - whole + 1);
			out[whole + 1 + last - whole + 1] = '\0';
		}
	}
}

void dashio_display_number(char *buf, size_t size, double value, uint8_t precision)
{
	dashio_display_number_sci(buf, size, value, precision, SCI_DIGITS);
}

void dashio_display_number_sci(char *buf, size_t size, double value, uint8_t precision,
			       int sci_digits)
{
	int digits = (precision == 0) ? OFF_DIGITS : MIN(precision, OFF_DIGITS);
	double a = fabs(value);
	const char *sign = (value < 0) ? "-" : "";
	char num[MAX_DIGITS + 8];

	if (isnan(value)) {
		snprintf(buf, size, "NaN");
		return;
	}
	if (isinf(value)) {
		snprintf(buf, size, "%s∞", sign);
		return;
	}
	if (a < ZERO_BELOW) {
		snprintf(buf, size, "0");
		return;
	}
	int e = exponent_of(a);

	if (a >= pow(10, sci_digits) || a < 10 / pow(10, sci_digits)) {
		/* d.ddd, then the exponent */
		uint64_t n = (uint64_t)rint(a / pow(10, e) * pow(10, digits - 1));

		if (n >= (uint64_t)pow(10, digits)) { // 9.99 rounded up to 10.0
			n /= 10;
			e++;
		}
		fixed(num, n, digits - 1);
		snprintf(buf, size, "%s%se%c%d", sign, num, (e < 0) ? '-' : '+', abs(e));
		return;
	}
	int decimals = digits - 1 - e;
	uint64_t n;

	if (decimals >= 0) {
		n = (uint64_t)rint(a * pow(10, decimals));
	} else {
		/* Fewer figures than the whole part has: 21.5 at one figure is 20 */
		double unit = pow(10, -decimals);

		n = (uint64_t)(rint(a / unit) * unit);
		decimals = 0;
	}
	fixed(num, n, decimals);
	snprintf(buf, size, "%s%s", (n == 0) ? "" : sign, num);
}

/*
 * Swift's Double description, which the app's Table shows with its precision off: the fewest
 * digits that read back as the same double, with ".0" on a whole number ("12.0", "0.1"), and
 * scientific below 0.0001 and above 2^53 ("1e-05", "1.5e+16")
 */
void dashio_display_number_plain(char *buf, size_t size, double value)
{
	const char *sign = signbit(value) ? "-" : "";
	double a = fabs(value);
	char d[MAX_DIGITS + 4] = "0";
	char text[MAX_DIGITS + 16];
	int len = 1;
	bool found = false;
	int e;

	if (isnan(value)) {
		snprintf(buf, size, "nan");
		return;
	}
	if (isinf(value)) {
		snprintf(buf, size, "%sinf", sign);
		return;
	}
	if (a == 0.0) {
		snprintf(buf, size, "%s0.0", sign);
		return;
	}
	e = exponent_of(a);
	/*
	 * The fewest digits that strtod() reads back as a: d.ddd times 10^e. Dividing isn't exact,
	 * so the figures either side are tried too; at 16 and 17 figures, where two can read back
	 * as a, the nearer isn't always the one taken.
	 */
	for (int digits = 1; digits <= MAX_DIGITS && !found; digits++) {
		double n = rint(a / pow(10, e - digits + 1));

		for (int i = 0; i < 3 && !found; i++) {
			double m = n + ((i == 0) ? 0.0 : (i == 1) ? -1.0 : 1.0);

			if (m < pow(10, digits - 1) || m >= pow(10, digits)) {
				continue; // Not this many figures: 9.96 to one is 10
			}
			len = digits_of((uint64_t)m, digits, d);
			snprintf(text, sizeof(text), "%se%d", d, e - digits + 1);
			found = (strtod(text, NULL) == a);
		}
	}
	while (len > 1 && d[len - 1] == '0') {
		d[--len] = '\0';
	}

	if (e < -4 || a > 9007199254740992.0) {
		snprintf(buf, size, "%s%c%s%.*se%c%02d", sign, d[0], (len > 1) ? "." : "", len - 1,
			 &d[1], (e < 0) ? '-' : '+', abs(e));
		return;
	}
	if (e < 0) {
		snprintf(buf, size, "%s0.%.*s%s", sign, -e - 1, ZEROS, d);
		return;
	}
	if (len <= e + 1) {
		snprintf(buf, size, "%s%s%.*s.0", sign, d, e + 1 - len, ZEROS);
		return;
	}
	snprintf(buf, size, "%s%.*s.%s", sign, e + 1, d, &d[e + 1]);
}
