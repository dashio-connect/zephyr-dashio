/*
 * Copyright (c) 2025 DashIO Connect LTD\n\nSPDX-License-Identifier: Apache-2.0
 *
 * Generated using zcbor version 0.9.1
 * https://github.com/NordicSemiconductor/zcbor
 * Generated with a --default-max-qty of 3
 */

#ifndef DASHIO_CBORS_ENCODE_H__
#define DASHIO_CBORS_ENCODE_H__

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


int cbor_encode_TimegraphData(
		uint8_t *payload, size_t payload_len,
		const struct TimegraphData *input,
		size_t *payload_len_out);


int cbor_encode_MapData(
		uint8_t *payload, size_t payload_len,
		const struct MapData *input,
		size_t *payload_len_out);


int cbor_encode_LogData(
		uint8_t *payload, size_t payload_len,
		const struct LogData *input,
		size_t *payload_len_out);


int cbor_encode_TimegraphLine(
		uint8_t *payload, size_t payload_len,
		const struct TimegraphLine *input,
		size_t *payload_len_out);


int cbor_encode_MapTrack(
		uint8_t *payload, size_t payload_len,
		const struct MapTrack *input,
		size_t *payload_len_out);


#ifdef __cplusplus
}
#endif

#endif /* DASHIO_CBORS_ENCODE_H__ */
