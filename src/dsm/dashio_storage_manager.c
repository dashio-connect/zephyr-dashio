/**
 * @file dashio_storage_manager.c
 * @brief Implementation of circular time series storage using CBOR and NVS.
 *
 */
#include <zephyr/sys/reboot.h>
#include <zephyr/logging/log.h>
#include <dashio_storage_manager.h>
#include <zephyr/drivers/watchdog.h>
#include <rtc_utils.h>

#define DASHIO_MAX_LINE_NAME_SIZE  256
#define DASHIO_MAX_LINE_COLOR_SIZE 40
#define DASHIO_MAX_CONTROL_ID_SIZE 12
#define DASHIO_MAX_LINE_ID_SIZE    12
#define DASHIO_MAX_LINE_TYPE_SIZE  12

#define MAX_OUT_BUFFER_SIZE 4096

#define MAX_NVS_INIT_ATTEMPTS 3
#define NVS_INIT_TIMEOUT_MS   10000

LOG_MODULE_REGISTER(dashio_storage_manager, CONFIG_DASHIO_LOG_LEVEL);

/* NVS IDs for storage items */
#define NVS_ID_METADATA 0

static k_tid_t dsm_task_tid = 0;

K_THREAD_STACK_DEFINE(dsm_task_stack_area, DSM_MANAGER_STACK_SIZE);
struct k_thread dsm_task_thread_data;

/* Entries waiting to be written to flash, held by value: no allocation */
/* K_MSGQ_DEFINE(), with its buffer in PSRAM where DASHIO_PSRAM_BSS is */
static char DASHIO_PSRAM_BSS
	__aligned(8) dsm_save_queue_buf[DSM_QUEUE_SIZE * sizeof(union dsm_entry_buf)];
STRUCT_SECTION_ITERABLE(k_msgq, dsm_save_queue) = Z_MSGQ_INITIALIZER(dsm_save_queue,
								     dsm_save_queue_buf,
								     sizeof(union dsm_entry_buf),
								     DSM_QUEUE_SIZE);

/* Global session state — set before giving semaphore */
static dashio_connection_t sdu_pending_connection;

/* Semaphore — given by connection layer, taken by DSM task */
K_SEM_DEFINE(dsm_sdu_sem_request, 0, 1);

/* Semaphore — given by connection layer, taken by DSM task */
K_SEM_DEFINE(dsm_sdu_sem_ack, 0, 1);

/* Semaphore — given by connection layer, taken by DSM task */
K_SEM_DEFINE(dsm_sdu_sem_nack, 0, 1);

/* SDU REQUEST JSON — written by ddm_data_sdu_request_handler() while
 * sdu_request_pending is clear, then owned by the DSM task until it clears it */
static char DASHIO_PSRAM_BSS sdu_request_json[DASHIO_MAX_JSON_DECODE_LEN];
static atomic_t sdu_request_pending = ATOMIC_INIT(0);

typedef struct {
	char control_id[DASHIO_MAX_CONTROL_ID_SIZE];
	char line_id[DASHIO_MAX_LINE_ID_SIZE];
	char name[DASHIO_MAX_LINE_NAME_SIZE];
	char type[DASHIO_MAX_LINE_TYPE_SIZE];
	char color[DASHIO_MAX_LINE_COLOR_SIZE];
	char axis;
	uint64_t data_id;         /* pre-computed at dsm_add_timegraph_line() */
	uint8_t control_info_idx; /* index into controlInfo array in TX packet */
	bool send_info;           /* set per-session from request */
} dsm_tgrph_line_t;

typedef struct {
	char control_id[DASHIO_MAX_CONTROL_ID_SIZE];
	char track_id[DASHIO_MAX_LINE_ID_SIZE];
	char name[DASHIO_MAX_LINE_NAME_SIZE];
	char color[DASHIO_MAX_LINE_COLOR_SIZE];
	uint64_t data_id; /* pre-computed at dsm_add_map_track() */
	uint8_t control_info_idx;
	bool send_info; /* set per-session from request */
	bool replace;   /* The server keeps only the latest point: "action":"replace" */
} dsm_map_track_t;

typedef struct {
	char control_id[DASHIO_MAX_CONTROL_ID_SIZE];
	uint64_t data_id; /* pre-computed at dsm_add_log_id() */
	uint8_t control_info_idx;
} dsm_log_t;

/* Registry held in RAM */
typedef struct {
	dsm_tgrph_line_t tgrph_lines[DASHIO_MAX_TGRPH_CONTROLS][DASHIO_MAX_LINES_PER_TGRPH];
	uint8_t tgrph_line_counts[DASHIO_MAX_TGRPH_CONTROLS];
	uint8_t tgrph_count;

	dsm_map_track_t map_tracks[DASHIO_MAX_MAP_CONTROLS];
	uint8_t map_count;

	dsm_log_t logs[DASHIO_MAX_LOG_CONTROLS];
	uint8_t log_count;

	/* Pre-built controlInfo fragment, rebuilt on each dsm_add_* call */
	char control_info_json[MAX_OUT_BUFFER_SIZE];
	size_t control_info_json_len;
} dsm_registry_t;

typedef enum {
	SDU_SESSION_IDLE,
	SDU_SESSION_WAITING_ACK,
	SDU_SESSION_WAITING_ACK_RETRY,
} sdu_session_state_t;

typedef struct {
	sdu_session_state_t state;
	dashio_ddm_sdu_request_rx_t request; /* parsed server request */
	dashio_connection_t connection;      /* connection to reply on */
	int64_t scan_timestamp;              /* oldest ts server is missing */
	uint32_t scan_index;                 /* current NVS slot position */
	uint32_t packet_start_index;         /* NVS index at packet start — for retry */
	int64_t packet_start_ts;             /* ts at packet start — for retry */
	uint64_t tx_hash;                    /* hash of current packet for retry */
	uint16_t tx_len;                     /* length of current packet for retry */
	int64_t packet_end_ts;               /* timestamp of last entry in current packet */
} dsm_sdu_session_t;

typedef struct {
	dashio_ddm_sdu_request_rx_t request; /* parsed from JSON */
	dashio_connection_t connection;      /* copy of connection context */
} dsm_sdu_msg_t;

static dsm_sdu_session_t sdu_session;

/* Semaphore — given by ACK timer expiry, taken by DSM task */
K_SEM_DEFINE(dsm_sdu_sem_timeout, 0, 1);

static dsm_registry_t DASHIO_PSRAM_BSS dsm_registry;

/* Time series storage instance */
static struct dsm_storage dsm_store;

static const uint16_t DSM_ENTRY_BASE_ID = NVS_ID_METADATA + 1;

static char DASHIO_PSRAM_BSS tx_buf[MAX_OUT_BUFFER_SIZE];

//#define MAX_NVS_ID 200  // Test value
#define MAX_NVS_ID 0x7FFF // About 2M Bytes = ~1000hrs or 42 days before rollover

#define MAX_ENTRIES (MAX_NVS_ID - (DSM_ENTRY_BASE_ID + 1))

static int nvs_backend_init(struct nvs_fs *fs, int fa_id);


static void dsm_sdu_send_next_packet(void);

/* Reported once each, then not again until a sync completes or a value is stored */
static bool loss_reported;
static int64_t lost_timestamp; /* an unsent entry overwritten, for the DSM task to report */
static bool clock_behind_reported;

/* Every path that ends an SDU session, or a request that never started one, tells the application */
static void sdu_session_ended(int err)
{
	dashio_dsm_upload_ended(&sdu_session.connection, err);
}

static void dsm_sdu_send_current_packet(void);

/* File level */
/* An entry as JSON: a log line is up to 63 characters, about 66 with its quotes and comma */
static char DASHIO_PSRAM_BSS sdu_entry_buf[MAX(512, 64 + 70 * CONFIG_DASHIO_DSM_MAX_LOG_LINES)];
static union dsm_entry_buf DASHIO_PSRAM_BSS sdu_read_buf; /* the entry being read in the SDU walk */
static union {
	struct TimegraphData tgd;
	struct MapData md;
	struct LogData ld;
} sdu_decode;

static void sdu_ack_timeout_cb(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	/* Signal timeout to the DSM task, which owns all session state */
	k_sem_give(&dsm_sdu_sem_timeout);
}

static K_TIMER_DEFINE(sdu_ack_timer, sdu_ack_timeout_cb, NULL);

/* Stop the ACK timer and discard any expiry that was already signalled */
static void sdu_ack_timer_stop(void)
{
	k_timer_stop(&sdu_ack_timer);
	k_sem_reset(&dsm_sdu_sem_timeout);
}

static void dsm_sdu_session_timeout(void)
{
	switch (sdu_session.state) {
	case SDU_SESSION_WAITING_ACK:
		LOG_WRN("ACK timeout — retrying");
		dsm_sdu_send_current_packet();
		sdu_session.state = SDU_SESSION_WAITING_ACK_RETRY;
		k_timer_start(&sdu_ack_timer, K_SECONDS(10), K_NO_WAIT);
		break;
	case SDU_SESSION_WAITING_ACK_RETRY:
		LOG_ERR("ACK timeout after retry — abandoning session");
		sdu_session.state = SDU_SESSION_IDLE;
		sdu_session_ended(-ETIMEDOUT);
		break;
	default:
		break;
	}
}

/* ─── Internal helpers ───────────────────────────────────────── */

static int find_or_add_tgrph_control(const char *control_id)
{
	/* Search for existing control */
	for (int i = 0; i < dsm_registry.tgrph_count; i++) {
		if (strcmp(dsm_registry.tgrph_lines[i][0].control_id, control_id) == 0) {
			return i;
		}
	}
	/* Add new control */
	if (dsm_registry.tgrph_count >= DASHIO_MAX_TGRPH_CONTROLS) {
		LOG_ERR("Max tgrph controls reached: %d", DASHIO_MAX_TGRPH_CONTROLS);
		return -ENOMEM;
	}
	return dsm_registry.tgrph_count++;
}

static void rebuild_control_info_json(void)
{
	char *buf = dsm_registry.control_info_json;
	size_t remaining = sizeof(dsm_registry.control_info_json);
	int len;
	uint8_t idx = 0; /* running controlInfo index */

#define APPEND(...)                                                                                                                                                                                    \
	do {                                                                                                                                                                                           \
		len = snprintf(buf, remaining, __VA_ARGS__);                                                                                                                                          \
		if (len < 0 || (size_t)len >= remaining) {                                                                                                                                            \
			LOG_ERR("rebuild_control_info_json: buffer full — controlInfo truncated");                                                                                                   \
			return;                                                                                                                                                                        \
		}                                                                                                                                                                                      \
		buf += len;                                                                                                                                                                            \
		remaining -= len;                                                                                                                                                                      \
	} while (0)

	APPEND("[");
	bool first = true;

	/* tgrph lines */
	for (int i = 0; i < dsm_registry.tgrph_count; i++) {
		for (int j = 0; j < dsm_registry.tgrph_line_counts[i]; j++) {
			dsm_tgrph_line_t *l = &dsm_registry.tgrph_lines[i][j];
			dsm_registry.tgrph_lines[i][j].control_info_idx = idx++;
			APPEND("%s{\"type\":\"TGRPH\",\"id\":\"%s\","
			       "\"lineID\":\"%s\",\"name\":\"%s\","
			       "\"lineType\":\"%s\","
			       "\"color\":\"%s\",\"axis\":\"%c\"}",
			       first ? "" : ",", l->control_id, l->line_id, l->name, l->type, l->color, l->axis);
			first = false;
		}
	}

	/* map tracks */
	for (int i = 0; i < dsm_registry.map_count; i++) {
		dsm_map_track_t *t = &dsm_registry.map_tracks[i];
		dsm_registry.map_tracks[i].control_info_idx = idx++;
		APPEND("%s{\"type\":\"MAP\",\"id\":\"%s\","
		       "\"trackID\":\"%s\",\"name\":\"%s\","
		       "\"color\":\"%s\"%s}",
		       first ? "" : ",", t->control_id, t->track_id, t->name, t->color,
		       t->replace ? ",\"action\":\"replace\"" : "");
		first = false;
	}

	/* logs */
	for (int i = 0; i < dsm_registry.log_count; i++) {
		dsm_registry.logs[i].control_info_idx = idx++;
		APPEND("%s{\"type\":\"LOG\",\"id\":\"%s\"}", first ? "" : ",", dsm_registry.logs[i].control_id);
		first = false;
	}

	APPEND("]");

#undef APPEND

	dsm_registry.control_info_json_len = sizeof(dsm_registry.control_info_json) - remaining;
}

