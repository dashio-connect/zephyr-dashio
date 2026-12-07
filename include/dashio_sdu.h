/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DASHIO_SDU_H
#define DASHIO_SDU_H

/*
 * Store Data Update (SDU): the DATA SDU messages that upload the storage manager's time series to
 * the Dash server. The request types and limits are from DashIO's earlier embedded library's
 * dashio_data_manager.h and dashioDefines.h, which the storage manager was written against.
 */

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/data/json.h>
#include <dashio_internals.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DASHIO_MAX_TGRPH_CONTROLS  CONFIG_DASHIO_DSM_MAX_TIME_GRAPHS
#define DASHIO_MAX_LINES_PER_TGRPH CONFIG_DASHIO_DSM_MAX_LINES_PER_TIME_GRAPH

#define DASHIO_MAX_MAP_CONTROLS 1
#define DASHIO_MAX_LOG_CONTROLS CONFIG_DASHIO_DSM_MAX_EVENT_LOGS

/* The storage manager's names for this library's data error codes and message sender */
typedef dashio_data_error_code_t dashio_ddm_error_code_t;
/* Sends an SDU UPDATE. True if the transport will say when it's published (dsm_sdu_published()) */
typedef bool (*send_callback_t)(const char *message, const dashio_connection_t *dash_connection);

/* ─── Sub-element: line or track ─────────────────────────────── */
typedef struct dashio_ddm_sdu_list_element {
	char *id;      /* required */
	bool sendInfo; /* optional - send metadata + all data */
	int64_t ts;    /* optional - send since timestamp */
} dashio_ddm_sdu_list_element_t;

static const struct json_obj_descr dashio_ddm_sdu_list_element_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_sdu_list_element, id, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_sdu_list_element, sendInfo, JSON_TOK_TRUE),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_sdu_list_element, ts, JSON_TOK_NUMBER),
};

/* ─── tgrph control entry ────────────────────────────────────── */
typedef struct dashio_ddm_sdu_tgrph_rx {
	char *controlID;
	struct dashio_ddm_sdu_list_element lineList[DASHIO_MAX_LINES_PER_TGRPH];
	size_t lineList_len;
} dashio_ddm_sdu_tgrph_rx_t;

static const struct json_obj_descr dashio_ddm_sdu_tgrph_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_sdu_tgrph_rx, controlID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_OBJ_ARRAY(
		struct dashio_ddm_sdu_tgrph_rx, lineList, DASHIO_MAX_LINES_PER_TGRPH, lineList_len,
		dashio_ddm_sdu_list_element_descr, ARRAY_SIZE(dashio_ddm_sdu_list_element_descr)),
};

/* ─── map control entry ──────────────────────────────────────── */
typedef struct dashio_ddm_sdu_map_rx {
	char *controlID;
	struct dashio_ddm_sdu_list_element trackList[DASHIO_MAX_MAP_CONTROLS];
	size_t trackList_len;
} dashio_ddm_sdu_map_rx_t;

static const struct json_obj_descr dashio_ddm_sdu_map_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_sdu_map_rx, controlID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_OBJ_ARRAY(struct dashio_ddm_sdu_map_rx, trackList, DASHIO_MAX_MAP_CONTROLS,
				 trackList_len, dashio_ddm_sdu_list_element_descr,
				 ARRAY_SIZE(dashio_ddm_sdu_list_element_descr)),
};

/* ─── log control entry ──────────────────────────────────────── */
typedef struct dashio_ddm_sdu_log_rx {
	char *controlID; /* required */
	bool sendInfo;   /* optional */
	bool sendAll;    /* optional - the server has none of its entries: send them all */
	int64_t ts;      /* optional */
} dashio_ddm_sdu_log_rx_t;

static const struct json_obj_descr dashio_ddm_sdu_log_rx_descr[] = {
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_sdu_log_rx, controlID, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_sdu_log_rx, sendInfo, JSON_TOK_TRUE),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_sdu_log_rx, sendAll, JSON_TOK_TRUE),
	JSON_OBJ_DESCR_PRIM(struct dashio_ddm_sdu_log_rx, ts, JSON_TOK_NUMBER),
};

/* ─── top level request ──────────────────────────────────────── */
typedef struct dashio_ddm_sdu_request_rx {
	struct dashio_ddm_sdu_tgrph_rx tgrphList[DASHIO_MAX_TGRPH_CONTROLS];
	size_t tgrphList_len;
	struct dashio_ddm_sdu_map_rx mapList[DASHIO_MAX_MAP_CONTROLS];
	size_t mapList_len;
	struct dashio_ddm_sdu_log_rx logList[DASHIO_MAX_LOG_CONTROLS];
	size_t logList_len;
} dashio_ddm_sdu_request_rx_t;

static const struct json_obj_descr dashio_ddm_sdu_request_rx_descr[] = {
	JSON_OBJ_DESCR_OBJ_ARRAY(struct dashio_ddm_sdu_request_rx, tgrphList,
				 DASHIO_MAX_TGRPH_CONTROLS, tgrphList_len,
				 dashio_ddm_sdu_tgrph_rx_descr,
				 ARRAY_SIZE(dashio_ddm_sdu_tgrph_rx_descr)),
	JSON_OBJ_DESCR_OBJ_ARRAY(struct dashio_ddm_sdu_request_rx, mapList, DASHIO_MAX_MAP_CONTROLS,
				 mapList_len, dashio_ddm_sdu_map_rx_descr,
				 ARRAY_SIZE(dashio_ddm_sdu_map_rx_descr)),
	JSON_OBJ_DESCR_OBJ_ARRAY(struct dashio_ddm_sdu_request_rx, logList, DASHIO_MAX_LOG_CONTROLS,
				 logList_len, dashio_ddm_sdu_log_rx_descr,
				 ARRAY_SIZE(dashio_ddm_sdu_log_rx_descr)),
};

/* Erase a flash partition, e.g. to clear the storage manager's NVS */
int erase_nvs_partition(int partition_id);

/* Handlers for DATA SDU messages from the server, in the storage manager */
dashio_ddm_error_code_t ddm_data_sdu_request_handler(const char *json_str,
						     dashio_connection_t *dash_connection);
/* @hash: the UPDATE's hash the server echoes (dash#191), or NULL from a server that doesn't */
dashio_ddm_error_code_t ddm_data_sdu_ack_handler(dashio_connection_t *dash_connection,
						 const char *hash);
dashio_ddm_error_code_t ddm_data_sdu_nack_handler(dashio_connection_t *dash_connection,
						  const char *hash);

/* The UPDATE the send callback said would be reported was published (0), or never will be */
void dsm_sdu_published(int err);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_SDU_H */
