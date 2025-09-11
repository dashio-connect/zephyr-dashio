/*
 * Copyright (c) 2025 DashIO Connect LTD\n\nSPDX-License-Identifier: Apache-2.0
 *
 * Generated using zcbor version 0.9.1
 * https://github.com/NordicSemiconductor/zcbor
 * Generated with a --default-max-qty of 3
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "zcbor_decode.h"
#include "dashio_cbors_decode.h"
#include "zcbor_print.h"

#if DEFAULT_MAX_QTY != 3
#error "The type file was generated with a different default_max_qty than this file"
#endif

#define log_result(state, result, func) do { \
	if (!result) { \
		zcbor_trace_file(state); \
		zcbor_log("%s error: %s\r\n", func, zcbor_error_str(zcbor_peek_error(state))); \
	} else { \
		zcbor_log("%s success\r\n", func); \
	} \
} while(0)

static bool decode_repeated_LogData_lines_tstr0_63(zcbor_state_t *state, struct zcbor_string *result);
static bool decode_number(zcbor_state_t *state, struct number_r *result);
static bool decode_repeated_TimegraphData_float_val(zcbor_state_t *state, struct TimegraphData_float_val *result);
static bool decode_repeated_TimegraphData_bool_char(zcbor_state_t *state, struct TimegraphData_bool_char *result);
static bool decode_repeated_TimegraphData_array_data(zcbor_state_t *state, struct TimegraphData_array_data *result);
static bool decode_repeated_MapData_alt(zcbor_state_t *state, struct MapData_alt *result);
static bool decode_repeated_MapData_spd_avg(zcbor_state_t *state, struct MapData_spd_avg *result);
static bool decode_repeated_MapData_spd_peak(zcbor_state_t *state, struct MapData_spd_peak *result);
static bool decode_repeated_MapData_course(zcbor_state_t *state, struct MapData_course *result);
static bool decode_repeated_MapData_dist(zcbor_state_t *state, struct MapData_dist *result);
static bool decode_MapTrack(zcbor_state_t *state, struct MapTrack *result);
static bool decode_TimegraphLine(zcbor_state_t *state, struct TimegraphLine *result);
static bool decode_LogData(zcbor_state_t *state, struct LogData *result);
static bool decode_MapData(zcbor_state_t *state, struct MapData *result);
static bool decode_TimegraphData(zcbor_state_t *state, struct TimegraphData *result);


static bool decode_repeated_LogData_lines_tstr0_63(
		zcbor_state_t *state, struct zcbor_string *result)
{
	zcbor_log("%s\r\n", __func__);

	bool res = (((zcbor_tstr_decode(state, (&(*result))))
	&& ((((*result).len >= 0)
	&& ((*result).len <= 63)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_number(
		zcbor_state_t *state, struct number_r *result)
{
	zcbor_log("%s\r\n", __func__);
	bool int_res;

	bool res = (((zcbor_union_start_code(state) && (int_res = ((((zcbor_int32_decode(state, (&(*result).Int)))) && (((*result).number_choice = number_int_c), true))
	|| (((zcbor_float_decode(state, (&(*result).Float)))) && (((*result).number_choice = number_float_c), true))), zcbor_union_end_code(state), int_res))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_repeated_TimegraphData_float_val(
		zcbor_state_t *state, struct TimegraphData_float_val *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"float_val", tmp_str.len = sizeof("float_val") - 1, &tmp_str)))))
	&& (decode_number(state, (&(*result).float_val)))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_repeated_TimegraphData_bool_char(
		zcbor_state_t *state, struct TimegraphData_bool_char *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"bool_char", tmp_str.len = sizeof("bool_char") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).bool_char)))
	&& ((((*result).bool_char.len == 1)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_repeated_TimegraphData_array_data(
		zcbor_state_t *state, struct TimegraphData_array_data *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"array_data", tmp_str.len = sizeof("array_data") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).array_data)))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_repeated_MapData_alt(
		zcbor_state_t *state, struct MapData_alt *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"alt", tmp_str.len = sizeof("alt") - 1, &tmp_str)))))
	&& (decode_number(state, (&(*result).alt)))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_repeated_MapData_spd_avg(
		zcbor_state_t *state, struct MapData_spd_avg *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"spd_avg", tmp_str.len = sizeof("spd_avg") - 1, &tmp_str)))))
	&& (decode_number(state, (&(*result).spd_avg)))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_repeated_MapData_spd_peak(
		zcbor_state_t *state, struct MapData_spd_peak *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"spd_peak", tmp_str.len = sizeof("spd_peak") - 1, &tmp_str)))))
	&& (decode_number(state, (&(*result).spd_peak)))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_repeated_MapData_course(
		zcbor_state_t *state, struct MapData_course *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"course", tmp_str.len = sizeof("course") - 1, &tmp_str)))))
	&& (decode_number(state, (&(*result).course)))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_repeated_MapData_dist(
		zcbor_state_t *state, struct MapData_dist *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"dist", tmp_str.len = sizeof("dist") - 1, &tmp_str)))))
	&& (decode_number(state, (&(*result).dist)))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_MapTrack(
		zcbor_state_t *state, struct MapTrack *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = (((zcbor_map_start_decode(state) && (((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"track_id", tmp_str.len = sizeof("track_id") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).track_id)))
	&& ((((*result).track_id.len >= 0)
	&& ((*result).track_id.len <= 31)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"track_name", tmp_str.len = sizeof("track_name") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).track_name)))
	&& ((((*result).track_name.len >= 0)
	&& ((*result).track_name.len <= 31)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"color", tmp_str.len = sizeof("color") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).color)))
	&& ((((*result).color.len >= 0)
	&& ((*result).color.len <= 15)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)))) || (zcbor_list_map_end_force_decode(state), false)) && zcbor_map_end_decode(state))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_TimegraphLine(
		zcbor_state_t *state, struct TimegraphLine *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = (((zcbor_map_start_decode(state) && (((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"line_id", tmp_str.len = sizeof("line_id") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).line_id)))
	&& ((((*result).line_id.len >= 0)
	&& ((*result).line_id.len <= 31)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"line_name", tmp_str.len = sizeof("line_name") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).line_name)))
	&& ((((*result).line_name.len >= 0)
	&& ((*result).line_name.len <= 100)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"line_type", tmp_str.len = sizeof("line_type") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).line_type)))
	&& ((((*result).line_type.len >= 0)
	&& ((*result).line_type.len <= 7)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"color", tmp_str.len = sizeof("color") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).color)))
	&& ((((*result).color.len >= 0)
	&& ((*result).color.len <= 15)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"axis", tmp_str.len = sizeof("axis") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).axis)))
	&& ((((*result).axis.len == 1)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)))) || (zcbor_list_map_end_force_decode(state), false)) && zcbor_map_end_decode(state))));

	log_result(state, res, __func__);
	return res;
}

static bool decode_LogData(
		zcbor_state_t *state, struct LogData *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = (((zcbor_map_start_decode(state) && (((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"color", tmp_str.len = sizeof("color") - 1, &tmp_str)))))
	&& (zcbor_tstr_decode(state, (&(*result).color)))
	&& ((((*result).color.len >= 0)
	&& ((*result).color.len <= 15)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"lines", tmp_str.len = sizeof("lines") - 1, &tmp_str)))))
	&& (zcbor_list_start_decode(state) && ((zcbor_multi_decode(0, 3, &(*result).tstr0_63_count, (zcbor_decoder_t *)decode_repeated_LogData_lines_tstr0_63, state, (*&(*result).tstr0_63), sizeof(struct zcbor_string))) || (zcbor_list_map_end_force_decode(state), false)) && zcbor_list_end_decode(state)))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"line_count", tmp_str.len = sizeof("line_count") - 1, &tmp_str)))))
	&& (zcbor_uint32_decode(state, (&(*result).line_count)))
	&& ((((*result).line_count <= UINT8_MAX)) || (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)))) || (zcbor_list_map_end_force_decode(state), false)) && zcbor_map_end_decode(state))));

	if (false) {
		/* For testing that the types of the arguments are correct.
		 * A compiler error here means a bug in zcbor.
		 */
		decode_repeated_LogData_lines_tstr0_63(state, (*&(*result).tstr0_63));
	}

	log_result(state, res, __func__);
	return res;
}

