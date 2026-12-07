/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The storage manager: time graph values, event log entries and map points kept in flash, and
 * uploaded to the Dash server. dashio_dsm_port.c connects it to the rest of the library.
 *
 * - Storing: each value is CBOR encoded (dash_cbors.cddl) into an entry stamped with UTC time and
 *   the data ID of its line, track or log (a hash of the device, control and line or track IDs),
 *   and queued by value for the storage manager's thread, which writes it to a ring of NVS items
 *   on the DSM partition. A full ring overwrites its oldest entry.
 * - Uploading (an SDU session): the server's REQUEST gives the newest time it has of each line,
 *   track and log. The thread sends UPDATEs of the entries after those, from the first entry not
 *   yet acknowledged, each acknowledged (ACK) before the next; a NACK or a missed ACK resends it
 *   once. The server applies an UPDATE whose hash matches.
 *
 * Only the thread touches the ring and the session; the rest of the library signals it.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <time.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/clock.h>
#include <dashio_storage_manager.h>
#include <dash_cbors_types.h>
#include <dash_cbors_encode.h>
#include <dash_cbors_decode.h>

LOG_MODULE_REGISTER(dashio_storage_manager, CONFIG_DASHIO_LOG_LEVEL);

#define DSM_METADATA_VERSION 3  /* Raise when struct dsm_metadata changes */
#define DSM_QUEUE_SIZE       10 /* Entries waiting for the thread to write them */
#define DSM_PRIORITY         6

#define MAX_NAME_SIZE       256
#define MAX_COLOR_SIZE      40
#define MAX_CONTROL_ID_SIZE 12
#define MAX_SUB_ID_SIZE     12 /* A line or track ID */
#define MAX_LINE_TYPE_SIZE  12

/* An SDU UPDATE, '\n' included */
#define SDU_PACKET_SIZE CONFIG_DASHIO_DSM_SDU_PACKET_SIZE
/* What an UPDATE ends with after controlInfo's entries: `],"data":[`, `]}`, a tab, the hash, '\n'
 */
#define SDU_TRAILER_LEN (10 + 2 + 1 + 16 + 1)
#define SDU_ACK_TIMEOUT K_SECONDS(10)
/* Over LTE, from sending an UPDATE to the modem publishing it: a slow publish takes 20 s a try */
#define SDU_PUBLISH_TIMEOUT K_SECONDS(90)

/* The ring: NVS ID 0 is the metadata, the entries follow */
#define NVS_ID_METADATA   0
#define DSM_ENTRY_BASE_ID (NVS_ID_METADATA + 1)
#define MAX_NVS_ID        0x7FFF /* About 2 MB: ~1000 hours, or 42 days, before it wraps */
#define MAX_ENTRIES       (MAX_NVS_ID - (DSM_ENTRY_BASE_ID + 1))

/* Data IDs: 32-bit FNV-1a constants in 64-bit arithmetic. Stored in flash: never change them. */
#define FNV_PRIME        16777619
#define FNV_OFFSET_BASIS 2166136261

/* Largest CBOR data in one entry. A 3-line event log, the largest, is about 237 bytes. */
#define DSM_MAX_ENTRY_DATA CONFIG_DASHIO_DSM_MAX_ENTRY_DATA

/* The ring's state, item NVS_ID_METADATA. Its layout is in flash: raise DSM_METADATA_VERSION. */
struct dsm_metadata {
	uint32_t version;
	uint32_t head_index;             /* Next write slot */
	uint32_t last_ack_index;         /* First slot the server hasn't acknowledged */
	uint32_t entry_count;            /* Entries in the ring */
	uint32_t used_bytes;             /* Bytes the entries use */
	time_t newest_timestamp;         /* Entries older than this are refused (clock reset) */
	time_t last_ack_timestamp;       /* The newest entry the server acknowledged */
	bool sequence_break;             /* An unsent entry was overwritten (unused since) */
	time_t sequence_break_timestamp; /* When */
	/*
	 * true if last_ack_index == head_index because an ACK took it there (everything stored is
	 * synced); false if head_index wrapped back onto an unmoved last_ack_index (nothing since
	 * is). The two leave the same indices, so this tells them apart.
	 */
	bool fully_synced;
};

/* An entry: in the save queue, and as an NVS item. Its layout is in flash. */
struct dsm_entry {
	time_t timestamp; /* UTC, seconds */
	uint64_t data_id; /* Its line, track or log: generate_data_id() */
	uint16_t cbor_data_len;
	dashio_dsm_control_type control_type;
	uint8_t cbor_data[];
};

/* An entry with room for the largest data */
union dsm_entry_buf {
	struct dsm_entry entry;
	uint8_t bytes[sizeof(struct dsm_entry) + DSM_MAX_ENTRY_DATA];
};

/*
 * A stored item's place in the UPDATE being built. Each UPDATE's controlInfo lists only the items
 * with data in it (or that it deletes), in the order their first data goes in.
 */
struct sdu_info_slot {
	int16_t idx;    /* Its index in this UPDATE's controlInfo; -1 while it isn't in it */
	bool send_info; /* The server asked for its full info, and hasn't acknowledged it */
	bool full_sent; /* Its full info is in this UPDATE */
};

/* A registered time graph line, map track or event log */
struct dsm_stored {
	dashio_dsm_control_type type;
	char control_id[MAX_CONTROL_ID_SIZE];
	char sub_id[MAX_SUB_ID_SIZE]; /* The line or track ID; empty for a log */
	char name[MAX_NAME_SIZE];
	char line_type[MAX_LINE_TYPE_SIZE];
	char color[MAX_COLOR_SIZE];
	char axis;
	bool replace; /* A map track the server keeps only the latest point of: "action":"replace"
		       */
	uint64_t data_id;
	struct sdu_info_slot info;
};

#define MAX_STORED                                                                                 \
	(DASHIO_MAX_TGRPH_CONTROLS * DASHIO_MAX_LINES_PER_TGRPH + DASHIO_MAX_MAP_CONTROLS +        \
	 DASHIO_MAX_LOG_CONTROLS)

static struct dsm_stored DASHIO_PSRAM_BSS registry[MAX_STORED];
static size_t registry_count;

static const char *const type_names[] = {
	[DASHIO_DSM_TGRPH] = "TGRPH", [DASHIO_DSM_LOG] = "LOG", [DASHIO_DSM_MAP] = "MAP"};

enum sdu_state {
	SDU_SESSION_IDLE,
	SDU_SESSION_WAITING_ACK,
	SDU_SESSION_WAITING_ACK_RETRY, /* The UPDATE has been resent once */
};

static struct {
	enum sdu_state state;
	dashio_ddm_sdu_request_rx_t request; /* The server's REQUEST */
	dashio_connection_t connection;      /* Where the UPDATEs go */
	int64_t scan_timestamp;              /* The oldest time the server is missing */
	uint32_t scan_index;                 /* The next ring slot to read */
	uint32_t packet_start_index; /* scan_index and scan_timestamp at the UPDATE's start, */
	int64_t packet_start_ts;     /* for a resend */
	uint64_t tx_hash;            /* The UPDATE's hash and length, for a resend */
	uint16_t tx_len;
	int64_t packet_end_ts; /* The newest entry in the UPDATE */
	bool awaiting_publish; /* Sent, and the transport hasn't said it's published yet */
} sdu_session;

static struct {
	struct nvs_fs nvs;
	struct dsm_metadata meta;
	struct k_mutex mutex;
} dsm_store;

/* Reported once each, then not again until an upload completes or a value is stored */
static bool loss_reported;
static int64_t lost_timestamp; /* An unsent entry overwritten, for the thread to report */
static bool clock_behind_reported;

static send_callback_t dash_dsm_send_cb;

K_THREAD_STACK_DEFINE(dsm_task_stack_area, CONFIG_DASHIO_DSM_STACK_SIZE);
static struct k_thread dsm_task_thread_data;
static k_tid_t dsm_task_tid;

/* Entries waiting to be written to flash, held by value: no allocation.
 * K_MSGQ_DEFINE(), with its buffer in PSRAM where DASHIO_PSRAM_BSS is.
 */
static char DASHIO_PSRAM_BSS
	__aligned(8) dsm_save_queue_buf[DSM_QUEUE_SIZE * sizeof(union dsm_entry_buf)];
STRUCT_SECTION_ITERABLE(k_msgq, dsm_save_queue) = Z_MSGQ_INITIALIZER(dsm_save_queue,
								     dsm_save_queue_buf,
								     sizeof(union dsm_entry_buf),
								     DSM_QUEUE_SIZE);

/* Given by the connection layer (and the ACK timer), taken by the thread */
static K_SEM_DEFINE(dsm_sdu_sem_request, 0, 1);
static K_SEM_DEFINE(dsm_sdu_sem_ack, 0, 1);
static K_SEM_DEFINE(dsm_sdu_sem_nack, 0, 1);
static K_SEM_DEFINE(dsm_sdu_sem_timeout, 0, 1);
static K_SEM_DEFINE(dsm_sdu_sem_published, 0, 1);

