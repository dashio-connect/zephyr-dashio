/*
 * Copyright (c) 2025 DashIO Connect LTD\n\nSPDX-License-Identifier: Apache-2.0
 *
 * Generated using zcbor version 0.9.1
 * https://github.com/NordicSemiconductor/zcbor
 * Generated with a --default-max-qty of 3
 */

#ifndef DASHIO_CBORS_DECODE_H__
#define DASHIO_CBORS_DECODE_H__

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "dashio_cbors_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#if DEFAULT_MAX_QTY != 3
#error "The type file was generated with a different default_max_qty than this file"
#endif


int cbor_decode_TimegraphData(
		const uint8_t *payload, size_t payload_len,
		struct TimegraphData *result,
		size_t *payload_len_out);


int cbor_decode_MapData(
		const uint8_t *payload, size_t payload_len,
		struct MapData *result,
		size_t *payload_len_out);


int cbor_decode_LogData(
		const uint8_t *payload, size_t payload_len,
		struct LogData *result,
		size_t *payload_len_out);


int cbor_decode_TimegraphLine(
		const uint8_t *payload, size_t payload_len,
		struct TimegraphLine *result,
		size_t *payload_len_out);


int cbor_decode_MapTrack(
		const uint8_t *payload, size_t payload_len,
		struct MapTrack *result,
		size_t *payload_len_out);


#ifdef __cplusplus
}
#endif

#endif /* DASHIO_CBORS_DECODE_H__ */