static bool decode_MapData(
		zcbor_state_t *state, struct MapData *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = (((zcbor_map_start_decode(state) && (((((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"lat", tmp_str.len = sizeof("lat") - 1, &tmp_str)))))
	&& (decode_number(state, (&(*result).lat))))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"lon", tmp_str.len = sizeof("lon") - 1, &tmp_str)))))
	&& (decode_number(state, (&(*result).lon))))
	&& zcbor_present_decode(&((*result).alt_present), (zcbor_decoder_t *)decode_repeated_MapData_alt, state, (&(*result).alt))
	&& zcbor_present_decode(&((*result).spd_avg_present), (zcbor_decoder_t *)decode_repeated_MapData_spd_avg, state, (&(*result).spd_avg))
	&& zcbor_present_decode(&((*result).spd_peak_present), (zcbor_decoder_t *)decode_repeated_MapData_spd_peak, state, (&(*result).spd_peak))
	&& zcbor_present_decode(&((*result).course_present), (zcbor_decoder_t *)decode_repeated_MapData_course, state, (&(*result).course))
	&& zcbor_present_decode(&((*result).dist_present), (zcbor_decoder_t *)decode_repeated_MapData_dist, state, (&(*result).dist))) || (zcbor_list_map_end_force_decode(state), false)) && zcbor_map_end_decode(state))));

	if (false) {
		/* For testing that the types of the arguments are correct.
		 * A compiler error here means a bug in zcbor.
		 */
		decode_repeated_MapData_alt(state, (&(*result).alt));
		decode_repeated_MapData_spd_avg(state, (&(*result).spd_avg));
		decode_repeated_MapData_spd_peak(state, (&(*result).spd_peak));
		decode_repeated_MapData_course(state, (&(*result).course));
		decode_repeated_MapData_dist(state, (&(*result).dist));
	}

	log_result(state, res, __func__);
	return res;
}

