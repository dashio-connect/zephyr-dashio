/*
 * Copyright (c) 2025 DashIO Connect LTD\n\nSPDX-License-Identifier: Apache-2.0
 *
 * Generated using zcbor version 0.9.1
 * https://github.com/NordicSemiconductor/zcbor
 * Generated with a --default-max-qty of 3
 *
 * Edited by hand: LogData's "lines" bound is CONFIG_DASHIO_DSM_MAX_LOG_LINES, not a number.
 * After regenerating, put it back where the CDDL's [0*10 ...] gave 10 (see dash_cbors.cddl).
 */

#ifndef DASH_CBORS_TYPES_H__
#define DASH_CBORS_TYPES_H__

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <zcbor_common.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Which value for --default-max-qty this file was created with.
 *
 *  The define is used in the other generated file to do a build-time
 *  compatibility check.
 *
 *  See `zcbor --help` for more information about --default-max-qty
 */
#define DEFAULT_MAX_QTY 3

struct LogData {
	struct zcbor_string color;
	struct zcbor_string tstr0_63[CONFIG_DASHIO_DSM_MAX_LOG_LINES];
	size_t tstr0_63_count;
	uint32_t line_count;
};

struct TimegraphLine {
	struct zcbor_string line_id;
	struct zcbor_string line_name;
	struct zcbor_string line_type;
	struct zcbor_string color;
	struct zcbor_string axis;
};

struct MapTrack {
	struct zcbor_string track_id;
	struct zcbor_string track_name;
	struct zcbor_string color;
};

struct number_r {
	union {
		int32_t Int;
		double Float;
	};
	enum {
		number_int_c,
		number_float_c,
	} number_choice;
};

struct TimegraphData_float_val {
	struct number_r float_val;
};

struct TimegraphData_bool_char {
	struct zcbor_string bool_char;
};

struct TimegraphData_array_data {
	struct zcbor_string array_data;
};

struct TimegraphData {
	struct TimegraphData_float_val float_val;
	bool float_val_present;
	struct TimegraphData_bool_char bool_char;
	bool bool_char_present;
	struct TimegraphData_array_data array_data;
	bool array_data_present;
	bool is_bool;
	bool is_array;
};

struct MapData_alt {
	struct number_r alt;
};

struct MapData_spd_avg {
	struct number_r spd_avg;
};

struct MapData_spd_peak {
	struct number_r spd_peak;
};

struct MapData_course {
	struct number_r course;
};

struct MapData_dist {
	struct number_r dist;
};

struct MapData {
	struct number_r lat;
	struct number_r lon;
	struct MapData_alt alt;
	bool alt_present;
	struct MapData_spd_avg spd_avg;
	bool spd_avg_present;
	struct MapData_spd_peak spd_peak;
	bool spd_peak_present;
	struct MapData_course course;
	bool course_present;
	struct MapData_dist dist;
	bool dist_present;
};

#ifdef __cplusplus
}
#endif

#endif /* DASH_CBORS_TYPES_H__ */
