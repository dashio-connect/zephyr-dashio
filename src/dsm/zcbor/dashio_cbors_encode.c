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
#include "zcbor_encode.h"
#include "dashio_cbors_encode.h"
#include "zcbor_print.h"

#if DEFAULT_MAX_QTY != 3
#error "The type file was generated with a different default_max_qty than this file"
#endif

#define log_result(state, result, func)                                                            \
	do {                                                                                       \
		if (!result) {                                                                     \
			zcbor_trace_file(state);                                                   \
			zcbor_log("%s error: %s\r\n", func,                                        \
				  zcbor_error_str(zcbor_peek_error(state)));                       \
		} else {                                                                           \
			zcbor_log("%s success\r\n", func);                                         \
		}                                                                                  \
	} while (0)

static bool encode_repeated_LogData_lines_tstr0_63(zcbor_state_t *state,
						   const struct zcbor_string *input);
static bool encode_number(zcbor_state_t *state, const struct number_r *input);
static bool encode_repeated_TimegraphData_float_val(zcbor_state_t *state,
						    const struct TimegraphData_float_val *input);
static bool encode_repeated_TimegraphData_bool_char(zcbor_state_t *state,
						    const struct TimegraphData_bool_char *input);
static bool encode_repeated_TimegraphData_array_data(zcbor_state_t *state,
						     const struct TimegraphData_array_data *input);
static bool encode_repeated_MapData_alt(zcbor_state_t *state, const struct MapData_alt *input);
static bool encode_repeated_MapData_spd_avg(zcbor_state_t *state,
					    const struct MapData_spd_avg *input);
static bool encode_repeated_MapData_spd_peak(zcbor_state_t *state,
					     const struct MapData_spd_peak *input);
static bool encode_repeated_MapData_course(zcbor_state_t *state,
					   const struct MapData_course *input);
static bool encode_repeated_MapData_dist(zcbor_state_t *state, const struct MapData_dist *input);
static bool encode_MapTrack(zcbor_state_t *state, const struct MapTrack *input);
static bool encode_TimegraphLine(zcbor_state_t *state, const struct TimegraphLine *input);
static bool encode_LogData(zcbor_state_t *state, const struct LogData *input);
static bool encode_MapData(zcbor_state_t *state, const struct MapData *input);
static bool encode_TimegraphData(zcbor_state_t *state, const struct TimegraphData *input);