/* The hash an ACK or NACK carried (dash#191), set before its semaphore is given */
struct sdu_reply {
	bool has_hash;
	uint64_t hash;
};
static struct sdu_reply sdu_ack_reply;
static struct sdu_reply sdu_nack_reply;
static atomic_t sdu_published_err;

/* The REQUEST's JSON and connection: written while sdu_request_pending is clear, then the thread's
 * until it clears it
 */
static char DASHIO_PSRAM_BSS sdu_request_json[DASHIO_MAX_JSON_DECODE_LEN];
static dashio_connection_t sdu_pending_connection;
static atomic_t sdu_request_pending = ATOMIC_INIT(0);

/* The UPDATE being sent: header and controlInfo while it's built, the data copied in at the end */
static char DASHIO_PSRAM_BSS tx_buf[SDU_PACKET_SIZE + 1];
/* The UPDATE's data items while it's built */
static char DASHIO_PSRAM_BSS sdu_data_buf[SDU_PACKET_SIZE];
/* One controlInfo entry, after a byte for its comma: the full info of a line with the longest name
 */
static char DASHIO_PSRAM_BSS
	sdu_info_buf[1 + MAX_NAME_SIZE + MAX_COLOR_SIZE + 3 * MAX_CONTROL_ID_SIZE + 128];
/* An entry's data as JSON: a log line is up to 63 characters, about 66 with its quotes and comma */
static char DASHIO_PSRAM_BSS sdu_entry_buf[MAX(512, 64 + 70 * CONFIG_DASHIO_DSM_MAX_LOG_LINES)];
static union dsm_entry_buf DASHIO_PSRAM_BSS sdu_read_buf; /* The entry being read */
static union {
	struct TimegraphData tgd;
	struct MapData md;
	struct LogData ld;
} sdu_decode;

static time_t utc_now(void)
{
	struct timespec ts;

	return (sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) == 0) ? ts.tv_sec : 0;
}

/* ─── Text in a buffer ─────────────────────────────────────────── */

/* Text built in a buffer; len reaches size once anything didn't fit */
struct text {
	char *buf;
	size_t size;
	size_t len;
};

static void text_printf(struct text *t, const char *fmt, ...)
{
	size_t room = (t->len < t->size) ? t->size - t->len : 0;
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(room ? &t->buf[t->len] : NULL, room, fmt, ap);

	va_end(ap);
	t->len = (n < 0) ? t->size : t->len + n;
}

static bool text_ok(const struct text *t)
{
	return t->len < t->size;
}

/* A JSON string, quoted and escaped */
static void text_json_string(struct text *t, const struct zcbor_string *s)
{
	text_printf(t, "\"");
	for (size_t i = 0; i < s->len; i++) {
		uint8_t c = s->value[i];
		const char *esc = (c == '"')    ? "\\\""
				  : (c == '\\') ? "\\\\"
				  : (c == '\n') ? "\\n"
				  : (c == '\r') ? "\\r"
				  : (c == '\t') ? "\\t"
						: NULL;

		if (esc != NULL) {
			text_printf(t, "%s", esc);
		} else if (c < 0x20) {
			text_printf(t, "\\u%04x", c);
		} else {
			text_printf(t, "%c", c);
		}
	}
	text_printf(t, "\"");
}

static bool text_number(struct text *t, const struct number_r *n)
{
	switch (n->number_choice) {
	case number_int_c:
		text_printf(t, "%d", n->Int);
		return true;
	case number_float_c:
		text_printf(t, "%.6f", n->Float);
		return true;
	default:
		return false;
	}
}

/* ─── The registry ─────────────────────────────────────────────── */

/*
 * A data ID: the upper 48 bits the hash of the device and control IDs, the lower 16 the line or
 * track ID's
 */
static uint64_t generate_data_id(const char *control_id, const char *sub_id)
{
	uint64_t control_hash = FNV_OFFSET_BASIS;
	uint64_t sub_hash = FNV_OFFSET_BASIS;

	for (const char *c = dashio_device.device_id; *c; c++) {
		control_hash = (control_hash ^ (uint8_t)*c) * FNV_PRIME;
	}
	control_hash = (control_hash ^ 0xFF) * FNV_PRIME; // Between device and control
	for (const char *c = control_id; c && *c; c++) {
		control_hash = (control_hash ^ (uint8_t)*c) * FNV_PRIME;
	}
	for (const char *c = sub_id; c && *c; c++) {
		sub_hash = (sub_hash ^ (uint8_t)*c) * FNV_PRIME;
	}
	return ((control_hash & 0xFFFFFFFFFFFF) << 16) | (sub_hash & 0xFFFF);
}

/* A registered item by its IDs (sub_id unused for a log) */
static struct dsm_stored *find_stored(dashio_dsm_control_type type, const char *control_id,
				      const char *sub_id)
{
	for (size_t i = 0; i < registry_count; i++) {
		struct dsm_stored *s = &registry[i];

		if (s->type == type && strcmp(s->control_id, control_id) == 0 &&
		    (type == DASHIO_DSM_LOG || strcmp(s->sub_id, sub_id) == 0)) {
			return s;
		}
	}
	return NULL;
}

/* An entry's registered item: its data ID, of its type (any type for a delete marker) */
static struct dsm_stored *find_entry_stored(const struct dsm_entry *entry)
{
	for (size_t i = 0; i < registry_count; i++) {
		struct dsm_stored *s = &registry[i];

		if (s->data_id == entry->data_id &&
		    (entry->control_type == DASHIO_DSM_DELETE || s->type == entry->control_type)) {
			return s;
		}
	}
	return NULL;
}

/* Registered items of a type, of one control if control_id isn't NULL */
static int count_stored(dashio_dsm_control_type type, const char *control_id)
{
	int count = 0;

	for (size_t i = 0; i < registry_count; i++) {
		count += (registry[i].type == type &&
			  (control_id == NULL || strcmp(registry[i].control_id, control_id) == 0));
	}
	return count;
}

/* Whether registry[i] is the first item of its type for its control */
static bool first_of_control(size_t i)
{
	for (size_t k = 0; k < i; k++) {
		if (registry[k].type == registry[i].type &&
		    strcmp(registry[k].control_id, registry[i].control_id) == 0) {
			return false;
		}
	}
	return true;
}

/* Time graphs with lines registered */
static int count_time_graphs(void)
{
	int count = 0;

	for (size_t i = 0; i < registry_count; i++) {
		count += registry[i].type == DASHIO_DSM_TGRPH && first_of_control(i);
	}
	return count;
}

static int add_stored(const struct dsm_stored *item)
{
	if (registry_count >= ARRAY_SIZE(registry)) {
		return -ENOMEM;
	}
	registry[registry_count] = *item;
	registry[registry_count].data_id = generate_data_id(item->control_id, item->sub_id);
	registry_count++;
	LOG_INF("Added %s: %s/%s", type_names[item->type], item->control_id, item->sub_id);
	return 0;
}

int dsm_add_timegraph_line(const char *control_id, const char *line_id, const char *name,
			   const char *type, const char *color, char axis)
{
	struct dsm_stored line = {.type = DASHIO_DSM_TGRPH, .axis = axis};

	if (!control_id || !line_id || !name || !type || !color) {
		return -EINVAL;
	}

	int lines = count_stored(DASHIO_DSM_TGRPH, control_id);

	if (lines == 0 && count_time_graphs() >= DASHIO_MAX_TGRPH_CONTROLS) {
		LOG_ERR("Max tgrph controls reached: %d", DASHIO_MAX_TGRPH_CONTROLS);
		return -ENOMEM;
	}
	if (lines >= DASHIO_MAX_LINES_PER_TGRPH) {
		LOG_ERR("Max lines reached for control %s: %d", control_id,
			DASHIO_MAX_LINES_PER_TGRPH);
		return -ENOMEM;
	}
	strncpy(line.control_id, control_id, sizeof(line.control_id) - 1);
	strncpy(line.sub_id, line_id, sizeof(line.sub_id) - 1);
	strncpy(line.name, name, sizeof(line.name) - 1);
	strncpy(line.line_type, type, sizeof(line.line_type) - 1);
	strncpy(line.color, color, sizeof(line.color) - 1);
	return add_stored(&line);
}

int dsm_add_map_track(const char *control_id, const char *track_id, const char *name,
		      const char *color, bool replace)
{
	struct dsm_stored track = {.type = DASHIO_DSM_MAP, .replace = replace};

	if (!control_id || !track_id || !name || !color) {
		return -EINVAL;
	}
	if (count_stored(DASHIO_DSM_MAP, NULL) >= DASHIO_MAX_MAP_CONTROLS) {
		LOG_ERR("Max map controls reached: %d", DASHIO_MAX_MAP_CONTROLS);
		return -ENOMEM;
	}
	strncpy(track.control_id, control_id, sizeof(track.control_id) - 1);
	strncpy(track.sub_id, track_id, sizeof(track.sub_id) - 1);
	strncpy(track.name, name, sizeof(track.name) - 1);
	strncpy(track.color, color, sizeof(track.color) - 1);
	return add_stored(&track);
}