static void build_session_control_info_json(void)
{
	char *p = dsm_registry.control_info_json;
	size_t remaining = sizeof(dsm_registry.control_info_json);
	int len;

#define APPEND(...)                                                                                                                                                                                    \
	do {                                                                                                                                                                                           \
		len = snprintf(p, remaining, __VA_ARGS__);                                                                                                                                             \
		if (len < 0 || (size_t)len >= remaining) {                                                                                                                                             \
			return;                                                                                                                                                                        \
		}                                                                                                                                                                                      \
		p += len;                                                                                                                                                                              \
		remaining -= len;                                                                                                                                                                      \
	} while (0)

	APPEND("[");
	bool first = true;

	for (int i = 0; i < dsm_registry.tgrph_count; i++) {
		for (int j = 0; j < dsm_registry.tgrph_line_counts[i]; j++) {
			dsm_tgrph_line_t *l = &dsm_registry.tgrph_lines[i][j];
			if (l->send_info) {
				APPEND("%s{\"type\":\"TGRPH\",\"id\":\"%s\","
				       "\"lineID\":\"%s\",\"name\":\"%s\","
				       "\"lineType\":\"%s\","
				       "\"color\":\"%s\",\"axis\":\"%c\"}",
				       first ? "" : ",", l->control_id, l->line_id, l->name, l->type, l->color, l->axis);
			} else {
				APPEND("%s{\"type\":\"TGRPH\",\"id\":\"%s\","
				       "\"lineID\":\"%s\"}",
				       first ? "" : ",", l->control_id, l->line_id);
			}
			first = false;
		}
	}

	for (int i = 0; i < dsm_registry.map_count; i++) {
		dsm_map_track_t *t = &dsm_registry.map_tracks[i];
		if (t->send_info) {
			APPEND("%s{\"type\":\"MAP\",\"id\":\"%s\","
			       "\"trackID\":\"%s\",\"name\":\"%s\","
			       "\"color\":\"%s\"%s}",
			       first ? "" : ",", t->control_id, t->track_id, t->name, t->color,
			       t->replace ? ",\"action\":\"replace\"" : "");
		} else {
			APPEND("%s{\"type\":\"MAP\",\"id\":\"%s\","
			       "\"trackID\":\"%s\"%s}",
			       first ? "" : ",", t->control_id, t->track_id,
			       t->replace ? ",\"action\":\"replace\"" : "");
		}
		first = false;
	}

	for (int i = 0; i < dsm_registry.log_count; i++) {
		APPEND("%s{\"type\":\"LOG\",\"id\":\"%s\"}", first ? "" : ",", dsm_registry.logs[i].control_id);
		first = false;
	}

	APPEND("]");

#undef APPEND

	dsm_registry.control_info_json_len = sizeof(dsm_registry.control_info_json) - remaining;
}

dashio_ddm_error_code_t ddm_data_sdu_request_handler(const char *json_str, dashio_connection_t *dash_connection)
{
	if (!atomic_cas(&sdu_request_pending, 0, 1)) {
		LOG_ERR("SDU request already pending — dropping request");
		return DASHIO_DATA_MESSAGE_ERROR;
	}

	/* Copy request and connection context for the DSM task */
	safe_string_copy(sdu_request_json, sizeof(sdu_request_json), json_str, strlen(json_str));
	memcpy(&sdu_pending_connection, dash_connection, sizeof(dashio_connection_t));

	/* Signal DSM task to process sdu_request_json */
	k_sem_give(&dsm_sdu_sem_request);

	return DASHIO_DATA_CONTINUE;
}

/* ─── Public API ─────────────────────────────────────────────── */
/**
 * @brief Build a timestamp request message to send to the server
 *
 * Constructs a full SDU REQUEST message containing all registered control IDs
 * and their sub-elements (lines, tracks) to request the server's current
 * timestamps. Sections for control types with no registered controls are
 * omitted entirely.
 *
 * Message format: \tDeviceID\tDATA\tSDU\tREQUEST\t{json}\n
 *
 * @param buf       Buffer to write the message into
 * @param buf_len   Size of the buffer
 *
 * @return length of the message on success
 * @return -EINVAL if buf is NULL
 * @return -ENOMEM if buffer is too small
 */
int dsm_build_timestamp_request(char *buf, size_t buf_len)
{
	if (!buf) {
		LOG_ERR("dsm_build_timestamp_request: NULL buffer");
		return -EINVAL;
	}

	char *p = buf;
	size_t remaining = buf_len;
	int len;

#define APPEND(...)                                                                                                                                                                                    \
	do {                                                                                                                                                                                           \
		len = snprintf(p, remaining, __VA_ARGS__);                                                                                                                                             \
		if (len < 0 || (size_t)len >= remaining) {                                                                                                                                             \
			LOG_ERR("dsm_build_timestamp_request: buffer too small");                                                                                                                      \
			return -ENOMEM;                                                                                                                                                                \
		}                                                                                                                                                                                      \
		p += len;                                                                                                                                                                              \
		remaining -= len;                                                                                                                                                                      \
	} while (0)

	APPEND("\t%s\tDATA\tSDU\tREQUEST\t", dashio_device.device_id);

	APPEND("{");
	bool first_section = true;

	if (dsm_registry.tgrph_count > 0) {
		APPEND("%s\"tgrphList\":[", first_section ? "" : ",");
		first_section = false;

		for (int i = 0; i < dsm_registry.tgrph_count; i++) {
			APPEND("%s{\"controlID\":\"%s\",\"lineList\":[", i == 0 ? "" : ",", dsm_registry.tgrph_lines[i][0].control_id);

			for (int j = 0; j < dsm_registry.tgrph_line_counts[i]; j++) {
				APPEND("%s\"%s\"", j == 0 ? "" : ",", dsm_registry.tgrph_lines[i][j].line_id);
			}
			APPEND("]}");
		}
		APPEND("]");
	}

	if (dsm_registry.map_count > 0) {
		APPEND("%s\"mapList\":[", first_section ? "" : ",");
		first_section = false;

		/* Each map once, with its tracks: skip a track whose map an earlier track listed */
		bool first_map = true;

		for (int i = 0; i < dsm_registry.map_count; i++) {
			const char *control_id = dsm_registry.map_tracks[i].control_id;
			bool listed = false;

			for (int k = 0; k < i && !listed; k++) {
				listed = strcmp(dsm_registry.map_tracks[k].control_id, control_id) == 0;
			}
			if (listed) {
				continue;
			}
			APPEND("%s{\"controlID\":\"%s\",\"trackList\":[", first_map ? "" : ",", control_id);
			first_map = false;
			bool first_track = true;

			for (int k = i; k < dsm_registry.map_count; k++) {
				if (strcmp(dsm_registry.map_tracks[k].control_id, control_id) == 0) {
					APPEND("%s\"%s\"", first_track ? "" : ",", dsm_registry.map_tracks[k].track_id);
					first_track = false;
				}
			}
			APPEND("]}");
		}
		APPEND("]");
	}

	if (dsm_registry.log_count > 0) {
		APPEND("%s\"logList\":[", first_section ? "" : ",");
		first_section = false;

		for (int i = 0; i < dsm_registry.log_count; i++) {
			APPEND("%s\"%s\"", i == 0 ? "" : ",", dsm_registry.logs[i].control_id);
		}
		APPEND("]");
	}

	APPEND("}");
	APPEND("\n");

#undef APPEND

	if (first_section) {
		LOG_WRN("dsm_build_timestamp_request: no controls registered");
	}
	return (int)(buf_len - remaining);
}

/**
 * @brief Register a timegraph line at boot
 *
 * Adds a timegraph line to the registry and rebuilds the controlInfo
 * JSON fragment. Must be called before any upload session starts.
 * Multiple lines can be registered under the same control_id.
 *
 * @param control_id  Timegraph control ID
 * @param line_id     Line ID within the control
 * @param name        Display name of the line
 * @param type        Line type (e.g. "line", "bar")
 * @param color       Line color string
 * @param axis        Axis side ('l' or 'r')
 *
 * @return 0 on success
 * @return -ENOMEM if max controls or lines per control exceeded
 * @return -EINVAL if any required parameter is NULL
 */
int dsm_add_timegraph_line(const char *device_id, const char *control_id, const char *line_id, const char *name, const char *type, const char *color, char axis)
{
	if (!control_id || !line_id || !name || !type || !color) {
		LOG_ERR("dsm_add_timegraph_line: NULL parameter");
		return -EINVAL;
	}

	int i = find_or_add_tgrph_control(control_id);
	if (i < 0) {
		return -ENOMEM;
	}

	int j = dsm_registry.tgrph_line_counts[i];
	if (j >= DASHIO_MAX_LINES_PER_TGRPH) {
		LOG_ERR("Max lines reached for control %s: %d", control_id, DASHIO_MAX_LINES_PER_TGRPH);
		return -ENOMEM;
	}
	dsm_tgrph_line_t *line = &dsm_registry.tgrph_lines[i][j];
	line->send_info = true;
	strncpy(line->control_id, control_id, sizeof(line->control_id) - 1);
	strncpy(line->line_id, line_id, sizeof(line->line_id) - 1);
	strncpy(line->name, name, sizeof(line->name) - 1);
	strncpy(line->type, type, sizeof(line->type) - 1);
	strncpy(line->color, color, sizeof(line->color) - 1);

	line->data_id = generate_data_id_64(device_id, control_id, line_id);

	line->axis = axis;
	dsm_registry.tgrph_line_counts[i]++;

	rebuild_control_info_json();
	LOG_INF("Added tgrph line: %s/%s", control_id, line_id);
	return 0;
}

/**
 * @brief Register a map track at boot
 *
 * Adds a map track to the registry and rebuilds the controlInfo
 * JSON fragment. Must be called before any upload session starts.
 *
 * @param control_id  Map control ID
 * @param track_id    Track ID within the control
 * @param name        Display name of the track
 * @param color       Track color string
 *
 * @return 0 on success
 * @return -ENOMEM if max map controls exceeded
 * @return -EINVAL if any required parameter is NULL
 */
int dsm_add_map_track(const char *device_id, const char *control_id, const char *track_id, const char *name, const char *color,
		      bool replace)
{
	if (!control_id || !track_id || !name || !color) {
		LOG_ERR("dsm_add_map_track: NULL parameter");
		return -EINVAL;
	}

	if (dsm_registry.map_count >= DASHIO_MAX_MAP_CONTROLS) {
		LOG_ERR("Max map controls reached: %d", DASHIO_MAX_MAP_CONTROLS);
		return -ENOMEM;
	}

	dsm_map_track_t *track = &dsm_registry.map_tracks[dsm_registry.map_count];
	track->send_info = true;
	strncpy(track->control_id, control_id, sizeof(track->control_id) - 1);
	strncpy(track->track_id, track_id, sizeof(track->track_id) - 1);
	strncpy(track->name, name, sizeof(track->name) - 1);
	strncpy(track->color, color, sizeof(track->color) - 1);
	track->replace = replace;

	track->data_id = generate_data_id_64(device_id, control_id, track_id);

	dsm_registry.map_count++;

	rebuild_control_info_json();
	LOG_INF("Added map track: %s/%s", control_id, track_id);
	return 0;
}

/**
 * @brief Register a log control at boot
 *
 * Adds a log control ID to the registry and rebuilds the controlInfo
 * JSON fragment. Must be called before any upload session starts.
 *
 * @param control_id  Log control ID
 *
 * @return 0 on success
 * @return -ENOMEM if max log controls exceeded
 * @return -EINVAL if control_id is NULL
 */
int dsm_add_log_id(const char *device_id, const char *control_id)
{
	if (!control_id) {
		LOG_ERR("dsm_add_log_id: NULL parameter");
		return -EINVAL;
	}

	if (dsm_registry.log_count >= DASHIO_MAX_LOG_CONTROLS) {
		LOG_ERR("Max log controls reached: %d", DASHIO_MAX_LOG_CONTROLS);
		return -ENOMEM;
	}

	strncpy(dsm_registry.logs[dsm_registry.log_count].control_id, control_id, sizeof(dsm_registry.logs[0].control_id) - 1);

	dsm_registry.logs[dsm_registry.log_count].data_id = generate_data_id_64(device_id, control_id, NULL);

	dsm_registry.log_count++;

	rebuild_control_info_json();
	LOG_INF("Added log control: %s", control_id);
	return 0;
}