static bool encode_repeated_LogData_lines_tstr0_63(zcbor_state_t *state,
						   const struct zcbor_string *input)
{
	zcbor_log("%s\r\n", __func__);

	bool res = ((((((*input).len >= 0) && ((*input).len <= 63)) ||
		      (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		     (zcbor_tstr_encode(state, (&(*input))))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_number(zcbor_state_t *state, const struct number_r *input)
{
	zcbor_log("%s\r\n", __func__);

	bool res = (((((*input).number_choice == number_int_c)
			      ? ((zcbor_int32_encode(state, (&(*input).Int))))
			      : (((*input).number_choice == number_float_c)
					 ? ((zcbor_float64_encode(state, (&(*input).Float))))
					 : false))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_repeated_TimegraphData_float_val(zcbor_state_t *state,
						    const struct TimegraphData_float_val *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((
		((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"float_val",
					     tmp_str.len = sizeof("float_val") - 1, &tmp_str))))) &&
		(encode_number(state, (&(*input).float_val)))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_repeated_TimegraphData_bool_char(zcbor_state_t *state,
						    const struct TimegraphData_bool_char *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((
		((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"bool_char",
					     tmp_str.len = sizeof("bool_char") - 1, &tmp_str))))) &&
		((((*input).bool_char.len == 1)) ||
		 (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		(zcbor_tstr_encode(state, (&(*input).bool_char)))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_repeated_TimegraphData_array_data(zcbor_state_t *state,
						     const struct TimegraphData_array_data *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_encode(state,
					 ((tmp_str.value = (uint8_t *)"array_data",
					   tmp_str.len = sizeof("array_data") - 1, &tmp_str))))) &&
		     (zcbor_tstr_encode(state, (&(*input).array_data)))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_repeated_MapData_alt(zcbor_state_t *state, const struct MapData_alt *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"alt",
						  tmp_str.len = sizeof("alt") - 1, &tmp_str))))) &&
		     (encode_number(state, (&(*input).alt)))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_repeated_MapData_spd_avg(zcbor_state_t *state,
					    const struct MapData_spd_avg *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res =
		((((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"spd_avg",
					       tmp_str.len = sizeof("spd_avg") - 1, &tmp_str))))) &&
		  (encode_number(state, (&(*input).spd_avg)))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_repeated_MapData_spd_peak(zcbor_state_t *state,
					     const struct MapData_spd_peak *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((
		((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"spd_peak",
					     tmp_str.len = sizeof("spd_peak") - 1, &tmp_str))))) &&
		(encode_number(state, (&(*input).spd_peak)))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_repeated_MapData_course(zcbor_state_t *state, const struct MapData_course *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res =
		((((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"course",
					       tmp_str.len = sizeof("course") - 1, &tmp_str))))) &&
		  (encode_number(state, (&(*input).course)))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_repeated_MapData_dist(zcbor_state_t *state, const struct MapData_dist *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"dist",
						  tmp_str.len = sizeof("dist") - 1, &tmp_str))))) &&
		     (encode_number(state, (&(*input).dist)))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_MapTrack(zcbor_state_t *state, const struct MapTrack *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((
		(zcbor_map_start_encode(state, 3) &&
		 (((((zcbor_tstr_encode(state,
					((tmp_str.value = (uint8_t *)"track_id",
					  tmp_str.len = sizeof("track_id") - 1, &tmp_str))))) &&
		    ((((*input).track_id.len >= 0) && ((*input).track_id.len <= 31)) ||
		     (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		    (zcbor_tstr_encode(state, (&(*input).track_id)))) &&
		   (((zcbor_tstr_encode(
			    state, ((tmp_str.value = (uint8_t *)"track_name",
				     tmp_str.len = sizeof("track_name") - 1, &tmp_str))))) &&
		    ((((*input).track_name.len >= 0) && ((*input).track_name.len <= 31)) ||
		     (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		    (zcbor_tstr_encode(state, (&(*input).track_name)))) &&
		   (((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"color",
						 tmp_str.len = sizeof("color") - 1, &tmp_str))))) &&
		    ((((*input).color.len >= 0) && ((*input).color.len <= 15)) ||
		     (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		    (zcbor_tstr_encode(state, (&(*input).color))))) ||
		  (zcbor_list_map_end_force_encode(state), false)) &&
		 zcbor_map_end_encode(state, 3))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_TimegraphLine(zcbor_state_t *state, const struct TimegraphLine *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = (((
		zcbor_map_start_encode(state, 5) &&
		(((((zcbor_tstr_encode(state,
				       ((tmp_str.value = (uint8_t *)"line_id",
					 tmp_str.len = sizeof("line_id") - 1, &tmp_str))))) &&
		   ((((*input).line_id.len >= 0) && ((*input).line_id.len <= 31)) ||
		    (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		   (zcbor_tstr_encode(state, (&(*input).line_id)))) &&
		  (((zcbor_tstr_encode(state,
				       ((tmp_str.value = (uint8_t *)"line_name",
					 tmp_str.len = sizeof("line_name") - 1, &tmp_str))))) &&
		   ((((*input).line_name.len >= 0) && ((*input).line_name.len <= 100)) ||
		    (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		   (zcbor_tstr_encode(state, (&(*input).line_name)))) &&
		  (((zcbor_tstr_encode(state,
				       ((tmp_str.value = (uint8_t *)"line_type",
					 tmp_str.len = sizeof("line_type") - 1, &tmp_str))))) &&
		   ((((*input).line_type.len >= 0) && ((*input).line_type.len <= 7)) ||
		    (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		   (zcbor_tstr_encode(state, (&(*input).line_type)))) &&
		  (((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"color",
						tmp_str.len = sizeof("color") - 1, &tmp_str))))) &&
		   ((((*input).color.len >= 0) && ((*input).color.len <= 15)) ||
		    (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		   (zcbor_tstr_encode(state, (&(*input).color)))) &&
		  (((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"axis",
						tmp_str.len = sizeof("axis") - 1, &tmp_str))))) &&
		   ((((*input).axis.len == 1)) ||
		    (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		   (zcbor_tstr_encode(state, (&(*input).axis))))) ||
		 (zcbor_list_map_end_force_encode(state), false)) &&
		zcbor_map_end_encode(state, 5))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_LogData(zcbor_state_t *state, const struct LogData *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((
		(zcbor_map_start_encode(state, 3) &&
		 (((((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"color",
						 tmp_str.len = sizeof("color") - 1, &tmp_str))))) &&
		    ((((*input).color.len >= 0) && ((*input).color.len <= 15)) ||
		     (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		    (zcbor_tstr_encode(state, (&(*input).color)))) &&
		   (((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"lines",
						 tmp_str.len = sizeof("lines") - 1, &tmp_str))))) &&
		    (zcbor_list_start_encode(state, 3) &&
		     ((zcbor_multi_encode_minmax(
			      0, 3, &(*input).tstr0_63_count,
			      (zcbor_encoder_t *)encode_repeated_LogData_lines_tstr0_63, state,
			      (*&(*input).tstr0_63), sizeof(struct zcbor_string))) ||
		      (zcbor_list_map_end_force_encode(state), false)) &&
		     zcbor_list_end_encode(state, 3))) &&
		   (((zcbor_tstr_encode(state,
					((tmp_str.value = (uint8_t *)"line_count",
					  tmp_str.len = sizeof("line_count") - 1, &tmp_str))))) &&
		    ((((*input).line_count <= UINT8_MAX)) ||
		     (zcbor_error(state, ZCBOR_ERR_WRONG_RANGE), false)) &&
		    (zcbor_uint32_encode(state, (&(*input).line_count))))) ||
		  (zcbor_list_map_end_force_encode(state), false)) &&
		 zcbor_map_end_encode(state, 3))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_MapData(zcbor_state_t *state, const struct MapData *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = ((
		(zcbor_map_start_encode(state, 7) &&
		 (((((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"lat",
						 tmp_str.len = sizeof("lat") - 1, &tmp_str))))) &&
		    (encode_number(state, (&(*input).lat)))) &&
		   (((zcbor_tstr_encode(state, ((tmp_str.value = (uint8_t *)"lon",
						 tmp_str.len = sizeof("lon") - 1, &tmp_str))))) &&
		    (encode_number(state, (&(*input).lon)))) &&
		   (!(*input).alt_present || encode_repeated_MapData_alt(state, (&(*input).alt))) &&
		   (!(*input).spd_avg_present ||
		    encode_repeated_MapData_spd_avg(state, (&(*input).spd_avg))) &&
		   (!(*input).spd_peak_present ||
		    encode_repeated_MapData_spd_peak(state, (&(*input).spd_peak))) &&
		   (!(*input).course_present ||
		    encode_repeated_MapData_course(state, (&(*input).course))) &&
		   (!(*input).dist_present ||
		    encode_repeated_MapData_dist(state, (&(*input).dist)))) ||
		  (zcbor_list_map_end_force_encode(state), false)) &&
		 zcbor_map_end_encode(state, 7))));

	log_result(state, res, __func__);
	return res;
}

static bool encode_TimegraphData(zcbor_state_t *state, const struct TimegraphData *input)
{
	zcbor_log("%s\r\n", __func__);
	struct zcbor_string tmp_str;

	bool res = (((zcbor_map_start_encode(state, 5) &&
		      (((!(*input).float_val_present ||
			 encode_repeated_TimegraphData_float_val(state, (&(*input).float_val))) &&
			(!(*input).bool_char_present ||
			 encode_repeated_TimegraphData_bool_char(state, (&(*input).bool_char))) &&
			(!(*input).array_data_present ||
			 encode_repeated_TimegraphData_array_data(state, (&(*input).array_data))) &&
			(((zcbor_tstr_encode(state,
					     ((tmp_str.value = (uint8_t *)"is_bool",
					       tmp_str.len = sizeof("is_bool") - 1, &tmp_str))))) &&
			 (zcbor_bool_encode(state, (&(*input).is_bool)))) &&
			(((zcbor_tstr_encode(
				 state, ((tmp_str.value = (uint8_t *)"is_array",
					  tmp_str.len = sizeof("is_array") - 1, &tmp_str))))) &&
			 (zcbor_bool_encode(state, (&(*input).is_array))))) ||
		       (zcbor_list_map_end_force_encode(state), false)) &&
		      zcbor_map_end_encode(state, 5))));

	log_result(state, res, __func__);
	return res;
}

int cbor_encode_TimegraphData(uint8_t *payload, size_t payload_len,
			      const struct TimegraphData *input, size_t *payload_len_out)
{
	zcbor_state_t states[4];

	return zcbor_entry_function(payload, payload_len, (void *)input, payload_len_out, states,
				    (zcbor_decoder_t *)encode_TimegraphData,
				    sizeof(states) / sizeof(zcbor_state_t), 1);
}

int cbor_encode_MapData(uint8_t *payload, size_t payload_len, const struct MapData *input,
			size_t *payload_len_out)
{
	zcbor_state_t states[4];

	return zcbor_entry_function(payload, payload_len, (void *)input, payload_len_out, states,
				    (zcbor_decoder_t *)encode_MapData,
				    sizeof(states) / sizeof(zcbor_state_t), 1);
}

int cbor_encode_LogData(uint8_t *payload, size_t payload_len, const struct LogData *input,
			size_t *payload_len_out)
{
	zcbor_state_t states[4];

	return zcbor_entry_function(payload, payload_len, (void *)input, payload_len_out, states,
				    (zcbor_decoder_t *)encode_LogData,
				    sizeof(states) / sizeof(zcbor_state_t), 1);
}

int cbor_encode_TimegraphLine(uint8_t *payload, size_t payload_len,
			      const struct TimegraphLine *input, size_t *payload_len_out)
{
	zcbor_state_t states[3];

	return zcbor_entry_function(payload, payload_len, (void *)input, payload_len_out, states,
				    (zcbor_decoder_t *)encode_TimegraphLine,
				    sizeof(states) / sizeof(zcbor_state_t), 1);
}

int cbor_encode_MapTrack(uint8_t *payload, size_t payload_len, const struct MapTrack *input,
			 size_t *payload_len_out)
{
	zcbor_state_t states[3];

	return zcbor_entry_function(payload, payload_len, (void *)input, payload_len_out, states,
				    (zcbor_decoder_t *)encode_MapTrack,
				    sizeof(states) / sizeof(zcbor_state_t), 1);
}