int dsm_add_log_id(const char *control_id)
{
	struct dsm_stored log = {.type = DASHIO_DSM_LOG};

	if (!control_id) {
		return -EINVAL;
	}
	if (count_stored(DASHIO_DSM_LOG, NULL) >= DASHIO_MAX_LOG_CONTROLS) {
		LOG_ERR("Max log controls reached: %d", DASHIO_MAX_LOG_CONTROLS);
		return -ENOMEM;
	}
	strncpy(log.control_id, control_id, sizeof(log.control_id) - 1);
	return add_stored(&log);
}

bool dsm_is_stored(dashio_dsm_control_type control_type, const char *control_id, const char *sub_id)
{
	return find_stored(control_type, control_id, sub_id) != NULL;
}

/*
 * The SDU REQUEST, asking the server for its newest time of each registered line, track and log:
 * \t<device ID>\tDATA\tSDU\tREQUEST\t{"tgrphList":[{"controlID":..,"lineList":[..]}],
 * "mapList":[{"controlID":..,"trackList":[..]}],"logList":[..]}\n. A type with nothing
 * registered is left out.
 */
int dsm_build_timestamp_request(char *buf, size_t buf_len)
{
	static const struct {
		dashio_dsm_control_type type;
		const char *list;
		const char *sub_list;
	} sections[] = {
		{DASHIO_DSM_TGRPH, "tgrphList", "lineList"},
		{DASHIO_DSM_MAP, "mapList", "trackList"},
		{DASHIO_DSM_LOG, "logList", NULL},
	};
	struct text t = {.buf = buf, .size = buf_len};
	const char *section_sep = "";

	text_printf(&t, "\t%s\tDATA\tSDU\tREQUEST\t{", dashio_device.device_id);
	for (size_t n = 0; n < ARRAY_SIZE(sections); n++) {
		dashio_dsm_control_type type = sections[n].type;
		const char *sep = "";

		if (count_stored(type, NULL) == 0) {
			continue;
		}
		text_printf(&t, "%s\"%s\":[", section_sep, sections[n].list);
		section_sep = ",";
		for (size_t i = 0; i < registry_count; i++) {
			const struct dsm_stored *s = &registry[i];

			if (s->type != type || !first_of_control(i)) {
				continue;
			}
			if (type == DASHIO_DSM_LOG) {
				text_printf(&t, "%s\"%s\"", sep, s->control_id);
				sep = ",";
				continue;
			}
			/* The control once, with all its lines or tracks */
			text_printf(&t, "%s{\"controlID\":\"%s\",\"%s\":[", sep, s->control_id,
				    sections[n].sub_list);
			sep = ",";
			bool first = true;

			for (size_t k = i; k < registry_count; k++) {
				if (registry[k].type == type &&
				    strcmp(registry[k].control_id, s->control_id) == 0) {
					text_printf(&t, "%s\"%s\"", first ? "" : ",",
						    registry[k].sub_id);
					first = false;
				}
			}
			text_printf(&t, "]}");
		}
		text_printf(&t, "]");
	}
	text_printf(&t, "}\n");

	if (!text_ok(&t)) {
		LOG_ERR("dsm_build_timestamp_request: buffer too small");
		return -ENOMEM;
	}
	if (registry_count == 0) {
		LOG_WRN("dsm_build_timestamp_request: no controls registered");
	}
	return (int)t.len;
}

/* ─── The server's REQUEST ─────────────────────────────────────── */

/* What the REQUEST says of one stored item */
struct request_entry {
	int64_t *ts;    /* The server's newest time of it; 0 if it has none */
	bool send_info; /* It hasn't the item's info: send it, and all the data */
	bool send_all;  /* A log with none of its entries */
};

static struct dashio_ddm_sdu_list_element *list_find(struct dashio_ddm_sdu_list_element *list,
						     size_t len, const char *id)
{
	for (size_t i = 0; i < len; i++) {
		if (strcmp(list[i].id, id) == 0) {
			return &list[i];
		}
	}
	return NULL;
}

/* The session's REQUEST's entry for an item; false if it isn't listed */
static bool request_entry(const struct dsm_stored *s, struct request_entry *r)
{
	dashio_ddm_sdu_request_rx_t *req = &sdu_session.request;
	struct dashio_ddm_sdu_list_element *e = NULL;

	*r = (struct request_entry){0};
	switch (s->type) {
	case DASHIO_DSM_TGRPH:
		for (size_t k = 0; e == NULL && k < req->tgrphList_len; k++) {
			if (strcmp(req->tgrphList[k].controlID, s->control_id) == 0) {
				e = list_find(req->tgrphList[k].lineList,
					      req->tgrphList[k].lineList_len, s->sub_id);
			}
		}
		break;
	case DASHIO_DSM_MAP:
		for (size_t k = 0; e == NULL && k < req->mapList_len; k++) {
			if (strcmp(req->mapList[k].controlID, s->control_id) == 0) {
				e = list_find(req->mapList[k].trackList,
					      req->mapList[k].trackList_len, s->sub_id);
			}
		}
		break;
	case DASHIO_DSM_LOG:
		for (size_t k = 0; k < req->logList_len; k++) {
			if (strcmp(req->logList[k].controlID, s->control_id) == 0) {
				r->ts = &req->logList[k].ts;
				r->send_info = req->logList[k].sendInfo;
				r->send_all = req->logList[k].sendAll;
				return true;
			}
		}
		return false;
	default:
		return false;
	}
	if (e == NULL) {
		return false;
	}
	r->ts = &e->ts;
	r->send_info = e->sendInfo;
	return true;
}

/* Every ID present; an entry with neither a time nor sendInfo is the server's bug, logged */
static bool request_valid(const dashio_ddm_sdu_request_rx_t *req)
{
	for (size_t i = 0; i < req->tgrphList_len; i++) {
		if (req->tgrphList[i].controlID == NULL) {
			return false;
		}
		for (size_t j = 0; j < req->tgrphList[i].lineList_len; j++) {
			const struct dashio_ddm_sdu_list_element *e =
				&req->tgrphList[i].lineList[j];

			if (e->id == NULL) {
				return false;
			}
			if (!e->sendInfo && e->ts == 0) {
				/* Left with ts 0: not filtered, and not moving the scan's start */
				LOG_ERR("tgrphList[%zu].lineList[%zu]: missing ts and sendInfo", i,
					j);
			}
		}
	}
	for (size_t i = 0; i < req->mapList_len; i++) {
		if (req->mapList[i].controlID == NULL) {
			return false;
		}
		for (size_t j = 0; j < req->mapList[i].trackList_len; j++) {
			const struct dashio_ddm_sdu_list_element *e = &req->mapList[i].trackList[j];

			if (e->id == NULL) {
				return false;
			}
			if (!e->sendInfo && e->ts == 0) {
				LOG_ERR("mapList[%zu].trackList[%zu]: missing ts and sendInfo", i,
					j);
			}
		}
	}
	for (size_t i = 0; i < req->logList_len; i++) {
		const struct dashio_ddm_sdu_log_rx *log = &req->logList[i];

		if (log->controlID == NULL) {
			return false;
		}
		if (!log->sendInfo && !log->sendAll && log->ts == 0) {
			LOG_ERR("logList[%zu]: missing ts, sendInfo and sendAll", i);
		}
	}
	return true;
}

/* Move the scan's start back to a time the server lacks after (0: everything) */
static void scan_from(int64_t *from, bool everything, int64_t ts)
{
	if (everything) {
		*from = 0;
	} else if (ts > 0 && ts < *from) {
		*from = ts;
	}
}

/* The oldest time the REQUEST lacks anything after; INT64_MAX if it gives none */
static int64_t request_scan_from(const dashio_ddm_sdu_request_rx_t *req)
{
	int64_t from = INT64_MAX;

	for (size_t i = 0; i < req->tgrphList_len; i++) {
		for (size_t j = 0; j < req->tgrphList[i].lineList_len; j++) {
			scan_from(&from, req->tgrphList[i].lineList[j].sendInfo,
				  req->tgrphList[i].lineList[j].ts);
		}
	}
	for (size_t i = 0; i < req->mapList_len; i++) {
		for (size_t j = 0; j < req->mapList[i].trackList_len; j++) {
			scan_from(&from, req->mapList[i].trackList[j].sendInfo,
				  req->mapList[i].trackList[j].ts);
		}
	}
	for (size_t i = 0; i < req->logList_len; i++) {
		scan_from(&from, req->logList[i].sendInfo || req->logList[i].sendAll,
			  req->logList[i].ts);
	}
	return from;
}

/* ─── Messages from the server (the connection layer's thread) ──── */