bool dsm_is_stored(dashio_dsm_control_type control_type, const char *control_id,
		   const char *sub_id)
{
	switch (control_type) {
	case DASHIO_DSM_TGRPH:
		for (int i = 0; i < dsm_registry.tgrph_count; i++) {
			for (int j = 0; j < dsm_registry.tgrph_line_counts[i]; j++) {
				const dsm_tgrph_line_t *l = &dsm_registry.tgrph_lines[i][j];

				if (strcmp(l->control_id, control_id) == 0 &&
				    strcmp(l->line_id, sub_id) == 0) {
					return true;
				}
			}
		}
		break;
	case DASHIO_DSM_MAP:
		for (int i = 0; i < dsm_registry.map_count; i++) {
			const dsm_map_track_t *t = &dsm_registry.map_tracks[i];

			if (strcmp(t->control_id, control_id) == 0 &&
			    strcmp(t->track_id, sub_id) == 0) {
				return true;
			}
		}
		break;
	case DASHIO_DSM_LOG:
		for (int i = 0; i < dsm_registry.log_count; i++) {
			if (strcmp(dsm_registry.logs[i].control_id, control_id) == 0) {
				return true;
			}
		}
		break;
	default:
		break;
	}
	return false;
}

/*****************--Queue Management->********************************************/

/* Simple statistics */
static uint32_t alloc_count = 0;
static uint32_t save_queue_full_count = 0;

// void (*dash_dsm_send_cb)(const char *message, const dashio_connection_t *dash_connection) = NULL;
send_callback_t dash_dsm_send_cb = NULL;