static bool decode_TimegraphData(
		zcbor_state_t *state, struct TimegraphData *result)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = (((zcbor_map_start_decode(state) && ((zcbor_present_decode(&((*result).float_val_present), (zcbor_decoder_t *)decode_repeated_TimegraphData_float_val, state, (&(*result).float_val))
	&& zcbor_present_decode(&((*result).bool_char_present), (zcbor_decoder_t *)decode_repeated_TimegraphData_bool_char, state, (&(*result).bool_char))
	&& zcbor_present_decode(&((*result).array_data_present), (zcbor_decoder_t *)decode_repeated_TimegraphData_array_data, state, (&(*result).array_data))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"is_bool", tmp_str.len = sizeof("is_bool") - 1, &tmp_str)))))
	&& (zcbor_bool_decode(state, (&(*result).is_bool))))
	&& (((zcbor_tstr_expect(state, ((tmp_str.value = (uint8_t *)"is_array", tmp_str.len = sizeof("is_array") - 1, &tmp_str)))))
	&& (zcbor_bool_decode(state, (&(*result).is_array))))) || (zcbor_list_map_end_force_decode(state), false)) && zcbor_map_end_decode(state))));

	if (false) {
		/* For testing that the types of the arguments are correct.
		 * A compiler error here means a bug in zcbor.
		 */
		decode_repeated_TimegraphData_float_val(state, (&(*result).float_val));
		decode_repeated_TimegraphData_bool_char(state, (&(*result).bool_char));
		decode_repeated_TimegraphData_array_data(state, (&(*result).array_data));
	}

	log_result(state, res, __func__);
	return res;
}



int cbor_decode_TimegraphData(
		const uint8_t *payload, size_t payload_len,
		struct TimegraphData *result,
		size_t *payload_len_out)
{
	zcbor_state_t states[4];

	return zcbor_entry_function(payload, payload_len, (void *)result, payload_len_out, states,
		(zcbor_decoder_t *)decode_TimegraphData, sizeof(states) / sizeof(zcbor_state_t), 1);
}


int cbor_decode_MapData(
		const uint8_t *payload, size_t payload_len,
		struct MapData *result,
		size_t *payload_len_out)
{
	zcbor_state_t states[4];

	return zcbor_entry_function(payload, payload_len, (void *)result, payload_len_out, states,
		(zcbor_decoder_t *)decode_MapData, sizeof(states) / sizeof(zcbor_state_t), 1);
}


int cbor_decode_LogData(
		const uint8_t *payload, size_t payload_len,
		struct LogData *result,
		size_t *payload_len_out)
{
	zcbor_state_t states[4];

	return zcbor_entry_function(payload, payload_len, (void *)result, payload_len_out, states,
		(zcbor_decoder_t *)decode_LogData, sizeof(states) / sizeof(zcbor_state_t), 1);
}


int cbor_decode_TimegraphLine(
		const uint8_t *payload, size_t payload_len,
		struct TimegraphLine *result,
		size_t *payload_len_out)
{
	zcbor_state_t states[3];

	return zcbor_entry_function(payload, payload_len, (void *)result, payload_len_out, states,
		(zcbor_decoder_t *)decode_TimegraphLine, sizeof(states) / sizeof(zcbor_state_t), 1);
}


int cbor_decode_MapTrack(
		const uint8_t *payload, size_t payload_len,
		struct MapTrack *result,
		size_t *payload_len_out)
{
	zcbor_state_t states[3];

	return zcbor_entry_function(payload, payload_len, (void *)result, payload_len_out, states,
		(zcbor_decoder_t *)decode_MapTrack, sizeof(states) / sizeof(zcbor_state_t), 1);
}