dashio_ddm_error_code_t ddm_data_sdu_request_handler(const char *json_str,
						     dashio_connection_t *dash_connection)
{
	if (!atomic_cas(&sdu_request_pending, 0, 1)) {
		LOG_ERR("SDU request already pending — dropping request");
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	safe_string_copy(sdu_request_json, sizeof(sdu_request_json), json_str, strlen(json_str));
	sdu_pending_connection = *dash_connection;
	k_sem_give(&dsm_sdu_sem_request);
	return DASHIO_DATA_CONTINUE;
}

/* Signal the thread with the reply's hash, unless it hasn't taken the last one yet */
static dashio_ddm_error_code_t signal_thread(struct k_sem *sem, struct sdu_reply *reply,
					     const char *hash, const char *what)
{
	if (k_sem_count_get(sem) > 0) {
		LOG_ERR("SDU %s already in progress — dropping request", what);
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	char *end = NULL;

	/* The 16 hex digits the UPDATE ended with; anything else counts as no hash */
	reply->has_hash = (hash != NULL) && (strlen(hash) == 16);
	reply->hash = reply->has_hash ? strtoull(hash, &end, 16) : 0;
	reply->has_hash = reply->has_hash && (end != NULL) && (*end == '\0');
	k_sem_give(sem);
	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t ddm_data_sdu_ack_handler(dashio_connection_t *dash_connection,
						 const char *hash)
{
	ARG_UNUSED(dash_connection);
	return signal_thread(&dsm_sdu_sem_ack, &sdu_ack_reply, hash, "ack");
}

dashio_ddm_error_code_t ddm_data_sdu_nack_handler(dashio_connection_t *dash_connection,
						  const char *hash)
{
	ARG_UNUSED(dash_connection);
	return signal_thread(&dsm_sdu_sem_nack, &sdu_nack_reply, hash, "nack");
}

void dsm_sdu_published(int err)
{
	atomic_set(&sdu_published_err, err);
	k_sem_give(&dsm_sdu_sem_published);
}

/* ─── The ring in flash ────────────────────────────────────────── */

static void init_metadata_defaults(void)
{
	dsm_store.meta = (struct dsm_metadata){
		.version = DSM_METADATA_VERSION,
		.fully_synced = true, /* Empty: nothing unsynced */
	};
}

/*
 * Whether loaded metadata fits this build's ring. Metadata from a build with a different
 * MAX_ENTRIES (or corrupted, yet the right size and version) can hold indices out of range, and
 * then a full ring would never be detected.
 */
static bool metadata_is_valid(const struct dsm_metadata *meta)
{
	if (meta->head_index >= MAX_ENTRIES || meta->last_ack_index >= MAX_ENTRIES ||
	    meta->entry_count > MAX_ENTRIES) {
		LOG_WRN("Metadata out of range: head %u, last_ack %u, entries %u (max %u)",
			meta->head_index, meta->last_ack_index, meta->entry_count, MAX_ENTRIES);
		return false;
	}
	return true;
}

static int save_metadata(void)
{
	int rc =
		nvs_write(&dsm_store.nvs, NVS_ID_METADATA, &dsm_store.meta, sizeof(dsm_store.meta));

	if (rc < 0) {
		LOG_ERR("Failed to save metadata: %d", rc);
		return rc;
	}
	return 0;
}

/* Load the metadata, or start an empty ring if it's missing or doesn't fit this build */
static int load_metadata(void)
{
	struct dsm_metadata *meta = &dsm_store.meta;
	ssize_t len = nvs_read(&dsm_store.nvs, NVS_ID_METADATA, meta, sizeof(*meta));

	if (len == sizeof(*meta) && meta->version == DSM_METADATA_VERSION &&
	    metadata_is_valid(meta)) {
		LOG_INF("Loaded metadata v%d: entries=%d, head=%d, last_ack=%d, used_bytes=%d, "
			"newest_ts=%lld, last_ack_ts=%lld",
			meta->version, meta->entry_count, meta->head_index, meta->last_ack_index,
			meta->used_bytes, (long long)meta->newest_timestamp,
			(long long)meta->last_ack_timestamp);
		return 0;
	}
	if (len == -ENOENT) {
		LOG_DBG("No metadata found — initializing defaults");
	} else if (len != sizeof(*meta)) {
		LOG_WRN("Metadata size mismatch (got %zd, expected %zu) — reinitializing", len,
			sizeof(*meta));
	} else if (meta->version != DSM_METADATA_VERSION) {
		LOG_WRN("Metadata version mismatch (got %d, expected %d) — reinitializing",
			meta->version, DSM_METADATA_VERSION);
	}
	init_metadata_defaults();
	return save_metadata();
}

/* Point the NVS file system at the DSM partition */
static int nvs_backend_init(void)
{
	struct nvs_fs *fs = &dsm_store.nvs;
	const struct flash_area *fa;
	struct flash_pages_info info;
	int rc = flash_area_open(NVS_DSM_PARTITION_ID, &fa);

	if (rc) {
		LOG_ERR("Failed to open flash area: %d", rc);
		return rc;
	}
	fs->offset = fa->fa_off;
	fs->flash_device = fa->fa_dev;
	rc = flash_get_page_info_by_offs(fs->flash_device, fs->offset, &info);
	if (rc) {
		LOG_ERR("Failed to get page info: %d", rc);
	} else {
		fs->sector_size = info.size;
		fs->sector_count = fa->fa_size / fs->sector_size;
		if (fs->sector_count < 2) {
			LOG_ERR("NVS needs at least two sectors");
			rc = -EINVAL;
		}
	}
	flash_area_close(fa);
	if (rc == 0) {
		LOG_INF("NVS setup: offset=0x%x, sector_size=%d, sector_count=%d, total_size=%d "
			"bytes",
			(unsigned int)fs->offset, fs->sector_size, fs->sector_count,
			fs->sector_count * fs->sector_size);
	}
	return rc;
}

static int dsm_storage_init(void)
{
	k_mutex_init(&dsm_store.mutex);

	int rc = nvs_mount(&dsm_store.nvs);

	if (rc) {
		LOG_ERR("NVS mount failed: %d", rc);
	}
	rc = load_metadata();
	if (rc) {
		LOG_ERR("Failed to load metadata: %d", rc);
		return rc;
	}
	LOG_INF("Time series storage initialized with %u entries", dsm_store.meta.entry_count);
	return 0;
}

static uint16_t entry_nvs_id(uint32_t index)
{
	return (uint16_t)((index % MAX_ENTRIES) + DSM_ENTRY_BASE_ID);
}

static uint32_t ring_next(uint32_t index)
{
	return (index + 1) % MAX_ENTRIES;
}

/*
 * Make room in a full ring: the oldest entry, at head_index, goes. If the server hadn't
 * acknowledged it, that's data lost: the first unacknowledged entry moves on, and it's reported.
 * Call with the mutex held.
 */
static void evict_oldest(const struct dsm_entry *incoming)
{
	struct dsm_metadata *meta = &dsm_store.meta;
	uint32_t oldest_index = meta->head_index;
	struct dsm_entry oldest;
	int rc = nvs_read(&dsm_store.nvs, entry_nvs_id(oldest_index), &oldest, sizeof(oldest));

	if (rc >= 0) {
		size_t old_size = sizeof(struct dsm_entry) + oldest.cbor_data_len;

		meta->used_bytes = (meta->used_bytes >= old_size) ? meta->used_bytes - old_size : 0;
	}

	/*
	 * last_ack_index == oldest_index both when nothing since the last eviction was acknowledged
	 * and when everything was: fully_synced says which.
	 */
	if (meta->last_ack_index == oldest_index && !meta->fully_synced) {
		meta->last_ack_index = ring_next(oldest_index);
		if (meta->entry_count > 1) {
			struct dsm_entry next;

			if (nvs_read(&dsm_store.nvs, entry_nvs_id(meta->last_ack_index), &next,
				     sizeof(next)) >= 0) {
				meta->last_ack_timestamp = next.timestamp;
			}
		}
		meta->sequence_break = true;
		meta->sequence_break_timestamp = incoming->timestamp;
		LOG_WRN("Evicted un-synced oldest entry — sequence break flagged at ts=%lld",
			(long long)incoming->timestamp);
		if (!loss_reported) {
			loss_reported = true;
			lost_timestamp = (rc >= 0) ? oldest.timestamp : incoming->timestamp;
		}
	} else {
		LOG_DBG("Evicted already-synced oldest entry at index %u", oldest_index);
	}
	meta->entry_count--;
}

/* Write an entry at the head of the ring. Call with the mutex held. */
static int store_entry_locked(struct dsm_entry *entry)
{
	struct dsm_metadata *meta = &dsm_store.meta;
	size_t full_size = sizeof(struct dsm_entry) + entry->cbor_data_len;

	/* A delete marker needs no clock: it goes in order, with the newest entry's time */
	if (entry->control_type == DASHIO_DSM_DELETE && entry->timestamp < meta->newest_timestamp) {
		entry->timestamp = meta->newest_timestamp;
	}
	if (meta->entry_count > 0 && entry->timestamp < meta->newest_timestamp) {
		LOG_WRN("Rejecting entry with old timestamp: %lld < %lld (possible clock reset)",
			(long long)entry->timestamp, (long long)meta->newest_timestamp);
		return -ETIME;
	}
	if (meta->head_index >= MAX_ENTRIES || meta->last_ack_index >= MAX_ENTRIES) {
		LOG_ERR("Invalid buffer state: head=%u, last_ack=%u, max=%u", meta->head_index,
			meta->last_ack_index, MAX_ENTRIES);
		return -EINVAL;
	}
	if (meta->entry_count > MAX_ENTRIES) {
		LOG_WRN("entry_count %u exceeds MAX_ENTRIES %u — clamping", meta->entry_count,
			MAX_ENTRIES);
		meta->entry_count = MAX_ENTRIES;
	}
	/*
	 * A full ring is told by entry_count, not by head_index meeting last_ack_index: an ACK
	 * moves last_ack_index anywhere, even onto head_index.
	 */
	if (meta->entry_count >= MAX_ENTRIES) {
		evict_oldest(entry);
	}

	uint32_t index = meta->head_index;
	uint16_t nvs_id = entry_nvs_id(index);
	int rc = nvs_write(&dsm_store.nvs, nvs_id, entry, full_size);

	if (rc < 0) {
		LOG_ERR("Failed to write entry at NVS ID %u: %d", nvs_id, rc);
		return rc;
	}
	meta->used_bytes += full_size;
	meta->head_index = ring_next(index);
	meta->entry_count++;
	meta->newest_timestamp = entry->timestamp;
	meta->fully_synced = false; /* Until an ACK covers this entry */
	if (meta->entry_count == 1) {
		meta->last_ack_timestamp = entry->timestamp;
	}
	LOG_INF("Stored entry at index %u (NVS ID %u), timestamp %lld, size %zu bytes, total "
		"entries: %u",
		index, nvs_id, (long long)entry->timestamp, full_size, meta->entry_count);
	return 0;
}

static int store_entry(struct dsm_entry *entry)
{
	if (entry->cbor_data_len > DSM_MAX_ENTRY_DATA) {
		LOG_ERR("Entry too large: cbor_len=%u", entry->cbor_data_len);
		return -EINVAL;
	}
	if (k_mutex_lock(&dsm_store.mutex, K_MSEC(1000)) != 0) {
		LOG_ERR("Failed to acquire mutex");
		return -EBUSY;
	}

	int rc = store_entry_locked(entry);

	k_mutex_unlock(&dsm_store.mutex);
	return rc;
}

/* ─── Storing (the application's threads) ──────────────────────── */

/* Queue an entry, its CBOR data already in buf, for the thread. Waits up to 2 s while it's full. */
static bool queue_entry(union dsm_entry_buf *buf, time_t timestamp, dashio_dsm_control_type type,
			const char *control_id, const char *sub_id, size_t cbor_len)
{
	buf->entry.timestamp = timestamp;
	buf->entry.data_id = generate_data_id(control_id, sub_id);
	buf->entry.cbor_data_len = cbor_len;
	buf->entry.control_type = type;

	int ret = k_msgq_put(&dsm_save_queue, buf, K_MSEC(2000));

	if (ret != 0) {
		LOG_ERR("Failed to queue store data: %d", ret);
		return false;
	}
	return true;
}

static bool store_time_graph(const char *control_id, const char *line_id,
			     const struct TimegraphData *data)
{
	union dsm_entry_buf buf;
	size_t cbor_size = 0;

	if (cbor_encode_TimegraphData(buf.entry.cbor_data, DSM_MAX_ENTRY_DATA, data, &cbor_size) !=
	    ZCBOR_SUCCESS) {
		return false;
	}
	return queue_entry(&buf, utc_now(), DASHIO_DSM_TGRPH, control_id, line_id, cbor_size);
}

bool dsm_store_time_graph_bool_data(const char *control_id, const char *line_id, bool data)
{
	struct TimegraphData tg = {
		.is_bool = true,
		.bool_char_present = true,
		.bool_char.bool_char = {.value = (const uint8_t *)(data ? "T" : "F"), .len = 1},
	};

	return store_time_graph(control_id, line_id, &tg);
}

bool dsm_store_time_graph_float_data(const char *control_id, const char *line_id, float data)
{
	struct TimegraphData tg = {
		.float_val_present = true,
		.float_val.float_val = {.Float = (double)data, .number_choice = number_float_c},
	};

	return store_time_graph(control_id, line_id, &tg);
}

bool dsm_store_time_graph_array_data(const char *control_id, const char *line_id, const char *data,
				     size_t data_len)
{
	struct TimegraphData tg = {
		.is_array = true,
		.array_data_present = (data != NULL),
		.array_data.array_data = {.value = (const uint8_t *)data, .len = data_len},
	};

	return store_time_graph(control_id, line_id, &tg);
}

bool dsm_store_event_log_entry(const char *control_id, const char *color_str, char **line_strings,
			       size_t num_lines)
{
	/* Cut to the lines and lengths the CDDL allows: 15 characters of colour, 63 a line */
	struct LogData log = {
		.color = {.value = (const uint8_t *)color_str, .len = strnlen(color_str, 15)},
		.tstr0_63_count = MIN(num_lines, ARRAY_SIZE(log.tstr0_63)),
	};
	union dsm_entry_buf buf;
	size_t cbor_size = 0;

	if (log.tstr0_63_count < num_lines) {
		LOG_WRN("Event log truncated from %zu to %zu lines", num_lines, log.tstr0_63_count);
	}
	log.line_count = log.tstr0_63_count;
	for (size_t i = 0; i < log.tstr0_63_count; i++) {
		log.tstr0_63[i].value = (const uint8_t *)line_strings[i];
		log.tstr0_63[i].len = strnlen(line_strings[i], 63);
	}
	if (cbor_encode_LogData(buf.entry.cbor_data, DSM_MAX_ENTRY_DATA, &log, &cbor_size) !=
	    ZCBOR_SUCCESS) {
		LOG_ERR("Failed to encode Event LOG into CBOR");
		return false;
	}
	return queue_entry(&buf, utc_now(), DASHIO_DSM_LOG, control_id, NULL, cbor_size);
}

bool dsm_store_map_point(const char *control_id, const char *track_id, double latitude,
			 double longitude)
{
	struct MapData map = {
		.lat = {.Float = latitude, .number_choice = number_float_c},
		.lon = {.Float = longitude, .number_choice = number_float_c},
	};
	union dsm_entry_buf buf;
	size_t cbor_size = 0;

	if (cbor_encode_MapData(buf.entry.cbor_data, DSM_MAX_ENTRY_DATA, &map, &cbor_size) !=
	    ZCBOR_SUCCESS) {
		LOG_ERR("Failed to encode map point into CBOR");
		return false;
	}
	/* The data ID dsm_add_map_track() registered, or the upload skips it */
	return queue_entry(&buf, utc_now(), DASHIO_DSM_MAP, control_id, track_id, cbor_size);
}

bool dsm_store_delete(const char *control_id, const char *sub_id)
{
	union dsm_entry_buf buf;

	return queue_entry(&buf, dashio_clock_valid() ? utc_now() : 0, DASHIO_DSM_DELETE,
			   control_id, sub_id, 0);
}

/* ─── An entry as an UPDATE's data ─────────────────────────────── */

/* A time graph value: "T"/"F", a number, or an array's text (quoted by the caller) */
static bool format_time_graph(const struct TimegraphData *d, struct text *t)
{
	if (d->bool_char_present && d->is_bool) {
		text_printf(t, "%.*s", (int)d->bool_char.bool_char.len,
			    (const char *)d->bool_char.bool_char.value);
	} else if (d->float_val_present) {
		if (!text_number(t, &d->float_val.float_val)) {
			text_printf(t, "NaN");
		}
	} else if (d->array_data_present && d->is_array) {
		text_printf(t, "%.*s", (int)d->array_data.array_data.len,
			    (const char *)d->array_data.array_data.value);
	} else {
		return false;
	}
	return true;
}

/*
 * A map point: {"latitude":"..","longitude":"..", then whichever of "altitude", "avgeSpeed",
 * "peakSpeed", "course" and "distance" it has}, every value a string. Its time is the item's "ts".
 */
static bool format_map(const struct MapData *md, struct text *t)
{
	const struct {
		bool present;
		const struct number_r *value;
		const char *name;
	} fields[] = {
		{true, &md->lat, "latitude"},
		{true, &md->lon, "longitude"},
		{md->alt_present, &md->alt.alt, "altitude"},
		{md->spd_avg_present, &md->spd_avg.spd_avg, "avgeSpeed"},
		{md->spd_peak_present, &md->spd_peak.spd_peak, "peakSpeed"},
		{md->course_present, &md->course.course, "course"},
		{md->dist_present, &md->dist.dist, "distance"},
	};
	const char *sep = "{";

	for (size_t i = 0; i < ARRAY_SIZE(fields); i++) {
		if (!fields[i].present) {
			continue;
		}
		text_printf(t, "%s\"%s\":\"", sep, fields[i].name);
		if (!text_number(t, fields[i].value)) {
			return false;
		}
		text_printf(t, "\"");
		sep = ",";
	}
	text_printf(t, "}");
	return true;
}

/* An event log entry: {"color":"..","lines":["..",..]} */
static void format_log(const struct LogData *ld, struct text *t)
{
	text_printf(t, "{\"color\":");
	text_json_string(t, &ld->color);
	text_printf(t, ",\"lines\":[");
	for (size_t i = 0; i < ld->tstr0_63_count; i++) {
		if (i > 0) {
			text_printf(t, ",");
		}
		text_json_string(t, &ld->tstr0_63[i]);
	}
	text_printf(t, "]}");
}

/* An entry's data, decoded from CBOR, as its UPDATE item's "data" into sdu_entry_buf */
static bool format_entry(const struct dsm_entry *entry)
{
	struct text t = {.buf = sdu_entry_buf, .size = sizeof(sdu_entry_buf)};
	bool ok = false;
	int rc = ZCBOR_SUCCESS;

	switch (entry->control_type) {
	case DASHIO_DSM_TGRPH:
		rc = cbor_decode_TimegraphData(entry->cbor_data, entry->cbor_data_len,
					       &sdu_decode.tgd, NULL);
		ok = rc == ZCBOR_SUCCESS && format_time_graph(&sdu_decode.tgd, &t);
		break;
	case DASHIO_DSM_MAP:
		rc = cbor_decode_MapData(entry->cbor_data, entry->cbor_data_len, &sdu_decode.md,
					 NULL);
		ok = rc == ZCBOR_SUCCESS && format_map(&sdu_decode.md, &t);
		break;
	case DASHIO_DSM_LOG:
		rc = cbor_decode_LogData(entry->cbor_data, entry->cbor_data_len, &sdu_decode.ld,
					 NULL);
		if (rc == ZCBOR_SUCCESS) {
			format_log(&sdu_decode.ld, &t);
			ok = true;
		}
		break;
	default:
		break;
	}
	if (rc != ZCBOR_SUCCESS) {
		LOG_ERR("Error decoding %s CBOR at index %u", type_names[entry->control_type],
			sdu_session.scan_index);
	}
	return ok && text_ok(&t) && t.len > 0;
}

/* ─── SDU sessions (the thread) ────────────────────────────────── */

/* Every path that ends a session, or a request that never started one, tells the application */
static void sdu_session_end(int err)
{
	sdu_session.state = SDU_SESSION_IDLE;
	dashio_dsm_upload_ended(&sdu_session.connection, err);
}

static void sdu_ack_timeout_cb(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	k_sem_give(&dsm_sdu_sem_timeout); // The thread owns the session
}

static K_TIMER_DEFINE(sdu_ack_timer, sdu_ack_timeout_cb, NULL);

/* Stop the ACK timer, and forget an expiry already signalled */
static void sdu_ack_timer_stop(void)
{
	k_timer_stop(&sdu_ack_timer);
	k_sem_reset(&dsm_sdu_sem_timeout);
}

/*
 * Send the UPDATE. Over LTE it can wait in the modem's queue behind a slow publish: the ACK timer
 * then starts once the modem says it's published (dsm_sdu_published()), so a slow link doesn't
 * resend it while the first copy is still queued (dash#187).
 */
static void sdu_transmit(void)
{
	k_sem_reset(&dsm_sdu_sem_published); /* A report of an earlier publish isn't this one's */
	sdu_session.awaiting_publish = dash_dsm_send_cb(tx_buf, &sdu_session.connection);
	k_timer_start(&sdu_ack_timer,
		      sdu_session.awaiting_publish ? SDU_PUBLISH_TIMEOUT : SDU_ACK_TIMEOUT,
		      K_NO_WAIT);
}

/* Read the entry at a ring index into sdu_read_buf; NULL if it can't be read */
static struct dsm_entry *sdu_read_entry(uint32_t index)
{
	struct dsm_entry *entry = &sdu_read_buf.entry;

	/* nvs_read() returns the entry's size, which is larger than the buffer only for an entry
	 * written with a larger CONFIG_DASHIO_DSM_MAX_ENTRY_DATA
	 */
	int rc = nvs_read(&dsm_store.nvs, entry_nvs_id(index), &sdu_read_buf, sizeof(sdu_read_buf));

	if (rc < (int)sizeof(struct dsm_entry) || rc > (int)sizeof(sdu_read_buf) ||
	    entry->cbor_data_len > DSM_MAX_ENTRY_DATA) {
		LOG_WRN("Failed to read entry at index %u: %d", index, rc);
		return NULL;
	}
	return entry;
}

/*
 * An item's controlInfo entry: {"type":..,"id":.., its "lineID" or "trackID", the full info
 * (name, line type, colour, axis) if asked for, and an "action" if not NULL}. Negative if it
 * doesn't fit.
 */
static int control_info(const struct dsm_stored *s, bool full, const char *action, char *buf,
			size_t size)
{
	struct text t = {.buf = buf, .size = size};

	text_printf(&t, "{\"type\":\"%s\",\"id\":\"%s\"", type_names[s->type], s->control_id);
	if (s->type != DASHIO_DSM_LOG) {
		text_printf(&t, ",\"%s\":\"%s\"",
			    (s->type == DASHIO_DSM_TGRPH) ? "lineID" : "trackID", s->sub_id);
	}
	if (full && s->type == DASHIO_DSM_TGRPH) {
		text_printf(&t,
			    ",\"name\":\"%s\",\"lineType\":\"%s\",\"color\":\"%s\",\"axis\":\"%c\"",
			    s->name, s->line_type, s->color, s->axis);
	} else if (full && s->type == DASHIO_DSM_MAP) {
		text_printf(&t, ",\"name\":\"%s\",\"color\":\"%s\"", s->name, s->color);
	}
	if (action != NULL) {
		text_printf(&t, ",\"action\":\"%s\"", action);
	}
	text_printf(&t, "}");
	return text_ok(&t) ? (int)t.len : -ENOMEM;
}

/* The largest UPDATE for this session: CONFIG_DASHIO_DSM_SDU_PACKET_SIZE, or less if the
 * connection takes less in one publish (an LTE modem, dash#55)
 */
static size_t sdu_packet_size(void)
{
	size_t max = dashio_conn_max_message_len(&sdu_session.connection);

	return (max > 0 && max < SDU_PACKET_SIZE) ? max : SDU_PACKET_SIZE;
}

/*
 * The next UPDATE: controlInfo, then the stored entries the server hasn't got, from scan_index.
 *
 * controlInfo lists only the lines, tracks and logs this UPDATE has data for or deletes (the
 * Data Updater spec's rule), so it never takes more of the packet than its own data needs. An
 * item's entry goes in with its first data: the header and controlInfo are built in tx_buf, the
 * data items in sdu_data_buf, and the data is copied after controlInfo at the end. A data item
 * goes in only if the whole packet still fits sdu_packet_size(), with its item's controlInfo
 * entry if it's the item's first; otherwise it waits for the next UPDATE.
 *
 * A delete marker leads an UPDATE, as an extra controlInfo entry with no data, so the server
 * (which applies deletes before storing data) clears the line, track or log before the values
 * stored after it. A marker after values ends the UPDATE before it.
 */
static void sdu_send_next_packet(void)
{
	const size_t size = sdu_packet_size();
	char *p = tx_buf;
	char *json_start;
	size_t data_len = 0;
	int n_info = 0; /* controlInfo entries, deletes included */
	int n_data = 0;

	for (size_t i = 0; i < registry_count; i++) {
		registry[i].info.idx = -1;
		registry[i].info.full_sent = false;
	}

	p += snprintf(p, size, "\t%s\tDATA\tSDU\tUPDATE\t", dashio_device.device_id);
	json_start = p;
	p += snprintf(p, size - (size_t)(p - tx_buf), "{\"controlInfo\":[");

	for (; sdu_session.scan_index != dsm_store.meta.head_index;
	     sdu_session.scan_index = ring_next(sdu_session.scan_index)) {
		/* The packet's room for what's added next, with the closing text and the hash */
		size_t used = SDU_TRAILER_LEN + (size_t)(p - tx_buf) + data_len;
		size_t room = (used < size) ? size - used : 0;
		struct dsm_entry *entry = sdu_read_entry(sdu_session.scan_index);

		if (entry == NULL) {
			continue;
		}
		struct dsm_stored *s = find_entry_stored(entry);
		struct request_entry req;
		char *info = sdu_info_buf + 1; /* sdu_info_buf[0] is for a comma before it */
		int info_len = 0;

		if (entry->control_type == DASHIO_DSM_DELETE) {
			if (n_data > 0) {
				break; /* It leads the next UPDATE */
			}
			info_len = (s != NULL) ? control_info(s, false, "delete", info,
							      sizeof(sdu_info_buf) - 1)
					       : -ENOENT;
			if (info_len < 0) {
				LOG_WRN("Delete for an unregistered line, track or log — skipping");
			} else {
				if (n_info > 0) {
					*--info = ',';
					info_len++;
				}
				if ((size_t)info_len > room) {
					break; /* The next UPDATE has it */
				}
				memcpy(p, info, info_len);
				p += info_len;
				n_info++;
				LOG_INF("SDU delete: %.*s", info_len, info);
				/* Everything stored after the marker goes */
				if (request_entry(s, &req)) {
					*req.ts = 0;
				}
			}
			sdu_session.packet_end_ts = entry->timestamp;
			continue;
		}

		/* Skip an entry of nothing registered, or that the server has */
		if (s == NULL || (request_entry(s, &req) && entry->timestamp <= *req.ts)) {
			continue;
		}
		if (!format_entry(entry)) {
			LOG_WRN("Failed to format entry at index %u type=%d — skipping",
				sdu_session.scan_index, entry->control_type);
			continue;
		}

		/* The item's controlInfo entry, the first time it has data in this UPDATE */
		int idx = s->info.idx;

		if (idx < 0) {
			idx = n_info;
			info_len = control_info(
				s, s->info.send_info,
				(s->type == DASHIO_DSM_MAP && s->replace) ? "replace" : NULL, info,
				sizeof(sdu_info_buf) - 1);
			if (info_len <= 0) {
				LOG_ERR("controlInfo entry too long at index %u — skipping",
					sdu_session.scan_index);
				continue;
			}
			if (n_info > 0) {
				info_len++; /* Its comma */
			}
		}
		if ((size_t)info_len >= room) {
			break;
		}

		/* The data item, straight into sdu_data_buf if it fits what's left. LOG and MAP
		 * data are JSON objects; a time graph's is a string.
		 */
		size_t item_room = room - info_len;
		const char *quote = (entry->control_type == DASHIO_DSM_TGRPH) ? "\"" : "";
		int len = snprintf(&sdu_data_buf[data_len], item_room + 1,
				   "%s{\"idx\":%d,\"ts\":%llu,\"data\":%s%s%s}",
				   n_data > 0 ? "," : "", idx, (unsigned long long)entry->timestamp,
				   quote, sdu_entry_buf, quote);

		if (len < 0 || (size_t)len > item_room) {
			break; /* The next UPDATE has it */
		}
		data_len += len;
		n_data++;

		if (info_len > 0) {
			sdu_info_buf[0] = ',';
			memcpy(p, n_info > 0 ? sdu_info_buf : sdu_info_buf + 1, info_len);
			p += info_len;
			s->info.idx = idx;
			s->info.full_sent = s->info.send_info;
			n_info++;
		}
		sdu_session.packet_end_ts = entry->timestamp;
	}

	if (n_data == 0 && n_info == 0) {
		if (sdu_session.scan_index != dsm_store.meta.head_index) {
			LOG_ERR("SDU entry too large for an UPDATE at index %u",
				sdu_session.scan_index);
			sdu_session_end(-EMSGSIZE);
			return;
		}
		/* The server has everything that's left: it's synced, or it would be scanned (and
		 * counted unsent when the ring evicts it) every session
		 */
		LOG_INF("SDU session: no new entries to send");
		dsm_store.meta.last_ack_index = sdu_session.scan_index;
		dsm_store.meta.fully_synced = true;
		loss_reported = false;
		save_metadata();
		sdu_session_end(0);
		return;
	}

	/* controlInfo's end, the data, the JSON's end: SDU_TRAILER_LEN kept room for them */
	p += snprintf(p, SDU_TRAILER_LEN, "],\"data\":[");
	memcpy(p, sdu_data_buf, data_len);
	p += data_len;
	*p++ = ']';
	*p++ = '}';

	/* The hash of the JSON, after a tab, then the newline */
	sdu_session.tx_hash = fnv1a_hash(json_start, p - json_start);
	p += snprintf(p, SDU_TRAILER_LEN, "\t%016llx\n", (unsigned long long)sdu_session.tx_hash);
	sdu_session.tx_len = p - tx_buf;

	/* Where a resend starts from */
	sdu_session.packet_start_index = sdu_session.scan_index;
	sdu_session.packet_start_ts = sdu_session.scan_timestamp;

	LOG_INF("Sending packet: %u bytes, %d controls, %d items, hash=%016llx", sdu_session.tx_len,
		n_info, n_data, (unsigned long long)sdu_session.tx_hash);
	sdu_transmit();
}

/* Send the UPDATE again, after a NACK or a missed ACK */
static void sdu_send_current_packet(void)
{
	if (sdu_session.tx_len == 0) {
		LOG_ERR("sdu_send_current_packet: no packet to send");
		sdu_session_end(-EIO);
		return;
	}
	LOG_INF("Sending packet (retry): %u bytes, hash=%016llx", sdu_session.tx_len,
		(unsigned long long)sdu_session.tx_hash);
	sdu_session.scan_index = sdu_session.packet_start_index;
	sdu_session.scan_timestamp = sdu_session.packet_start_ts;
	sdu_transmit();
}

/* The server's REQUEST: start sending what it hasn't got */
static void sdu_session_start(const dashio_connection_t *connection)
{
	dashio_ddm_sdu_request_rx_t *req = &sdu_session.request;

	if (sdu_session.state != SDU_SESSION_IDLE) {
		/* The running session ends the upload (dashio_dsm_upload_ended()) */
		LOG_ERR("SDU session already in progress");
		return;
	}
	sdu_session.connection = *connection;

	*req = (dashio_ddm_sdu_request_rx_t){0};
	if (json_obj_parse(sdu_request_json, strlen(sdu_request_json),
			   dashio_ddm_sdu_request_rx_descr,
			   ARRAY_SIZE(dashio_ddm_sdu_request_rx_descr), req) < 0 ||
	    !request_valid(req)) {
		LOG_ERR("Failed to parse SDU request");
		sdu_session_end(-EINVAL);
		return;
	}

	LOG_INF("SDU session start: tgrph=%zu, map=%zu, log=%zu", req->tgrphList_len,
		req->mapList_len, req->logList_len);
	for (size_t i = 0; i < req->tgrphList_len; i++) {
		for (size_t j = 0; j < req->tgrphList[i].lineList_len; j++) {
			const struct dashio_ddm_sdu_list_element *e =
				&req->tgrphList[i].lineList[j];

			LOG_INF("  tgrph[%zu] line[%zu]: id=%s ts=%lld sendInfo=%d", i, j, e->id,
				(long long)e->ts, e->sendInfo);
		}
	}
	for (size_t i = 0; i < req->logList_len; i++) {
		LOG_INF("  log[%zu]: id=%s ts=%lld sendInfo=%d sendAll=%d", i,
			req->logList[i].controlID, (long long)req->logList[i].ts,
			req->logList[i].sendInfo, req->logList[i].sendAll);
	}

	/* The full info goes for the lines and tracks the server asks it for, once each */
	for (size_t i = 0; i < registry_count; i++) {
		struct dsm_stored *s = &registry[i];
		struct request_entry r;

		s->info.send_info =
			s->type != DASHIO_DSM_LOG && request_entry(s, &r) && r.send_info;
	}

	int64_t scan_from_ts = request_scan_from(req);

	if (scan_from_ts == INT64_MAX) {
		LOG_WRN("SDU session: no valid timestamps in request — nothing to send");
		sdu_session_end(0);
		return;
	}
	LOG_INF("SDU session: scanning from ts=%lld", (long long)scan_from_ts);

	sdu_session.scan_timestamp = scan_from_ts;
	sdu_session.packet_start_ts = scan_from_ts;
	sdu_session.scan_index = dsm_store.meta.last_ack_index;
	sdu_session.packet_start_index = dsm_store.meta.last_ack_index;
	sdu_session.packet_end_ts = 0;
	sdu_session.tx_hash = 0;
	sdu_session.tx_len = 0;
	sdu_session.awaiting_publish = false;
	sdu_session.state = SDU_SESSION_WAITING_ACK;
	sdu_send_next_packet();
}

/*
 * Whether an ACK or NACK is for the UPDATE being sent. One before it's published is an earlier
 * copy's: the broker's PUBACK comes before the server's reply. One whose hash isn't the UPDATE's
 * is for another copy (a resend, a QoS 1 redelivery); a server that sends no hash is believed.
 */
static bool sdu_reply_is_current(const struct sdu_reply *reply, const char *what)
{
	if (sdu_session.awaiting_publish) {
		LOG_WRN("SDU %s before the UPDATE was published: an earlier copy's, ignored", what);
		return false;
	}
	if (reply->has_hash && (reply->hash != sdu_session.tx_hash)) {
		LOG_WRN("SDU %s for %016llx, not %016llx: ignored", what,
			(unsigned long long)reply->hash, (unsigned long long)sdu_session.tx_hash);
		return false;
	}
	return true;
}

/* The transport published the UPDATE: the server has SDU_ACK_TIMEOUT to answer */
static void sdu_session_published(void)
{
	int err = (int)atomic_get(&sdu_published_err);

	if ((sdu_session.state == SDU_SESSION_IDLE) || !sdu_session.awaiting_publish) {
		return;
	}
	if (err != 0) {
		LOG_ERR("SDU UPDATE not published (%d): abandoning session", err);
		sdu_ack_timer_stop();
		sdu_session_end(-EIO);
		return;
	}
	sdu_session.awaiting_publish = false;
	k_timer_start(&sdu_ack_timer, SDU_ACK_TIMEOUT, K_NO_WAIT);
}

static void sdu_session_ack(void)
{
	struct dsm_metadata *meta = &dsm_store.meta;

	if (sdu_session.state == SDU_SESSION_IDLE) {
		LOG_WRN("ACK received but no session in progress");
		return;
	}
	if (!sdu_reply_is_current(&sdu_ack_reply, "ACK")) {
		return;
	}
	sdu_ack_timer_stop();
	LOG_INF("SDU ACK received");

	meta->last_ack_timestamp = sdu_session.packet_end_ts;
	meta->last_ack_index = sdu_session.scan_index;

	bool complete = (sdu_session.scan_index == meta->head_index);

	if (complete) {
		meta->fully_synced = true; /* See struct dsm_metadata */
		loss_reported = false;
	}
	save_metadata();
	if (complete) {
		LOG_INF("SDU session complete");
		sdu_session_end(0);
		return;
	}
	/* The full info in the acknowledged UPDATE isn't sent again, after a resend too */
	for (size_t i = 0; i < registry_count; i++) {
		registry[i].info.send_info &= !registry[i].info.full_sent;
	}
	sdu_session.state = SDU_SESSION_WAITING_ACK;
	sdu_send_next_packet();
}

static void sdu_session_nack(void)
{
	LOG_INF("dsm_sdu_session_nack called, state=%d", sdu_session.state);
	if (sdu_session.state == SDU_SESSION_IDLE) {
		LOG_WRN("NACK received but no session in progress");
		sdu_session_end(-EPROTO);
		return;
	}
	if (!sdu_reply_is_current(&sdu_nack_reply, "NACK")) {
		return;
	}
	sdu_ack_timer_stop();
	if (sdu_session.state == SDU_SESSION_WAITING_ACK_RETRY) {
		LOG_ERR("SDU NACK after retry — abandoning session");
		sdu_session_end(-EIO);
		return;
	}
	LOG_WRN("SDU NACK — retrying packet");
	sdu_session.state = SDU_SESSION_WAITING_ACK_RETRY;
	sdu_send_current_packet();
}

/* No ACK: send the UPDATE again once, then give up */
static void sdu_session_timeout(void)
{
	if ((sdu_session.state != SDU_SESSION_IDLE) && sdu_session.awaiting_publish) {
		/* The modem never published it: the data stays for the next connection */
		LOG_ERR("SDU UPDATE not published in time: abandoning session");
		sdu_session_end(-ETIMEDOUT);
		return;
	}
	switch (sdu_session.state) {
	case SDU_SESSION_WAITING_ACK:
		LOG_WRN("ACK timeout — retrying");
		sdu_send_current_packet();
		sdu_session.state = SDU_SESSION_WAITING_ACK_RETRY;
		break;
	case SDU_SESSION_WAITING_ACK_RETRY:
		LOG_ERR("ACK timeout after retry — abandoning session");
		sdu_session_end(-ETIMEDOUT);
		break;
	default:
		break;
	}
}

/* ─── The thread ───────────────────────────────────────────────── */

/* Write the queued entries, then the metadata once, and report a lost entry or a clock behind */
static void store_queued(void)
{
	static union dsm_entry_buf queued; // Off the stack
	bool stored = false;

	while (k_msgq_get(&dsm_save_queue, &queued, K_MSEC(1)) == 0) {
		struct dsm_entry *entry = &queued.entry;

		LOG_DBG("Retrieved from queue: timestamp=%lld, data_id=%llu, type=%d, "
			"cbor_data_len=%u",
			(long long)entry->timestamp, (unsigned long long)entry->data_id,
			entry->control_type, entry->cbor_data_len);
		LOG_HEXDUMP_DBG(entry->cbor_data, entry->cbor_data_len, "CBOR:");

		int ret = store_entry(entry);

		if (ret == 0) {
			stored = true;
			clock_behind_reported = false;
		} else if (ret == -ETIME && !clock_behind_reported) {
			clock_behind_reported = true;
			dashio_app_event(DASHIO_APP_EVT_STORE_CLOCK_BEHIND, NULL,
					 dsm_store.meta.newest_timestamp);
		}
		if (lost_timestamp != 0) {
			dashio_app_event(DASHIO_APP_EVT_STORE_DATA_LOST, NULL, lost_timestamp);
			lost_timestamp = 0;
		}
	}
	if (stored) {
		(void)save_metadata();
	}
}

/* Whether a polled semaphore was given; takes it */
static bool sem_signalled(struct k_poll_event *event)
{
	if (event->state != K_POLL_STATE_SEM_AVAILABLE) {
		return false;
	}
	event->state = K_POLL_STATE_NOT_READY;
	/* An ACK or NACK handled first may have reset the ACK timer's */
	return k_sem_take(event->sem, K_NO_WAIT) == 0;
}

static void dsm_task_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	enum {
		EVT_SAVE,
		EVT_REQUEST,
		EVT_ACK,
		EVT_NACK,
		EVT_TIMEOUT,
		EVT_PUBLISHED
	};
	struct k_poll_event events[] = {
		[EVT_SAVE] = K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_MSGQ_DATA_AVAILABLE,
							     K_POLL_MODE_NOTIFY_ONLY,
							     &dsm_save_queue, 0),
		[EVT_REQUEST] = K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_SEM_AVAILABLE,
								K_POLL_MODE_NOTIFY_ONLY,
								&dsm_sdu_sem_request, 0),
		[EVT_ACK] = K_POLL_EVENT_STATIC_INITIALIZER(
			K_POLL_TYPE_SEM_AVAILABLE, K_POLL_MODE_NOTIFY_ONLY, &dsm_sdu_sem_ack, 0),
		[EVT_NACK] = K_POLL_EVENT_STATIC_INITIALIZER(
			K_POLL_TYPE_SEM_AVAILABLE, K_POLL_MODE_NOTIFY_ONLY, &dsm_sdu_sem_nack, 0),
		[EVT_TIMEOUT] = K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_SEM_AVAILABLE,
								K_POLL_MODE_NOTIFY_ONLY,
								&dsm_sdu_sem_timeout, 0),
		[EVT_PUBLISHED] = K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_SEM_AVAILABLE,
								  K_POLL_MODE_NOTIFY_ONLY,
								  &dsm_sdu_sem_published, 0),
	};

	LOG_DBG("Dashio storage manager started");
	while (1) {
		int ret = k_poll(events, ARRAY_SIZE(events), K_FOREVER);

		if (ret != 0) {
			LOG_ERR("Poll failed with error: %d", ret);
			continue;
		}
		if (events[EVT_SAVE].state == K_POLL_STATE_MSGQ_DATA_AVAILABLE) {
			events[EVT_SAVE].state = K_POLL_STATE_NOT_READY;
			store_queued();
		}
		/* Before the replies: a PUBACK comes before the server's ACK */
		if (sem_signalled(&events[EVT_PUBLISHED])) {
			sdu_session_published();
		}
		if (sem_signalled(&events[EVT_REQUEST])) {
			sdu_session_start(&sdu_pending_connection);
			atomic_clear(&sdu_request_pending);
		}
		if (sem_signalled(&events[EVT_ACK])) {
			sdu_session_ack();
		}
		if (sem_signalled(&events[EVT_NACK])) {
			sdu_session_nack();
		}
		if (sem_signalled(&events[EVT_TIMEOUT])) {
			sdu_session_timeout();
		}
	}
}

bool dsm_start(send_callback_t send_callback)
{
	if (send_callback != NULL) {
		dash_dsm_send_cb = send_callback;
	}

	int rc = nvs_backend_init();

	if (rc) {
		LOG_ERR("Failed to initialize settings NVS: %d", rc);
		return false;
	}
	rc = dsm_storage_init();
	if (rc < 0) {
		LOG_ERR("Failed to initialize time series storage: %d", rc);
		return false;
	}
	dsm_task_tid =
		k_thread_create(&dsm_task_thread_data, dsm_task_stack_area,
				K_THREAD_STACK_SIZEOF(dsm_task_stack_area), dsm_task_function, NULL,
				NULL, NULL, DSM_PRIORITY, 0, K_NO_WAIT);
	return true;
}

void abort_dsm_thread(void)
{
	if (dsm_task_tid) {
		k_thread_abort(dsm_task_tid);
		dsm_task_tid = NULL;
	}
}