dashio_ddm_error_code_t ddm_data_sdu_ack_handler(dashio_connection_t *dash_connection)
{
	ARG_UNUSED(dash_connection);
	if (k_sem_count_get(&dsm_sdu_sem_ack) > 0) {
		LOG_ERR("SDU ack already in progress — dropping request");
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	/* Signal DSM task to process ack */
	k_sem_give(&dsm_sdu_sem_ack);

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t ddm_data_sdu_nack_handler(dashio_connection_t *dash_connection)
{
	ARG_UNUSED(dash_connection);
	if (k_sem_count_get(&dsm_sdu_sem_nack) > 0) {
		LOG_ERR("SDU nack already in progress — dropping request");
		return DASHIO_DATA_MESSAGE_ERROR;
	}
	/* Signal DSM task to process nack */
	k_sem_give(&dsm_sdu_sem_nack);

	return DASHIO_DATA_CONTINUE;
}

dashio_ddm_error_code_t parse_ddm_sdu_request_rx(char *json_str, dashio_ddm_sdu_request_rx_t *request)
{
	if (json_str == NULL || request == NULL) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	memset(request, 0, sizeof(dashio_ddm_sdu_request_rx_t));

	int ret = json_obj_parse(json_str, strlen(json_str), dashio_ddm_sdu_request_rx_descr, ARRAY_SIZE(dashio_ddm_sdu_request_rx_descr), request);
	if (ret < 0) {
		return DASHIO_JSON_PARSE_ERROR;
	}

	/* Validate each tgrph entry */
	for (size_t i = 0; i < request->tgrphList_len; i++) {
		if (request->tgrphList[i].controlID == NULL) {
			LOG_ERR("tgrphList[%d]: missing controlID", i);
			return DASHIO_DATA_MESSAGE_ERROR;
		}
		for (size_t j = 0; j < request->tgrphList[i].lineList_len; j++) {
			if (request->tgrphList[i].lineList[j].id == NULL) {
				LOG_ERR("tgrphList[%d].lineList[%d]: missing id", i, j);
				return DASHIO_DATA_MESSAGE_ERROR;
			}
			if (!request->tgrphList[i].lineList[j].sendInfo && request->tgrphList[i].lineList[j].ts == 0) {
				/* Left with ts 0: not filtered, and not moving the scan's start. Its id stays,
				 * as the scan compares it */
				LOG_ERR("tgrphList[%d].lineList[%d]: missing ts and sendInfo — server bug", i, j);
			}
		}
	}

	/* Validate each map entry */
	for (size_t i = 0; i < request->mapList_len; i++) {
		if (request->mapList[i].controlID == NULL) {
			LOG_ERR("mapList[%d]: missing controlID", i);
			return DASHIO_DATA_MESSAGE_ERROR;
		}
		for (size_t j = 0; j < request->mapList[i].trackList_len; j++) {
			if (request->mapList[i].trackList[j].id == NULL) {
				LOG_ERR("mapList[%d].trackList[%d]: missing id", i, j);
				return DASHIO_DATA_MESSAGE_ERROR;
			}
			if (!request->mapList[i].trackList[j].sendInfo && request->mapList[i].trackList[j].ts == 0) {
				LOG_ERR("mapList[%d].trackList[%d]: missing ts and sendInfo — server bug", i, j);
			}
		}
	}

	/* Validate each log entry */
	for (size_t i = 0; i < request->logList_len; i++) {
		if (request->logList[i].controlID == NULL) {
			LOG_ERR("logList[%d]: missing controlID", i);
			return DASHIO_DATA_MESSAGE_ERROR;
		}
		if (!request->logList[i].sendInfo && !request->logList[i].sendAll &&
		    request->logList[i].ts == 0) {
			LOG_ERR("logList[%d]: missing ts, sendInfo and sendAll — server bug", i);
		}
	}

	return DASHIO_DATA_CONTINUE;
}

void abort_dsm_thread(void)
{
	if (dsm_task_tid) {

		k_thread_abort(dsm_task_tid);
		dsm_task_tid = 0;
	}
}

void reset_nvs()
{
	// Assuming NVS_FLASH_DEVICE is defined and points to the flash device
	// and NVS_SECTOR_SIZE and NVS_SECTOR_COUNT are also defined

	// LOG_WRN("Preparing for safe reboot...");

	erase_nvs_partition(NVS_DSM_PARTITION_ID);
	//   dashio_erase_settings();

	LOG_WRN("Rebooting...\n");

	k_msleep(20000);
	sys_reboot(SYS_REBOOT_COLD);
}

/**
 * @brief Queue an entry, whose CBOR data is already in buf, for the DSM task to write to flash.
 * Waits up to 2 s while the queue is full.
 * @return 0 on success, negative error code on failure
 */
static int dsm_queue_entry(union dsm_entry_buf *buf, time_t timestamp, uint64_t data_id, dashio_dsm_control_type ct, size_t cbor_len)
{
	buf->entry.timestamp = timestamp;
	buf->entry.data_id = data_id;
	buf->entry.cbor_data_len = cbor_len;
	buf->entry.control_type = ct;

	int ret = k_msgq_put(&dsm_save_queue, buf, K_MSEC(2000));
	if (ret != 0) {
		save_queue_full_count++;
		LOG_ERR("Failed to queue store data: %d", ret);
		return ret;
	}
	alloc_count++;
	return 0;
}

/**
 * @brief Get simple statistics
 */
void dsm_get_stats(uint32_t *allocs, uint32_t *queue_fulls)
{
	if (allocs) {
		*allocs = alloc_count;
	}
	if (queue_fulls) {
		*queue_fulls = save_queue_full_count;
	}
}

/**
 * @brief Initialize metadata to default values
 */
static void init_metadata_defaults(struct dsm_storage *data_store)
{
	data_store->meta.version = DSM_METADATA_VERSION;
	data_store->meta.head_index = 0;
	data_store->meta.last_ack_index = 0;
	data_store->meta.entry_count = 0;
	data_store->meta.used_bytes = 0;
	data_store->meta.newest_timestamp = 0;
	data_store->meta.last_ack_timestamp = 0;
	data_store->meta.sequence_break = false;
	data_store->meta.sequence_break_timestamp = 0;
	data_store->meta.fully_synced = true; /* empty buffer — nothing unsynced */
}

/**
 * @brief Sanity-check loaded metadata against current ring-buffer limits
 *
 * Metadata that was written by a build with a different MAX_ENTRIES/
 * MAX_NVS_ID (or corrupted in some way that still happens to match the
 * struct size and version) can contain indices/counts that are out of
 * range for the *current* build. Using such values directly causes the
 * head/last_ack wrap-detection in store_data_with_dsm_entry() to never
 * trigger, since it depends on head_index cycling back onto last_ack_index
 * within 0..MAX_ENTRIES-1.
 *
 * @return true if all fields are within allowable bounds, false otherwise
 */
static bool metadata_is_valid(const struct dsm_metadata *meta)
{
	if (meta->head_index >= MAX_ENTRIES) {
		LOG_WRN("Metadata validation: head_index %u out of range (max %u)", meta->head_index, MAX_ENTRIES);
		return false;
	}
	if (meta->last_ack_index >= MAX_ENTRIES) {
		LOG_WRN("Metadata validation: last_ack_index %u out of range (max %u)", meta->last_ack_index, MAX_ENTRIES);
		return false;
	}
	if (meta->entry_count > MAX_ENTRIES) {
		LOG_WRN("Metadata validation: entry_count %u out of range (max %u)", meta->entry_count, MAX_ENTRIES);
		return false;
	}
	return true;
}

/**
 * @brief Load metadata from NVS
 *
 * Reads metadata from NVS. If metadata is missing, wrong size, wrong version,
 * corrupted, or contains out-of-range indices/counts for the current
 * MAX_ENTRIES, resets to defaults and writes fresh metadata.
 */
static int load_metadata(struct dsm_storage *data_store)
{
	ssize_t bytes_read, bytes_written;

	bytes_read = nvs_read(&data_store->nvs, NVS_ID_METADATA, &data_store->meta, sizeof(struct dsm_metadata));

	if (bytes_read == sizeof(struct dsm_metadata) && data_store->meta.version == DSM_METADATA_VERSION && metadata_is_valid(&data_store->meta)) {
		/* Metadata read successfully, version matches, and values are in range */
		LOG_INF("Loaded metadata v%d: entries=%d, head=%d, last_ack=%d, "
			"used_bytes=%d, newest_ts=%lld, last_ack_ts=%lld",
			data_store->meta.version, data_store->meta.entry_count, data_store->meta.head_index, data_store->meta.last_ack_index, data_store->meta.used_bytes,
			(long long)data_store->meta.newest_timestamp, (long long)data_store->meta.last_ack_timestamp);
		return 0;
	}

	/* Any other case — missing, wrong size, wrong version, corrupted, or out of range */
	if (bytes_read == -ENOENT) {
		LOG_DBG("No metadata found — initializing defaults");
	} else if (bytes_read != sizeof(struct dsm_metadata)) {
		LOG_WRN("Metadata size mismatch (got %d, expected %d) — reinitializing", bytes_read, sizeof(struct dsm_metadata));
	} else if (data_store->meta.version != DSM_METADATA_VERSION) {
		LOG_WRN("Metadata version mismatch (got %d, expected %d) — reinitializing", data_store->meta.version, DSM_METADATA_VERSION);
	} else {
		/* Struct size and version matched, so it must have failed range validation */
		LOG_WRN("Metadata out of range for current MAX_ENTRIES (%u) — reinitializing", MAX_ENTRIES);
	}

	init_metadata_defaults(data_store);

	bytes_written = nvs_write(&data_store->nvs, NVS_ID_METADATA, &data_store->meta, sizeof(struct dsm_metadata));
	if (bytes_written < 0) {
		LOG_ERR("Failed to write default metadata: %d", bytes_written);
		return bytes_written;
	}

	LOG_DBG("Metadata initialized with defaults (version %d)", DSM_METADATA_VERSION);
	return 0;
}

/**
 * @brief Save metadata to NVS
 */
static int save_metadata(struct dsm_storage *data_store)
{
	int rc = nvs_write(&data_store->nvs, NVS_ID_METADATA, &data_store->meta, sizeof(struct dsm_metadata));
	if (rc < 0) {
		LOG_ERR("Failed to save metadata: %d", rc);
		return rc;
	}
	return 0;
}

static int dsm_storage_init()
{
	LOG_INF("Entering dsm_storage_init"); //??? can remove
	int rc;
	/* Initialize mutex */

	k_mutex_init(&dsm_store.mutex);

	/* Check if we've exceeded retry attempts */
	// if (nvs_init_attempt_count >= MAX_NVS_INIT_ATTEMPTS) {
	// 	LOG_ERR("NVS init failed %d times - erasing partition", nvs_init_attempt_count);

	// 	/* Reset counter before erase attempt */
	// 	nvs_init_attempt_count = 0;

	// 	dsm_clear_flash();
	// }
	// nvs_init_attempt_count++;

	// LOG_INF("NVS init attempt %d/%d", nvs_init_attempt_count, MAX_NVS_INIT_ATTEMPTS);
	// k_timer_init(&nvs_init_timer, nvs_init_timeout_handler, NULL);
	// nvs_init_timeout_flag = false;

	// /* Start timeout timer */
	// k_timer_start(&nvs_init_timer, K_MSEC(NVS_INIT_TIMEOUT_MS), K_NO_WAIT);

	/* Initialize NVS */
	rc = nvs_mount(&dsm_store.nvs);

	/* Stop timer */
	// k_timer_stop(&nvs_init_timer);

	/* Check for timeout */
	// if (nvs_init_timeout_flag) {
	// 	LOG_ERR("NVS init timed out - will retry on next boot");
	// 	/* Force reset to trigger recovery */
	// 	sys_reboot(SYS_REBOOT_WARM);
	// 	return -ETIMEDOUT;
	// }

	if (rc) {
		LOG_ERR("NVS mount failed: %d", rc);
	}
	LOG_INF("Done nvs_mount"); //??? can remve
	/* Load metadata */
	rc = load_metadata(&dsm_store);
	if (rc) {
		LOG_ERR("Failed to load metadata: %d", rc);
		return rc;
	}

	// Validate current state
	// if (dsm_store.meta.head_index >= MAX_ENTRIES || dsm_store.meta.tail_index >= MAX_ENTRIES) {
	// 	LOG_ERR("Invalid buffer state: head=%u, tail=%u, max=%u", dsm_store.meta.head_index, dsm_store.meta.tail_index, MAX_ENTRIES);

	// 	if (!rc) {
	// 		LOG_INF("Cleared Ring buffer from Invalid state.");
	// 	}
	// }

	LOG_INF("Time series storage initialized with %u entries", dsm_store.meta.entry_count);
	return 0;
}

/**
 * @brief Convert ring buffer index to NVS ID
 *
 * This function maps a circular buffer index to a unique NVS ID
 * for storing or retrieving timestamp entries.
 *
 * @param index Index in the circular buffer
 * @return uint16_t NVS ID for the entry
 */
static uint16_t entry_nvs_id(uint32_t index)
{
	uint16_t nvs_id = (uint16_t)((index % MAX_ENTRIES) + DSM_ENTRY_BASE_ID);

	return nvs_id;
}

size_t dsm_get_free_space(struct dsm_storage *data_store)
{
	size_t total = data_store->nvs.sector_size * data_store->nvs.sector_count;
	return total - data_store->meta.used_bytes;
}
static int store_data_with_dsm_entry(struct dsm_storage *data_store, struct dsm_entry *entry)
{
	int rc;

	if (!data_store || !entry) {
		LOG_ERR("Invalid parameters");
		return -EINVAL;
	}

	size_t full_size = sizeof(struct dsm_entry) + entry->cbor_data_len;

	if (entry->cbor_data_len > 4096 || full_size > 8192) {
		LOG_ERR("Entry too large: cbor_len=%u, full_size=%u", entry->cbor_data_len, full_size);
		return -EINVAL;
	}

	rc = k_mutex_lock(&data_store->mutex, K_MSEC(1000));
	if (rc != 0) {
		LOG_ERR("Failed to acquire mutex: %d", rc);
		return -EBUSY;
	}

	/* A delete marker needs no clock: it goes in order, with the newest entry's time */
	if (entry->control_type == DASHIO_DSM_DELETE && entry->timestamp < data_store->meta.newest_timestamp) {
		entry->timestamp = data_store->meta.newest_timestamp;
	}

	/* Clock reset protection */
	if (data_store->meta.entry_count > 0 && entry->timestamp < data_store->meta.newest_timestamp) {
		LOG_WRN("Rejecting entry with old timestamp: %lld < %lld (possible clock reset)", (long long)entry->timestamp, (long long)data_store->meta.newest_timestamp);
		k_mutex_unlock(&data_store->mutex);
		return -ETIME;
	}

	/* Validate current state */
	if (data_store->meta.head_index >= MAX_ENTRIES || data_store->meta.last_ack_index >= MAX_ENTRIES) {
		LOG_ERR("Invalid buffer state: head=%u, last_ack=%u, max=%u", data_store->meta.head_index, data_store->meta.last_ack_index, MAX_ENTRIES);
		k_mutex_unlock(&data_store->mutex);
		return -EINVAL;
	}

	/* Defensive clamp: entry_count should never exceed MAX_ENTRIES. This
	 * can only happen if metadata was already inconsistent going into this
	 * call (e.g. state left over from before this eviction logic existed).
	 * Correct it here rather than let it keep drifting. */
	if (data_store->meta.entry_count > MAX_ENTRIES) {
		LOG_WRN("entry_count %u exceeds MAX_ENTRIES %u — clamping", data_store->meta.entry_count, MAX_ENTRIES);
		data_store->meta.entry_count = MAX_ENTRIES;
	}

	/*
	 * Evict the oldest entry if the ring is physically full.
	 *
	 * This must be driven by entry_count, not by head_index colliding
	 * with last_ack_index: dsm_sdu_session_ack() advances last_ack_index
	 * independently (to track sync progress) without touching
	 * entry_count, so last_ack_index can sit anywhere relative to the
	 * physical occupancy of the ring — including at head_index itself
	 * once everything has been acked. A trigger based purely on that
	 * position colliding would then never fire again until head_index
	 * had cycled almost all the way back around, letting entry_count
	 * grow unbounded past MAX_ENTRIES while slots are silently
	 * overwritten with no eviction bookkeeping.
	 *
	 * When entry_count == MAX_ENTRIES, every slot is occupied and the
	 * ring has wrapped exactly once, so the entry about to be
	 * overwritten — at the current head_index — is necessarily the
	 * oldest surviving entry.
	 */
	if (data_store->meta.entry_count >= MAX_ENTRIES) {
		uint32_t oldest_index = data_store->meta.head_index;
		uint16_t oldest_id = entry_nvs_id(oldest_index);
		struct dsm_entry temp;

		rc = nvs_read(&data_store->nvs, oldest_id, &temp, sizeof(struct dsm_entry));

		/* Update used_bytes */
		if (rc >= 0) {
			size_t old_size = sizeof(struct dsm_entry) + temp.cbor_data_len;
			if (data_store->meta.used_bytes >= old_size) {
				data_store->meta.used_bytes -= old_size;
			} else {
				data_store->meta.used_bytes = 0;
			}
		}

		/*
		 * The evicted entry is a genuine sequence break only if the
		 * sync boundary (last_ack_index) was still pointing at it —
		 * i.e. nothing had acked past it yet.
		 *
		 * last_ack_index == oldest_index is ambiguous on its own: it's
		 * produced both when nothing since the last eviction has been
		 * acked (head_index wrapped back onto an unmoved
		 * last_ack_index) AND when everything has been acked (a
		 * completed ACK advanced last_ack_index until it landed
		 * exactly on head_index). Both leave identical index values
		 * behind. fully_synced records which of those two histories
		 * actually happened, so it resolves the ambiguity.
		 */
		if (data_store->meta.last_ack_index == oldest_index && !data_store->meta.fully_synced) {
			data_store->meta.last_ack_index = (oldest_index + 1) % MAX_ENTRIES;

			/* Update last_ack_timestamp to new oldest unsynced entry */
			if (data_store->meta.entry_count > 1) {
				uint16_t new_ack_id = entry_nvs_id(data_store->meta.last_ack_index);
				struct dsm_entry next_temp;
				rc = nvs_read(&data_store->nvs, new_ack_id, &next_temp, sizeof(struct dsm_entry));
				if (rc >= 0) {
					data_store->meta.last_ack_timestamp = next_temp.timestamp;
				}
			}

			data_store->meta.sequence_break = true;
			data_store->meta.sequence_break_timestamp = entry->timestamp;

			LOG_WRN("Evicted un-synced oldest entry — sequence break flagged at ts=%lld", (long long)entry->timestamp);
			if (!loss_reported) {
				loss_reported = true;
				lost_timestamp = (rc >= 0) ? temp.timestamp : entry->timestamp;
			}
		} else {
			LOG_DBG("Evicted already-synced oldest entry at index %u — no sequence break", oldest_index);
		}

		data_store->meta.entry_count--;
	}

	/* Store new entry */
	uint32_t store_index = data_store->meta.head_index;
	uint16_t nvs_id = entry_nvs_id(store_index);

	if (nvs_id < DSM_ENTRY_BASE_ID) {
		LOG_ERR("Invalid store NVS ID: %u", nvs_id);
		k_mutex_unlock(&data_store->mutex);
		return -EINVAL;
	}

	rc = nvs_write(&data_store->nvs, nvs_id, entry, full_size);
	if (rc < 0) {
		LOG_ERR("Failed to write entry at NVS ID %u: %d", nvs_id, rc);
		k_mutex_unlock(&data_store->mutex);
		return rc;
	}

	data_store->meta.used_bytes += full_size;
	data_store->meta.head_index = (data_store->meta.head_index + 1) % MAX_ENTRIES;
	data_store->meta.entry_count++;
	data_store->meta.newest_timestamp = entry->timestamp;

	/* A new unacked entry now exists, so the buffer can't be considered
	 * fully synced until the next ACK confirms otherwise. */
	data_store->meta.fully_synced = false;

	if (data_store->meta.entry_count == 1) {
		data_store->meta.last_ack_timestamp = entry->timestamp;
	}

	LOG_INF("Stored entry at index %u (NVS ID %u), timestamp %lld, "
		"size %u bytes, total entries: %u",
		store_index, nvs_id, (long long)entry->timestamp, full_size, data_store->meta.entry_count);

	k_mutex_unlock(&data_store->mutex);
	return 0;
}

// New function to generate device-only hash (the "mask")
/**
 * Generates a 64-bit hash ID with embedded device mask for efficient filtering.
 *
 * Uses FNV-1a hashing with a 48/16 bit split: upper 48 bits contain the
 * combined device+control hash for masking, lower 16 bits contain the track/line hash.
 *
 * @param device_id Device identifier string (can be NULL)
 * @param control_id Control identifier string (can be NULL)
 * @param header_id Line identifier string (can be NULL)
 * @return 64-bit hash with device+control mask in upper 48 bits
 */
uint64_t generate_data_id_64(const char *device_id, const char *control_id, const char *header_id)
{
	uint64_t device_control_hash = FNV_OFFSET_BASIS;
	uint64_t track_line_hash = FNV_OFFSET_BASIS;

	// Hash device_id + control_id together
	if (device_id) {
		while (*device_id) {
			device_control_hash ^= (uint8_t)*device_id++;
			device_control_hash *= FNV_PRIME;
		}
	}

	// Add separator between device and control
	device_control_hash ^= 0xFF;
	device_control_hash *= FNV_PRIME;

	if (control_id) {
		while (*control_id) {
			device_control_hash ^= (uint8_t)*control_id++;
			device_control_hash *= FNV_PRIME;
		}
	}

	// Hash line_id separately
	if (header_id) {
		while (*header_id) {
			track_line_hash ^= (uint8_t)*header_id++;
			track_line_hash *= FNV_PRIME;
		}
	}

	// Combine the two hashes: upper 48 bits for device+control, lower 16 bits for track/line
	return ((device_control_hash & 0xFFFFFFFFFFFF) << 16) | (track_line_hash & 0xFFFF);
}

// Extract device+control portion from the 64-bit hash
// Check if two 64-bit hashes have the same device+control
// Generate 48-bit device+control mask for filtering
// Generate device+control mask for filtering
/**
 * @brief Convert a TimegraphData value into a string.
 *
 * @param data Pointer to TimegraphData structure.
 * @param buffer Output buffer for the string.
 * @param buffer_size Size of the output buffer in bytes.
 *
 * @return true on success, false on error.
 */
bool timegraph_data_to_string(const struct TimegraphData *data, char *buffer, size_t buffer_size)
{
	if (data->bool_char_present && data->is_bool) {
		// Copy the bool_char string directly ("T" or "F")
		size_t len = data->bool_char.bool_char.len;
		if (len >= buffer_size) {
			len = buffer_size - 1;
		}
		memcpy(buffer, data->bool_char.bool_char.value, len);
		buffer[len] = '\0';
	} else if (data->float_val_present) {
		if (data->float_val.float_val.number_choice == number_int_c) {
			snprintf(buffer, buffer_size, "%d", data->float_val.float_val.Int);
		} else if (data->float_val.float_val.number_choice == number_float_c) {
			snprintf(buffer, buffer_size, "%.6f", data->float_val.float_val.Float);
		} else {
			snprintf(buffer, buffer_size, "NaN");
		}
	} else if (data->array_data_present && data->is_array) {
		// Copy array_data string directly
		size_t len = data->array_data.array_data.len;
		if (len >= buffer_size) {
			len = buffer_size - 1;
		}
		memcpy(buffer, data->array_data.array_data.value, len);
		buffer[len] = '\0';
	} else {
		snprintf(buffer, buffer_size, "");
		return false;
	}
	return true;
}

/**
 * @brief Convert a number_r to string (float format always for JSON).
 */
static bool number_r_to_json_string(const struct number_r *n, char *buf, size_t buf_len)
{
	if (!n || !buf || buf_len == 0) {
		return false;
	}
	switch (n->number_choice) {
	case number_int_c:
		snprintf(buf, buf_len, "%d", n->Int);
		break;
	case number_float_c:
		snprintf(buf, buf_len, "%.6f", n->Float); // Use %.6f for JSON float
		break;
	default:
		return false;
	}
	return true;
}

/**
 * @brief Format MapData as an SDU UPDATE's data object, every value a string:
 *
 * {"latitude": "val", "longitude": "val", "altitude": "val", "avgeSpeed": "val",
 *  "peakSpeed": "val", "course": "val", "distance": "val"}
 *
 * Only fields with *_present flags are included. The point's time is the item's "ts".
 */
bool dash_format_mapData(const struct MapData *md, char *out_buf, size_t out_buf_len)
{
	if (!md || !out_buf || out_buf_len == 0) {
		return false;
	}

	// Buffers for numeric values
	char lat_buf[32], lon_buf[32], alt_buf[32], spd_avg_buf[32], spd_peak_buf[32];
	char course_buf[32], dist_buf[32];

	if (!number_r_to_json_string(&md->lat, lat_buf, sizeof(lat_buf))) {
		return false;
	}
	if (!number_r_to_json_string(&md->lon, lon_buf, sizeof(lon_buf))) {
		return false;
	}
	if (md->alt_present && !number_r_to_json_string(&md->alt.alt, alt_buf, sizeof(alt_buf))) {
		return false;
	}
	if (md->spd_avg_present && !number_r_to_json_string(&md->spd_avg.spd_avg, spd_avg_buf, sizeof(spd_avg_buf))) {
		return false;
	}
	if (md->spd_peak_present && !number_r_to_json_string(&md->spd_peak.spd_peak, spd_peak_buf, sizeof(spd_peak_buf))) {
		return false;
	}
	if (md->course_present && !number_r_to_json_string(&md->course.course, course_buf, sizeof(course_buf))) {
		return false;
	}
	if (md->dist_present && !number_r_to_json_string(&md->dist.dist, dist_buf, sizeof(dist_buf))) {
		return false;
	}

	// Start JSON string
	int written = snprintf(out_buf, out_buf_len, "{\"latitude\":\"%s\",\"longitude\":\"%s\"", lat_buf, lon_buf);
	if (written < 0 || (size_t)written >= out_buf_len) {
		return false;
	}

	size_t remaining = out_buf_len - written;
	char *cursor = out_buf + written;

	// Append optional fields
	if (md->alt_present) {
		int n = snprintf(cursor, remaining, ",\"altitude\":\"%s\"", alt_buf);
		if (n < 0 || (size_t)n >= remaining) {
			return false;
		}
		cursor += n;
		remaining -= n;
	}
	if (md->spd_avg_present) {
		int n = snprintf(cursor, remaining, ",\"avgeSpeed\":\"%s\"", spd_avg_buf);
		if (n < 0 || (size_t)n >= remaining) {
			return false;
		}
		cursor += n;
		remaining -= n;
	}
	if (md->spd_peak_present) {
		int n = snprintf(cursor, remaining, ",\"peakSpeed\":\"%s\"", spd_peak_buf);
		if (n < 0 || (size_t)n >= remaining) {
			return false;
		}
		cursor += n;
		remaining -= n;
	}
	if (md->course_present) {
		int n = snprintf(cursor, remaining, ",\"course\":\"%s\"", course_buf);
		if (n < 0 || (size_t)n >= remaining) {
			return false;
		}
		cursor += n;
		remaining -= n;
	}
	if (md->dist_present) {
		int n = snprintf(cursor, remaining, ",\"distance\":\"%s\"", dist_buf);
		if (n < 0 || (size_t)n >= remaining) {
			return false;
		}
		cursor += n;
		remaining -= n;
	}

	// Close JSON
	if (remaining < 2) {
		return false;
	}
	strcat(cursor, "}");
	return true;
}

/**
 * @brief Format LogData into JSON format.
 *
 * Output format:
 * {
 *   "time": "YYYY-MM-DDTHH:MM:SSZ",
 *   "color": "color_string",
 *   "lines": ["line1", "line2", ...]
 * }
 *
 * @param timestamp     The UNIX epoch time.
 * @param ld            Pointer to LogData struct.
 * @param out_buf       Output buffer.
 * @param out_buf_len   Length of the output buffer.
 * @return true on success, false on failure.
 */
/**
 * @brief Append a JSON string literal (with quotes), escaping as required.
 *
 * @return true on success, false if out of space. On success *cursor and
 *         *remaining are advanced and the output is NUL terminated.
 */
static bool append_json_string(char **cursor, size_t *remaining, const uint8_t *src, size_t src_len)
{
	char *p = *cursor;
	size_t left = *remaining;

	if (left < 1) {
		return false;
	}
	*p++ = '"';
	left--;

	for (size_t i = 0; i < src_len; i++) {
		uint8_t c = src[i];
		char esc = 0;

		switch (c) {
		case '"':
			esc = '"';
			break;
		case '\\':
			esc = '\\';
			break;
		case '\n':
			esc = 'n';
			break;
		case '\r':
			esc = 'r';
			break;
		case '\t':
			esc = 't';
			break;
		default:
			break;
		}

		if (esc) {
			if (left < 2) {
				return false;
			}
			*p++ = '\\';
			*p++ = esc;
			left -= 2;
		} else if (c < 0x20) {
			if (left < 6) {
				return false;
			}
			snprintf(p, 7, "\\u%04x", c);
			p += 6;
			left -= 6;
		} else {
			if (left < 1) {
				return false;
			}
			*p++ = (char)c;
			left--;
		}
	}

	/* Closing quote plus NUL */
	if (left < 2) {
		return false;
	}
	*p++ = '"';
	*p = '\0';
	left--;

	*cursor = p;
	*remaining = left;
	return true;
}

bool dash_format_logData(const struct LogData *ld, char *out_buf, size_t out_buf_len)
{
	if (!ld || !out_buf || out_buf_len == 0) {
		return false;
	}

	int written = snprintf(out_buf, out_buf_len, "{\"color\":");
	if (written < 0 || (size_t)written >= out_buf_len) {
		return false;
	}

	size_t remaining = out_buf_len - written;
	char *cursor = out_buf + written;

	if (!append_json_string(&cursor, &remaining, ld->color.value, ld->color.len)) {
		return false;
	}

	int n = snprintf(cursor, remaining, ",\"lines\":[");
	if (n < 0 || (size_t)n >= remaining) {
		return false;
	}
	cursor += n;
	remaining -= n;

	for (size_t i = 0; i < ld->tstr0_63_count; ++i) {
		if (i > 0) {
			if (remaining < 2) {
				return false;
			}
			*cursor++ = ',';
			remaining--;
		}

		const struct zcbor_string *line = &ld->tstr0_63[i];

		if (!append_json_string(&cursor, &remaining, line->value, line->len)) {
			return false;
		}
	}

	// Close JSON object: "]}" plus NUL
	if (remaining < 3) {
		return false;
	}
	strcpy(cursor, "]}");
	return true;
}

/**
 * @brief Stores a boolean time graph data point into the storage queue.
 *
 * This function encodes a boolean value into CBOR format using the TimegraphData
 * structure, generates a unique data ID from the given identifiers, and enqueues
 * the result for deferred flash storage.
 *
 * @param device_id  Unique device identifier string.
 * @param control_id Control identifier string associated with the data.
 * @param line_id    Optional line identifier string (can be NULL if not applicable).
 * @param data       Boolean value to store.
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_time_graph_bool_data(const char *device_id, const char *control_id, const char *line_id, bool data)
{
	// Prepare the TimegraphData structure
	struct TimegraphData tg_data = {0}; // Initialize to zero
	tg_data.is_array = false;
	tg_data.is_bool = true;

	// Set the bool_char as a zcbor_string
	char bool_str[2]; // Encoded before returning
	bool_str[0] = (data == 0) ? 'F' : 'T';
	bool_str[1] = '\0';

	tg_data.bool_char.bool_char.value = (const uint8_t *)bool_str;
	tg_data.bool_char.bool_char.len = 1;
	tg_data.bool_char_present = true;

	// Encode the data to CBOR
	size_t cbor_size = 0;
	union dsm_entry_buf buf;

	if (cbor_encode_TimegraphData(buf.entry.cbor_data, DSM_MAX_ENTRY_DATA, &tg_data, &cbor_size) != ZCBOR_SUCCESS) {
		return false; // Encoding failed
	}

	// Generate a unique data ID for this data point
	uint64_t data_id = generate_data_id_64(device_id, control_id, line_id);

	// Enqueue the encoded data for storage
	int rc = dsm_queue_entry(&buf, get_time_time_t(), data_id, DASHIO_DSM_TGRPH, cbor_size);
	if (rc == 0) {
		return true;
	}
	return false;
}

/**
 * @brief Stores a float time graph data point into the storage queue.
 *
 * This function encodes a boolean value into CBOR format using the TimegraphData
 * structure, generates a unique data ID from the given identifiers, and enqueues
 * the result for deferred flash storage.
 *
 * @param device_id  Unique device identifier string.
 * @param control_id Control identifier string associated with the data.
 * @param line_id    Optional line identifier string (can be NULL if not applicable).
 * @param data       float value to store.
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_time_graph_float_data(const char *device_id, const char *control_id, const char *line_id, float data)
{
	// Prepare the TimegraphData structure
	struct TimegraphData tg_data = {0}; // Initialize to zero
	tg_data.is_array = false;
	tg_data.is_bool = false;

	// Set the float value in the nested struct
	tg_data.float_val.float_val.Float = (double)data; // Cast float to double
	tg_data.float_val.float_val.number_choice = 1;    // Set the union choice
	tg_data.float_val_present = true;                 // Set the presence flag

	// Encode the data to CBOR
	size_t cbor_size = 0;
	union dsm_entry_buf buf;
	if (cbor_encode_TimegraphData(buf.entry.cbor_data, DSM_MAX_ENTRY_DATA, &tg_data, &cbor_size) != ZCBOR_SUCCESS) {
		return false; // Encoding failed
	}

	// Generate a unique data ID for this data point
	uint64_t data_id = generate_data_id_64(device_id, control_id, line_id);

	// Enqueue the encoded data for storage
	int rc = dsm_queue_entry(&buf, get_time_time_t(), data_id, DASHIO_DSM_TGRPH, cbor_size);
	if (rc == 0) {
		return true;
	}
	return false;
}

/**
 * @brief Stores an array of time graph data points into the storage queue.
 *
 * This function encodes a boolean value into CBOR format using the TimegraphData
 * structure, generates a unique data ID from the given identifiers, and enqueues
 * the result for deferred flash storage.
 *
 * @param device_id  Unique device identifier string.
 * @param control_id Control identifier string associated with the data.
 * @param line_id    Optional line identifier string (can be NULL if not applicable).
 * @param data       string array with the format "[n,n,n,n]" where n are the array values"
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_time_graph_array_data(const char *device_id, const char *control_id, const char *line_id, const char *data, size_t data_len)
{
	// Prepare the TimegraphData structure
	struct TimegraphData tg_data = {0}; // Initialize to zero
	tg_data.is_array = true;
	tg_data.is_bool = false;

	// Set up zcbor_string fields with proper pointer and length
	if (data) {
		tg_data.array_data.array_data.value = data;
		tg_data.array_data.array_data.len = data_len;
		tg_data.array_data_present = true;
	}
	// Set the float value in the nested struct
	// Encode the data to CBOR
	size_t cbor_size = 0;
	union dsm_entry_buf buf;
	if (cbor_encode_TimegraphData(buf.entry.cbor_data, DSM_MAX_ENTRY_DATA, &tg_data, &cbor_size) != ZCBOR_SUCCESS) {
		return false; // Encoding failed
	}

	// Generate a unique data ID for this data point
	uint64_t data_id = generate_data_id_64(device_id, control_id, line_id);

	// Enqueue the encoded data for storage
	int rc = dsm_queue_entry(&buf, get_time_time_t(), data_id, DASHIO_DSM_TGRPH, cbor_size);
	if (rc == 0) {
		return true;
	}
	return false;
}

// Populate a LogData structure, truncating to the lines and lengths the CDDL allows
static void create_log_data(struct LogData *log_data, const char *color_str, char **line_strings, size_t num_lines)
{
	memset(log_data, 0, sizeof(struct LogData));

	// Set color (max 15 chars as per CDDL)
	log_data->color.value = (uint8_t *)color_str;
	log_data->color.len = strnlen(color_str, 15);

	// Ensure we don't exceed array bounds
	size_t actual_lines = MIN(num_lines, ARRAY_SIZE(log_data->tstr0_63));
	if (actual_lines < num_lines) {
		LOG_WRN("Event log truncated from %u to %u lines", num_lines, actual_lines);
	}

	// Populate lines array
	log_data->tstr0_63_count = actual_lines;
	log_data->line_count = (uint32_t)actual_lines;

	for (size_t i = 0; i < actual_lines; i++) {
		log_data->tstr0_63[i].value = (uint8_t *)line_strings[i];
		log_data->tstr0_63[i].len = strnlen(line_strings[i], 63); // max 63 chars per CDDL
	}
}

/**
 * @brief Stores a LOG entry into the storage queue.
 *
 * This function encodes LOG entry into a LogData
 * structure, generates a unique data ID from the given identifiers, and enqueues
 * the result for deferred flash storage.
 *
 * @param device_id    Unique device identifier string.
 * @param control_id   Control identifier string associated with the data.
 * @param color_str    Color of the log entry.
 * @param line_strings array of strings representing lines in the log entry,
 * @param num_lines    number of lines in the data
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_event_log_entry(const char *device_id, const char *control_id, const char *color_str, char **line_strings, size_t num_lines)
{
	struct LogData log_data;
	create_log_data(&log_data, color_str, line_strings, num_lines);

	// Encode the data to CBOR
	size_t cbor_size = 0;
	union dsm_entry_buf buf;
	if (cbor_encode_LogData(buf.entry.cbor_data, DSM_MAX_ENTRY_DATA, &log_data, &cbor_size) != ZCBOR_SUCCESS) {
		LOG_ERR("Failed to encode Event LOG into CBOR");
		return false;
	}
	// Generate a unique data ID for this data point
	uint64_t data_id = generate_data_id_64(device_id, control_id, NULL);

	// Enqueue the encoded data for storage
	int rc = dsm_queue_entry(&buf, get_time_time_t(), data_id, DASHIO_DSM_LOG, cbor_size);

	if (rc == 0) {
		return true;
	}
	return false;
}

/**
 * @brief Stores a map point into the storage queue.
 *
 * Encodes a latitude/longitude into a MapData structure and enqueues it for deferred flash storage,
 * under the data ID dsm_add_map_track() registered (as the earlier embedded library).
 *
 * @param device_id  Unique device identifier string.
 * @param control_id Map control identifier string.
 * @param track_id   Track identifier string within the map control.
 * @param latitude   Signed latitude in degrees (negative is south).
 * @param longitude  Signed longitude in degrees (negative is west).
 *
 * @return true if the data was successfully enqueued; false otherwise.
 */
bool dsm_store_map_point(const char *device_id, const char *control_id, const char *track_id, double latitude, double longitude)
{
	struct MapData map_data = {0}; // Optional fields are left absent
	map_data.lat.Float = latitude;
	map_data.lat.number_choice = number_float_c;
	map_data.lon.Float = longitude;
	map_data.lon.number_choice = number_float_c;

	// Encode the data to CBOR
	size_t cbor_size = 0;
	union dsm_entry_buf buf;
	if (cbor_encode_MapData(buf.entry.cbor_data, DSM_MAX_ENTRY_DATA, &map_data, &cbor_size) != ZCBOR_SUCCESS) {
		LOG_ERR("Failed to encode map point into CBOR");
		return false;
	}

	// Must match the data_id dsm_add_map_track() registered, or the upload skips it
	uint64_t data_id = generate_data_id_64(device_id, control_id, track_id);

	// Enqueue the encoded data for storage
	return dsm_queue_entry(&buf, get_time_time_t(), data_id, DASHIO_DSM_MAP, cbor_size) == 0;
}

bool dsm_store_delete(const char *device_id, const char *control_id, const char *sub_id)
{
	union dsm_entry_buf buf;
	time_t now = dashio_clock_valid() ? get_time_time_t() : 0;

	return dsm_queue_entry(&buf, now, generate_data_id_64(device_id, control_id, sub_id),
			       DASHIO_DSM_DELETE, 0) == 0;
}

/**
 * Initialize the NVS backend
 *
 * @return 0 on success, negative error code otherwise
 */
static int nvs_backend_init(struct nvs_fs *fs, int fa_id)
{
	int rc;
	const struct flash_area *fa;
	struct flash_pages_info info;

	/* Get partition information */
	rc = flash_area_open(fa_id, &fa);
	if (rc) {
		LOG_ERR("Failed to open flash area: %d", rc);
		return rc;
	}
	LOG_INF("Dashio Store Manager flash area opened"); //???

	/* Configure NVS */
	fs->offset = fa->fa_off;
	fs->flash_device = fa->fa_dev;

	/* Get sector size */
	rc = flash_get_page_info_by_offs(fs->flash_device, fs->offset, &info);
	if (rc) {
		LOG_ERR("Failed to get page info: %d", rc);
		flash_area_close(fa);
		return rc;
	}
	LOG_INF("Dashio Store Manager got page info"); //???

	fs->sector_size = info.size;

	/* Calculate sector count based on partition size */
	fs->sector_count = fa->fa_size / fs->sector_size;

	if (fs->sector_count < 2) {
		LOG_ERR("NVS needs at least two sectors");
		flash_area_close(fa);
		return -EINVAL;
	}

	LOG_INF("NVS setup: offset=0x%x, sector_size=%d, sector_count=%d, total_size=%d bytes", (unsigned int)fs->offset, fs->sector_size, fs->sector_count, fs->sector_count * fs->sector_size);

	flash_area_close(fa);
	LOG_INF("Dashio Store Manager flash area closed"); //???

	return 0;
}

// Lightweight custom uint64 to string function
char *u64toa(uint64_t value, char *buffer)
{
	char *p = buffer + 20; // End of a 20-character buffer
	*p = '\0';             // Null terminator

	if (value == 0) {
		*--p = '0';
		return p;
	}

	while (value > 0) {
		*--p = (value % 10) + '0';
		value /= 10;
	}
	return p;
}

void hash_to_str(uint64_t hash, char *key_buf, size_t buf_size)
{
	uint32_t high = (uint32_t)(hash >> 32);
	uint32_t low = (uint32_t)(hash & 0xFFFFFFFF);
	snprintf(key_buf, buf_size, "%08x%08x", high, low);
}

/* Read the entry at a ring index into sdu_read_buf; NULL if it can't be read */
static struct dsm_entry *sdu_read_entry(uint32_t index)
{
	struct dsm_entry *entry = &sdu_read_buf.entry;

	/* nvs_read() returns the entry's size, which is larger than the buffer only for an entry
	 * written with a larger CONFIG_DASHIO_DSM_MAX_ENTRY_DATA */
	int rc = nvs_read(&dsm_store.nvs, entry_nvs_id(index), &sdu_read_buf, sizeof(sdu_read_buf));

	if (rc < (int)sizeof(struct dsm_entry) || rc > (int)sizeof(sdu_read_buf) ||
	    entry->cbor_data_len > DSM_MAX_ENTRY_DATA) {
		LOG_WRN("Failed to read entry at index %u: %d", index, rc);
		return NULL;
	}
	return entry;
}

/*
 * A delete marker's controlInfo entry ({..., "action":"delete"}) into buf, and the session's
 * threshold for its line, track or log cleared, so everything stored after the marker goes.
 * 0 if no registered line, track or log has its data ID.
 */
static int sdu_delete_info(uint64_t data_id, char *buf, size_t buf_len)
{
	for (int i = 0; i < dsm_registry.tgrph_count; i++) {
		for (int j = 0; j < dsm_registry.tgrph_line_counts[i]; j++) {
			const dsm_tgrph_line_t *l = &dsm_registry.tgrph_lines[i][j];

			if (l->data_id != data_id) {
				continue;
			}
			for (size_t k = 0; k < sdu_session.request.tgrphList_len; k++) {
				struct dashio_ddm_sdu_tgrph_rx *t = &sdu_session.request.tgrphList[k];

				for (size_t m = 0; m < t->lineList_len && strcmp(t->controlID, l->control_id) == 0; m++) {
					if (strcmp(t->lineList[m].id, l->line_id) == 0) {
						t->lineList[m].ts = 0;
					}
				}
			}
			return snprintf(buf, buf_len, "{\"type\":\"TGRPH\",\"id\":\"%s\",\"lineID\":\"%s\",\"action\":\"delete\"}",
					l->control_id, l->line_id);
		}
	}
	for (int i = 0; i < dsm_registry.map_count; i++) {
		const dsm_map_track_t *t = &dsm_registry.map_tracks[i];

		if (t->data_id != data_id) {
			continue;
		}
		for (size_t k = 0; k < sdu_session.request.mapList_len; k++) {
			struct dashio_ddm_sdu_map_rx *m = &sdu_session.request.mapList[k];

			for (size_t n = 0; n < m->trackList_len && strcmp(m->controlID, t->control_id) == 0; n++) {
				if (strcmp(m->trackList[n].id, t->track_id) == 0) {
					m->trackList[n].ts = 0;
				}
			}
		}
		return snprintf(buf, buf_len, "{\"type\":\"MAP\",\"id\":\"%s\",\"trackID\":\"%s\",\"action\":\"delete\"}",
				t->control_id, t->track_id);
	}
	for (int i = 0; i < dsm_registry.log_count; i++) {
		const dsm_log_t *log = &dsm_registry.logs[i];

		if (log->data_id != data_id) {
			continue;
		}
		for (size_t k = 0; k < sdu_session.request.logList_len; k++) {
			if (strcmp(sdu_session.request.logList[k].controlID, log->control_id) == 0) {
				sdu_session.request.logList[k].ts = 0;
			}
		}
		return snprintf(buf, buf_len, "{\"type\":\"LOG\",\"id\":\"%s\",\"action\":\"delete\"}", log->control_id);
	}
	return 0;
}

/*
 * The next UPDATE: controlInfo, then the stored entries the server hasn't got, from scan_index.
 * A delete marker leads an UPDATE, as an extra controlInfo entry with no data, so the server
 * (which applies deletes before storing data) clears the line, track or log before the values
 * stored after it. A marker after values ends the UPDATE before it.
 */
static void dsm_sdu_send_next_packet(void)
{
	char *p = tx_buf;
	size_t remaining = MAX_OUT_BUFFER_SIZE;
	int len;
	bool first_entry = true;
	bool has_deletes = false;
	char *json_start = NULL; /* The hash covers the JSON from here */
#define APPEND(...)                                                                                                                                                                                    \
	do {                                                                                                                                                                                           \
		len = snprintf(p, remaining, __VA_ARGS__);                                                                                                                                             \
		if (len < 0 || (size_t)len >= remaining) {                                                                                                                                             \
			LOG_ERR("dsm_sdu_send_next_packet: buffer full");                                                                                                                              \
			goto send_packet;                                                                                                                                                              \
		}                                                                                                                                                                                      \
		p += len;                                                                                                                                                                              \
		remaining -= len;                                                                                                                                                                      \
	} while (0)

	/* Build packet header */
	APPEND("\t%s\tDATA\tSDU\tUPDATE\t", dashio_device.device_id);

	json_start = p;

rebuild:
	has_deletes = false;

	/* JSON start with controlInfo, less its closing ']': delete entries may follow */
	APPEND("{\"controlInfo\":");
	len = snprintf(p, remaining, "%.*s", (int)dsm_registry.control_info_json_len - 1, dsm_registry.control_info_json);
	if (len < 0 || (size_t)len >= remaining) {
		LOG_ERR("controlInfo too large for buffer");
		sdu_session.state = SDU_SESSION_IDLE;
		sdu_session_ended(-EMSGSIZE);
		return;
	}
	p += len;
	remaining -= len;

	/* Delete markers at the start: an entry each */
	while (sdu_session.scan_index != dsm_store.meta.head_index) {
		struct dsm_entry *entry = sdu_read_entry(sdu_session.scan_index);

		if (entry == NULL || entry->control_type != DASHIO_DSM_DELETE) {
			break;
		}
		char info[2 * DASHIO_MAX_CONTROL_ID_SIZE + 96];
		int info_len = sdu_delete_info(entry->data_id, info, sizeof(info));

		if (info_len > 0) {
			if ((size_t)info_len + 64 >= remaining) {
				break; /* The next UPDATE has it */
			}
			APPEND("%s%s", dsm_registry.control_info_json_len > 2 ? "," : "", info);
			LOG_INF("SDU delete: %s", info);
			has_deletes = true;
		} else {
			LOG_WRN("Delete for an unregistered line, track or log — skipping");
		}
		sdu_session.packet_end_ts = entry->timestamp;
		sdu_session.scan_index = (sdu_session.scan_index + 1) % MAX_ENTRIES;
	}
	APPEND("],\"data\":[");

	LOG_INF("After header+controlInfo: used=%u remaining=%u", (uint32_t)(p - tx_buf), remaining);

	/* Walk NVS from scan_index to head_index */
	while (sdu_session.scan_index != dsm_store.meta.head_index) {

		memset(sdu_entry_buf, 0, sizeof(sdu_entry_buf));

		struct dsm_entry *entry = sdu_read_entry(sdu_session.scan_index);

		if (entry == NULL) {
			sdu_session.scan_index = (sdu_session.scan_index + 1) % MAX_ENTRIES;
			continue;
		}

		if (entry->control_type == DASHIO_DSM_DELETE) {
			if (first_entry && !has_deletes) {
				/* Only skipped entries so far: start again, with the delete leading */
				p = json_start;
				remaining = MAX_OUT_BUFFER_SIZE - (size_t)(json_start - tx_buf);
				goto rebuild;
			}
			goto send_packet; /* It leads the next UPDATE */
		}

		/* Skip entries older than or equal to the per-control timestamp */
		bool skip = false;
		int ctrl_info_idx = -1;

		switch (entry->control_type) {
		case DASHIO_DSM_TGRPH:
			for (int i = 0; i < dsm_registry.tgrph_count && !skip; i++) {
				for (int j = 0; j < dsm_registry.tgrph_line_counts[i]; j++) {
					if (entry->data_id == dsm_registry.tgrph_lines[i][j].data_id) {
						for (size_t k = 0; k < sdu_session.request.tgrphList_len; k++) {
							if (strcmp(sdu_session.request.tgrphList[k].controlID, dsm_registry.tgrph_lines[i][j].control_id) == 0) {
								for (size_t l = 0; l < sdu_session.request.tgrphList[k].lineList_len; l++) {
									if (strcmp(sdu_session.request.tgrphList[k].lineList[l].id, dsm_registry.tgrph_lines[i][j].line_id) == 0) {
										if (entry->timestamp <= sdu_session.request.tgrphList[k].lineList[l].ts) {
											skip = true;
										}
										break;
									}
								}
							}
						}
						ctrl_info_idx = dsm_registry.tgrph_lines[i][j].control_info_idx;
						break;
					}
				}
			}
			break;

		case DASHIO_DSM_MAP:
			for (int i = 0; i < dsm_registry.map_count; i++) {
				if (entry->data_id == dsm_registry.map_tracks[i].data_id) {
					for (size_t k = 0; k < sdu_session.request.mapList_len; k++) {
						if (strcmp(sdu_session.request.mapList[k].controlID, dsm_registry.map_tracks[i].control_id) == 0) {
							for (size_t l = 0; l < sdu_session.request.mapList[k].trackList_len; l++) {
								if (strcmp(sdu_session.request.mapList[k].trackList[l].id, dsm_registry.map_tracks[i].track_id) == 0 &&
								    entry->timestamp <= sdu_session.request.mapList[k].trackList[l].ts) {
									skip = true;
								}
							}
						}
					}
					ctrl_info_idx = dsm_registry.map_tracks[i].control_info_idx;
					break;
				}
			}
			break;

		case DASHIO_DSM_LOG:
			for (int i = 0; i < dsm_registry.log_count; i++) {
				if (entry->data_id == dsm_registry.logs[i].data_id) {
					for (size_t k = 0; k < sdu_session.request.logList_len; k++) {
						if (strcmp(sdu_session.request.logList[k].controlID, dsm_registry.logs[i].control_id) == 0) {
							if (entry->timestamp <= sdu_session.request.logList[k].ts) {
								skip = true;
							}
						}
					}
					ctrl_info_idx = dsm_registry.logs[i].control_info_idx;
					break;
				}
			}
			break;

		default:
			skip = true;
			break;
		}

		if (skip || ctrl_info_idx < 0) {
			sdu_session.scan_index = (sdu_session.scan_index + 1) % MAX_ENTRIES;
			continue;
		}

		/* Format entry data to string */
		bool format_ok = false;

		switch (entry->control_type) {
		case DASHIO_DSM_TGRPH: {
			if (cbor_decode_TimegraphData(entry->cbor_data, entry->cbor_data_len, &sdu_decode.tgd, NULL) != ZCBOR_SUCCESS) {
				LOG_ERR("Error decoding TimegraphData CBOR at index %u", sdu_session.scan_index);
				break;
			}
			format_ok = timegraph_data_to_string(&sdu_decode.tgd, sdu_entry_buf, sizeof(sdu_entry_buf));
			break;
		}
		case DASHIO_DSM_MAP: {
			if (cbor_decode_MapData(entry->cbor_data, entry->cbor_data_len, &sdu_decode.md, NULL) != ZCBOR_SUCCESS) {
				LOG_ERR("Error decoding MapData CBOR at index %u", sdu_session.scan_index);
				break;
			}
			format_ok = dash_format_mapData(&sdu_decode.md, sdu_entry_buf, sizeof(sdu_entry_buf));
			break;
		}
		case DASHIO_DSM_LOG: {
			if (cbor_decode_LogData(entry->cbor_data, entry->cbor_data_len, &sdu_decode.ld, NULL) != ZCBOR_SUCCESS) {
				LOG_ERR("Error decoding LogData CBOR at index %u", sdu_session.scan_index);
				break;
			}
			format_ok = dash_format_logData(&sdu_decode.ld, sdu_entry_buf, sizeof(sdu_entry_buf));
			break;
		}
		default:
			break;
		}

		if (!format_ok || strlen(sdu_entry_buf) == 0) {
			LOG_WRN("Failed to format entry at index %u type=%d — skipping", sdu_session.scan_index, entry->control_type);
			sdu_session.scan_index = (sdu_session.scan_index + 1) % MAX_ENTRIES;
			continue;
		}

		/* Check if entry fits in remaining buffer space */
		size_t entry_json_len = strlen(sdu_entry_buf) + 64;
		if (entry_json_len >= remaining) {
			goto send_packet;
		}

		/* Append entry to data array */
		char ts_buf[21]; /* max 20 digits + null terminator */
		char *ts_str = u64toa((uint64_t)entry->timestamp, ts_buf);

		/* LOG and MAP data are already JSON objects — no quotes */
		if (entry->control_type == DASHIO_DSM_LOG || entry->control_type == DASHIO_DSM_MAP) {
			APPEND("%s{\"idx\":%d,\"ts\":%s,\"data\":%s}", first_entry ? "" : ",", ctrl_info_idx, ts_str, sdu_entry_buf);
		} else {
			APPEND("%s{\"idx\":%d,\"ts\":%s,\"data\":\"%s\"}", first_entry ? "" : ",", ctrl_info_idx, ts_str, sdu_entry_buf);
		}

		first_entry = false;
		sdu_session.packet_end_ts = entry->timestamp;
		sdu_session.scan_index = (sdu_session.scan_index + 1) % MAX_ENTRIES;
	}

send_packet:
	/* Close JSON — write directly, truncate if necessary */
	if (remaining >= 3) {
		len = snprintf(p, remaining, "]}");
		if (len > 0 && (size_t)len < remaining) {
			p += len;
			remaining -= len;
		}
	}

	if (first_entry && !has_deletes) {
		sdu_session.state = SDU_SESSION_IDLE;
		if (sdu_session.scan_index != dsm_store.meta.head_index) {
			LOG_ERR("SDU entry too large for an UPDATE at index %u", sdu_session.scan_index);
			sdu_session_ended(-EMSGSIZE);
			return;
		}
		/* The server has everything that's left: it's synced, or it would be scanned (and
		 * counted unsent when the ring evicts it) every session */
		LOG_INF("SDU session: no new entries to send");
		dsm_store.meta.last_ack_index = sdu_session.scan_index;
		dsm_store.meta.fully_synced = true;
		loss_reported = false;
		save_metadata(&dsm_store);
		sdu_session_ended(0);
		return;
	}

	/* Compute hash over JSON portion only */
	sdu_session.tx_hash = fnv1a_hash(json_start, p - json_start);

	/* Append tab, hex hash and newline */
	char hash_str[17];
	hash_to_str(sdu_session.tx_hash, hash_str, sizeof(hash_str));
	APPEND("\t%s\n", hash_str);

	/* Explicit null terminator */
	*p = '\0';
	sdu_session.tx_len = p - tx_buf;

	/* Save retry state */
	sdu_session.packet_start_index = sdu_session.scan_index;
	sdu_session.packet_start_ts = sdu_session.scan_timestamp;

	LOG_INF("Sending packet: %u bytes, hash=%08x%08x", sdu_session.tx_len, (uint32_t)(sdu_session.tx_hash >> 32), (uint32_t)(sdu_session.tx_hash & 0xFFFFFFFF));

	dash_dsm_send_cb(tx_buf, &sdu_session.connection);
	k_timer_start(&sdu_ack_timer, K_SECONDS(10), K_NO_WAIT);

#undef APPEND
}

static void dsm_sdu_send_current_packet(void)
{
	if (sdu_session.tx_len == 0) {
		LOG_ERR("dsm_sdu_send_current_packet: no packet to send");
		sdu_session.state = SDU_SESSION_IDLE;

		sdu_session_ended(-EIO);
		return;
	}

	char hash_str[17];
	hash_to_str(sdu_session.tx_hash, hash_str, sizeof(hash_str));

	LOG_INF("Sending packet (retry): %u bytes, hash=%s", sdu_session.tx_len, hash_str);

	/* Rewind scan position to packet start for retry */
	sdu_session.scan_index = sdu_session.packet_start_index;
	sdu_session.scan_timestamp = sdu_session.packet_start_ts;

	dash_dsm_send_cb(tx_buf, &sdu_session.connection);
	k_timer_start(&sdu_ack_timer, K_SECONDS(10), K_NO_WAIT);
}

void dsm_sdu_session_start(dashio_connection_t *connection)
{
	if (sdu_session.state != SDU_SESSION_IDLE) {
		/* The running session ends the upload (dashio_dsm_upload_ended()) */
		LOG_ERR("SDU session already in progress");
		return;
	}

	memcpy(&sdu_session.connection, connection, sizeof(dashio_connection_t));

	dashio_ddm_error_code_t err = parse_ddm_sdu_request_rx(sdu_request_json, &sdu_session.request);
	if (err != DASHIO_DATA_CONTINUE) {
		LOG_ERR("Failed to parse SDU request: %d", err);
		sdu_session_ended(-EINVAL);
		return;
	}

	/* Log what we received */
	LOG_INF("SDU session start: tgrph=%d, map=%d, log=%d", sdu_session.request.tgrphList_len, sdu_session.request.mapList_len, sdu_session.request.logList_len);

	for (size_t i = 0; i < sdu_session.request.tgrphList_len; i++) {
		for (size_t j = 0; j < sdu_session.request.tgrphList[i].lineList_len; j++) {
			LOG_INF("  tgrph[%d] line[%d]: id=%s ts=%lld sendInfo=%d", i, j, sdu_session.request.tgrphList[i].lineList[j].id, (long long)sdu_session.request.tgrphList[i].lineList[j].ts,
				sdu_session.request.tgrphList[i].lineList[j].sendInfo);
		}
	}
	for (size_t i = 0; i < sdu_session.request.logList_len; i++) {
		LOG_INF("  log[%d]: id=%s ts=%lld sendInfo=%d sendAll=%d", i, sdu_session.request.logList[i].controlID, (long long)sdu_session.request.logList[i].ts, sdu_session.request.logList[i].sendInfo,
			sdu_session.request.logList[i].sendAll);
	}

	/* Reset all send_info flags */
	for (int i = 0; i < dsm_registry.tgrph_count; i++) {
		for (int j = 0; j < dsm_registry.tgrph_line_counts[i]; j++) {
			dsm_registry.tgrph_lines[i][j].send_info = false;
		}
	}
	for (int i = 0; i < dsm_registry.map_count; i++) {
		dsm_registry.map_tracks[i].send_info = false;
	}

	/* Set send_info flags from request */
	for (size_t i = 0; i < sdu_session.request.tgrphList_len; i++) {
		for (size_t j = 0; j < sdu_session.request.tgrphList[i].lineList_len; j++) {
			if (sdu_session.request.tgrphList[i].lineList[j].sendInfo) {
				for (int ri = 0; ri < dsm_registry.tgrph_count; ri++) {
					for (int rj = 0; rj < dsm_registry.tgrph_line_counts[ri]; rj++) {
						if (strcmp(dsm_registry.tgrph_lines[ri][rj].control_id, sdu_session.request.tgrphList[i].controlID) == 0 &&
						    strcmp(dsm_registry.tgrph_lines[ri][rj].line_id, sdu_session.request.tgrphList[i].lineList[j].id) == 0) {
							dsm_registry.tgrph_lines[ri][rj].send_info = true;
						}
					}
				}
			}
		}
	}

	for (size_t i = 0; i < sdu_session.request.mapList_len; i++) {
		for (size_t j = 0; j < sdu_session.request.mapList[i].trackList_len; j++) {
			if (sdu_session.request.mapList[i].trackList[j].sendInfo) {
				for (int ri = 0; ri < dsm_registry.map_count; ri++) {
					if (strcmp(dsm_registry.map_tracks[ri].control_id, sdu_session.request.mapList[i].controlID) == 0 &&
					    strcmp(dsm_registry.map_tracks[ri].track_id, sdu_session.request.mapList[i].trackList[j].id) == 0) {
						dsm_registry.map_tracks[ri].send_info = true;
					}
				}
			}
		}
	}

	/* Build controlInfo JSON for first packet — full where sendInfo set */
	build_session_control_info_json();

	/* Find oldest timestamp across all controls — scan start point */
	int64_t scan_from_ts = INT64_MAX;

	for (size_t i = 0; i < sdu_session.request.tgrphList_len; i++) {
		for (size_t j = 0; j < sdu_session.request.tgrphList[i].lineList_len; j++) {
			if (sdu_session.request.tgrphList[i].lineList[j].sendInfo) {
				/* Server has no data — send everything from beginning */
				scan_from_ts = 0;
			} else {
				int64_t ts = sdu_session.request.tgrphList[i].lineList[j].ts;
				if (ts > 0 && ts < scan_from_ts) {
					scan_from_ts = ts;
				}
			}
		}
	}

	for (size_t i = 0; i < sdu_session.request.mapList_len; i++) {
		for (size_t j = 0; j < sdu_session.request.mapList[i].trackList_len; j++) {
			if (sdu_session.request.mapList[i].trackList[j].sendInfo) {
				scan_from_ts = 0;
			} else {
				int64_t ts = sdu_session.request.mapList[i].trackList[j].ts;
				if (ts > 0 && ts < scan_from_ts) {
					scan_from_ts = ts;
				}
			}
		}
	}

	for (size_t i = 0; i < sdu_session.request.logList_len; i++) {
		if (sdu_session.request.logList[i].sendInfo || sdu_session.request.logList[i].sendAll) {
			scan_from_ts = 0;
		} else {
			int64_t ts = sdu_session.request.logList[i].ts;
			if (ts > 0 && ts < scan_from_ts) {
				scan_from_ts = ts;
			}
		}
	}

	if (scan_from_ts == INT64_MAX) {
		LOG_WRN("SDU session: no valid timestamps in request — nothing to send");
		sdu_session_ended(0);
		return;
	}

	LOG_INF("SDU session: scanning from ts=%lld", (long long)scan_from_ts);

	/* Initialise session state */
	sdu_session.scan_timestamp = scan_from_ts;
	sdu_session.packet_start_ts = scan_from_ts;
	sdu_session.scan_index = dsm_store.meta.last_ack_index;
	sdu_session.packet_start_index = dsm_store.meta.last_ack_index;
	sdu_session.packet_end_ts = 0;
	sdu_session.tx_hash = 0;
	sdu_session.tx_len = 0;
	sdu_session.state = SDU_SESSION_WAITING_ACK;

	/* Send first packet */
	dsm_sdu_send_next_packet();
}

void dsm_sdu_session_ack(void)
{
	if (sdu_session.state == SDU_SESSION_IDLE) {
		LOG_WRN("ACK received but no session in progress");
		return;
	}

	sdu_ack_timer_stop();
	LOG_INF("SDU ACK received");

	/* Update last_ack_timestamp and persist */
	dsm_store.meta.last_ack_timestamp = sdu_session.packet_end_ts;
	dsm_store.meta.last_ack_index = sdu_session.scan_index;

	bool session_complete = (sdu_session.scan_index == dsm_store.meta.head_index);
	if (session_complete) {
		/* Everything currently stored has now been confirmed synced —
		 * disambiguates this from head_index having simply wrapped
		 * back onto an unmoved last_ack_index (see store_data_with_dsm_entry). */
		dsm_store.meta.fully_synced = true;
		loss_reported = false;
	}

	save_metadata(&dsm_store);

	if (session_complete) {
		LOG_INF("SDU session complete");
		sdu_session.state = SDU_SESSION_IDLE;
		sdu_session_ended(0);
		return;
	}

	/* After first ACK — rebuild controlInfo with minimal entries only.
	 * Server already has full metadata from first packet. */
	if (sdu_session.state == SDU_SESSION_WAITING_ACK) {
		/* Clear all send_info flags */
		for (int i = 0; i < dsm_registry.tgrph_count; i++) {
			for (int j = 0; j < dsm_registry.tgrph_line_counts[i]; j++) {
				dsm_registry.tgrph_lines[i][j].send_info = false;
			}
		}
		for (int i = 0; i < dsm_registry.map_count; i++) {
			dsm_registry.map_tracks[i].send_info = false;
		}
		build_session_control_info_json();
	}

	/* Send next packet */
	sdu_session.state = SDU_SESSION_WAITING_ACK;
	dsm_sdu_send_next_packet();
}

void dsm_sdu_session_nack(void)
{
	LOG_INF("dsm_sdu_session_nack called, state=%d", sdu_session.state);

	if (sdu_session.state == SDU_SESSION_IDLE) {
		LOG_WRN("NACK received but no session in progress");
		sdu_session_ended(-EPROTO);
		return;
	}

	sdu_ack_timer_stop();

	if (sdu_session.state == SDU_SESSION_WAITING_ACK_RETRY) {
		LOG_ERR("SDU NACK after retry — abandoning session");
		sdu_session.state = SDU_SESSION_IDLE;
		sdu_session_ended(-EIO);
		return;
	}

	LOG_WRN("SDU NACK — retrying packet");
	sdu_session.state = SDU_SESSION_WAITING_ACK_RETRY;
	dsm_sdu_send_current_packet();
}

bool dsm_start(send_callback_t send_callback)
{
	if (send_callback != NULL) {
		dash_dsm_send_cb = send_callback;
	}
	int rc;

	/* Initialize the NVS backend for dsm_store */
	rc = nvs_backend_init(&dsm_store.nvs, NVS_DSM_PARTITION_ID);
	if (rc) {
		LOG_ERR("Failed to initialize settings NVS: %d", rc);
		return false;
	}

	rc = dsm_storage_init();
	if (rc < 0) {
		LOG_ERR("Failed to initialize time series storage: %d", rc);
		return false;
	}

	dsm_task_tid = k_thread_create(&dsm_task_thread_data, dsm_task_stack_area, K_THREAD_STACK_SIZEOF(dsm_task_stack_area), dsm_task_function, NULL, NULL, NULL, DSM_MANAGER_PRIORITY, 0, K_NO_WAIT);
	return true;
}

void dsm_clear_flash(void)
{
	LOG_INF("CLearing Flash");
	reset_nvs();
}

void dsm_task_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	static union dsm_entry_buf queued; // Off the stack
	struct dsm_entry *entry = &queued.entry;

	int ret;
	bool metadata_changed = false;

	LOG_DBG("Dashio storage manager started");

	struct k_poll_event events[] = {
		K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_MSGQ_DATA_AVAILABLE, K_POLL_MODE_NOTIFY_ONLY, &dsm_save_queue, 0),
		K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_SEM_AVAILABLE, K_POLL_MODE_NOTIFY_ONLY, &dsm_sdu_sem_request, 0),
		K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_SEM_AVAILABLE, K_POLL_MODE_NOTIFY_ONLY, &dsm_sdu_sem_ack, 0),
		K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_SEM_AVAILABLE, K_POLL_MODE_NOTIFY_ONLY, &dsm_sdu_sem_nack, 0),
		K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_SEM_AVAILABLE, K_POLL_MODE_NOTIFY_ONLY, &dsm_sdu_sem_timeout, 0),
	};

	while (1) {
		// Wait for data to be available in either queue
		// Set up poll events for both message queues

		ret = k_poll(events, ARRAY_SIZE(events), K_FOREVER);
		if (ret != 0) {
			LOG_ERR("Poll failed with error: %d", ret);
			continue;
		}

		// Check which event was triggered and process accordingly

		// Check save queue (events[0])
		if (events[0].state == K_POLL_STATE_MSGQ_DATA_AVAILABLE) {
			// Reset the event state for next poll
			while (k_msgq_get(&dsm_save_queue, &queued, K_MSEC(1)) == 0) {
				LOG_DBG("Retrieved from queue: timestamp=%lld, data_id=%llu, "
					"type=%d, cbor_data_len=%u",
					entry->timestamp, entry->data_id, entry->control_type, entry->cbor_data_len);
				LOG_HEXDUMP_DBG(entry->cbor_data, entry->cbor_data_len, "CBOR:");
				ret = store_data_with_dsm_entry(&dsm_store, entry);
				if (ret == 0) {
					metadata_changed = true;
					clock_behind_reported = false;
				} else if (ret == -ETIME && !clock_behind_reported) {
					clock_behind_reported = true;
					dashio_app_event(DASHIO_APP_EVT_STORE_CLOCK_BEHIND, NULL, dsm_store.meta.newest_timestamp);
				}
				if (lost_timestamp != 0) {
					dashio_app_event(DASHIO_APP_EVT_STORE_DATA_LOST, NULL, lost_timestamp);
					lost_timestamp = 0;
				}
			}

			if (metadata_changed) {
				ret = save_metadata(&dsm_store);
				if (ret < 0) {
					LOG_ERR("Failed to save metadata after batch: %d", ret);
				} else {
					LOG_DBG("Metadata saved after processing batch");
				}
				metadata_changed = false;
			}
			events[0].state = K_POLL_STATE_NOT_READY;
		}

		// Check retrieve semaphore
		if (events[1].state == K_POLL_STATE_SEM_AVAILABLE) {
			k_sem_take(&dsm_sdu_sem_request, K_NO_WAIT);
			events[1].state = K_POLL_STATE_NOT_READY;

			/* Parse sdu_request_json and start flash walk */
			dsm_sdu_session_start(&sdu_pending_connection);
			atomic_clear(&sdu_request_pending);
		}

		// Check ack semaphore
		if (events[2].state == K_POLL_STATE_SEM_AVAILABLE) {
			k_sem_take(&dsm_sdu_sem_ack, K_NO_WAIT);
			events[2].state = K_POLL_STATE_NOT_READY;

			dsm_sdu_session_ack();
		}

		// Check nack semaphore
		if (events[3].state == K_POLL_STATE_SEM_AVAILABLE) {
			k_sem_take(&dsm_sdu_sem_nack, K_NO_WAIT);
			events[3].state = K_POLL_STATE_NOT_READY;

			dsm_sdu_session_nack();
		}

		// Check ACK timeout semaphore. An ACK/NACK handled above may have
		// reset it, so only act if it can still be taken.
		if (events[4].state == K_POLL_STATE_SEM_AVAILABLE) {
			events[4].state = K_POLL_STATE_NOT_READY;
			if (k_sem_take(&dsm_sdu_sem_timeout, K_NO_WAIT) == 0) {
				dsm_sdu_session_timeout();
			}
		}
	}

	return;
}
