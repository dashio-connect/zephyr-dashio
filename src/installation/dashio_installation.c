/*
 * The device's installation (CONFIG_DASHIO_INSTALLATION): its prefix, role, coordinates and
 * metadata, kept in settings, and what happens around the Dash server connection:
 * - A certificate session's topics go under the installation's prefix (the connection asks
 *   dashio_installation_topic_prefix() for each session).
 * - Joining, from the app's UPDATE or the server's SVR_MOVE, keeps the last confirmed prefix as
 *   the previous one and reconnects. If the broker refuses the new control topic the device goes
 * back and reports ERR 423; the first answer to the role report under the new prefix confirms it.
 *   The spec only has this for SVR_MOVE; an UPDATE is a move too here, so a wrong prefix written on
 *   site doesn't cut the device off.
 * - SVR_ROLE after WHO on each connection while the device has a role, again after 60 s without
 *   an answer, doubling to an hour.
 * - A new Dash login from the app clears it.
 * State changes run on the DCM queue; the lock covers the readers on other threads (the
 * connection's, the application's).
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include <dashio_cert.h>
#include <dashio_installation.h>
#include <dashio_internals.h>
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
#include <dashio_mqtt_conn.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
#include <dashio_lte_conn.h>
#endif

LOG_MODULE_REGISTER(dashio_installation, CONFIG_DASHIO_INSTALLATION_LOG_LEVEL);

#define STATE_KEY     "dashio_cfg/ins/state"
#define META_KEY      "dashio_cfg/ins/meta"
#define PREV_META_KEY "dashio_cfg/ins/prev_meta" // The previous installation's, during a move

#define ROLE_RETRY_MIN_S 60
#define ROLE_RETRY_MAX_S 3600

struct ins_record {
	char prefix[DASHIO_INS_PREFIX_LEN]; // "" for the owner's account
	char role[DASHIO_INS_ROLE_LEN];
	uint8_t has_location;
	double lat;
	double lon;
};

/* As stored: the layout must stay the same across firmware updates (a new one, a new version) */
#define STORE_VERSION 1
struct ins_store {
	uint8_t version;
	uint8_t moving;        // prev is where it came from, until the first answer under cur
	uint8_t status;        // enum dashio_ins_status
	uint8_t report_failed; // Went back from a refused prefix: send ERR 423 on the next
			       // connection
	struct ins_record cur;
	struct ins_record prev;
};

static struct ins_store store;
static K_MUTEX_DEFINE(ins_lock);
static uint32_t role_retry_s;

static const char *const status_names[] = {
	[DASHIO_INS_STATUS_NONE] = "",
	[DASHIO_INS_STATUS_ASSIGNED] = "ASSIGNED",
	[DASHIO_INS_STATUS_TAKEN] = "TAKEN",
	[DASHIO_INS_STATUS_NO_ROLE] = "NO_ROLE",
	[DASHIO_INS_STATUS_NOT_INSTALLATION] = "NOT_INSTALLATION",
	[DASHIO_INS_STATUS_MOVE_FAILED] = "MOVE_FAILED",
};

/* An empty store, as on a device that has never been in an installation */
static void store_init(void)
{
	memset(&store, 0, sizeof(store));
	store.version = STORE_VERSION;
}

/* How a prefix is logged: "" is the owner's account */
static const char *prefix_name(const char *prefix)
{
	return (prefix[0] != '\0') ? prefix : "the owner's account";
}

static bool is_moving(void)
{
	bool moving;

	k_mutex_lock(&ins_lock, K_FOREVER);
	moving = store.moving;
	k_mutex_unlock(&ins_lock);
	return moving;
}

void dashio_installation_init(void)
{
	struct ins_store loaded;

	if (settings_load_one(STATE_KEY, &loaded, sizeof(loaded)) == sizeof(loaded) &&
	    loaded.version == STORE_VERSION) {
		loaded.cur.prefix[DASHIO_INS_PREFIX_LEN - 1] = '\0';
		loaded.cur.role[DASHIO_INS_ROLE_LEN - 1] = '\0';
		loaded.prev.prefix[DASHIO_INS_PREFIX_LEN - 1] = '\0';
		loaded.prev.role[DASHIO_INS_ROLE_LEN - 1] = '\0';
		if (loaded.status >= ARRAY_SIZE(status_names)) {
			loaded.status = DASHIO_INS_STATUS_NONE;
		}
		store = loaded;
	} else {
		store_init();
	}
	if (store.cur.prefix[0] != '\0') {
		LOG_INF("Installation %s, role %s%s", store.cur.prefix, store.cur.role,
			store.moving ? ", moving" : "");
	}
}

static int save_state(void)
{
	return settings_save_one(STATE_KEY, &store, sizeof(store));
}

/* The stored metadata under @key into @buf. Returns its length, 0 for none */
static int load_metadata(const char *key, char *buf, size_t size)
{
	ssize_t len = settings_load_one(key, buf, size - 1);

	len = MAX(len, 0);
	buf[len] = '\0';
	return len;
}

static int save_metadata(const char *key, const char *metadata)
{
	if (metadata[0] == '\0') {
		int err = settings_delete(key);

		return err == -ENOENT ? 0 : err;
	}
	return settings_save_one(key, metadata, strlen(metadata));
}

bool dashio_installation_get(struct dashio_installation *ins)
{
	k_mutex_lock(&ins_lock, K_FOREVER);
	memset(ins, 0, sizeof(*ins));
	strcpy(ins->prefix, store.cur.prefix);
	strcpy(ins->role, store.cur.role);
	ins->has_location = store.cur.has_location;
	ins->lat = store.cur.lat;
	ins->lon = store.cur.lon;
	ins->status = store.status;
	ins->moving = store.moving;
	if (store.moving) {
		strcpy(ins->moving_from, store.prev.prefix);
	}
	k_mutex_unlock(&ins_lock);
	return ins->prefix[0] != '\0';
}

int dashio_installation_metadata(char *buf, size_t size)
{
	static char metadata[DASHIO_INS_METADATA_LEN];
	int len;

	k_mutex_lock(&ins_lock, K_FOREVER);
	len = load_metadata(META_KEY, metadata, sizeof(metadata));
	if (len >= (int)size) {
		len = -ENOMEM;
	} else {
		strcpy(buf, metadata);
	}
	k_mutex_unlock(&ins_lock);
	return len;
}

int dashio_installation_topic_prefix(char *out, size_t size)
{
	int err = -ENOENT;

	k_mutex_lock(&ins_lock, K_FOREVER);
	if (store.cur.prefix[0] != '\0' && strlen(store.cur.prefix) < size) {
		strcpy(out, store.cur.prefix);
		err = 0;
	}
	k_mutex_unlock(&ins_lock);
	return err;
}

/* Logged in to the Dash server with the certificate, so under the installation's prefix */
static bool installation_session(void)
{
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	if (dashio_mqtt_cert_login()) {
		return true;
	}
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	if (dashio_lte_cert_login()) {
		return true;
	}
#endif
	return false;
}

/* A new session on the Dash server connection, under the prefix now stored */
static void reconnect(void)
{
#if IS_ENABLED(CONFIG_DASHIO_MQTT)
	dashio_mqtt_restart();
#endif
#if IS_ENABLED(CONFIG_DASHIO_LTE)
	dashio_lte_reopen(); // While connected; after a refused subscription the backoff reconnects
#endif
}

/* An event for the application, from the Dash server connection */
static void server_event(enum dashio_app_event event, int value)
{
	dashio_connection_t conn;

	dashio_conn_dash_server_init(&conn, DASHIO_MQTT_MSG_NONE);
	dashio_app_event(event, &conn, value);
}

static void send_role(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(role_work, send_role);

/* SVR_ROLE until the server answers or the connection goes */
static void send_role(struct k_work *work)
{
	char role[DASHIO_INS_ROLE_LEN];

	ARG_UNUSED(work);
	k_mutex_lock(&ins_lock, K_FOREVER);
	strcpy(role, store.cur.role);
	k_mutex_unlock(&ins_lock);
	if (role[0] == '\0' || !installation_session()) {
		return;
	}
	(void)dashio_ins_send_role(role);
	(void)dashio_work_reschedule(&role_work, K_SECONDS(role_retry_s));
	role_retry_s = MIN(role_retry_s * 2, ROLE_RETRY_MAX_S);
}

int dashio_ins_check(const struct dashio_ins_msg *ins, enum dashio_ins_change change)
{
	static const char hex[] = "0123456789abcdef";
	const char *p;

	if (ins->error != 0) {
		return -ins->error;
	}
	/* Home to the owner's account (unassigned, or the installation retired): no role */
	if (change == DASHIO_INS_SET_BY_MOVE && ins->prefix[0] == '\0') {
		return ins->role[0] == '\0' ? 0 : -DASHIO_INS_BAD_VALUE;
	}
	/* inst- and 12 lowercase hex digits */
	if (strlen(ins->prefix) != DASHIO_INS_PREFIX_LEN - 1 || strncmp(ins->prefix, "inst-", 5)) {
		return -DASHIO_INS_BAD_VALUE;
	}
	for (p = ins->prefix + 5; *p != '\0'; p++) {
		if (strchr(hex, *p) == NULL) {
			return -DASHIO_INS_BAD_VALUE;
		}
	}
	/* 1 to 32 letters, digits, '-', '_' and '.' */
	if (ins->role[0] == '\0') {
		return -DASHIO_INS_BAD_VALUE;
	}
	for (p = ins->role; *p != '\0'; p++) {
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
		      (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.')) {
			return -DASHIO_INS_BAD_VALUE;
		}
	}
	if (ins->has_lat != ins->has_lon ||
	    (ins->has_lat &&
	     (ins->lat < -90.0 || ins->lat > 90.0 || ins->lon < -180.0 || ins->lon > 180.0))) {
		return -DASHIO_INS_BAD_VALUE;
	}
	return 0;
}

int dashio_ins_set(const struct dashio_ins_msg *ins, enum dashio_ins_change change)
{
	static char prev_metadata[DASHIO_INS_METADATA_LEN];
	struct dashio_cert_info info;
	struct ins_store old;
	int err = 0;

	dashio_cert_get_info(&info);
	if (info.state != DASHIO_CERT_STATE_CERT) {
		return -DASHIO_INS_NO_CERT; // An installation account has no password
	}
	k_mutex_lock(&ins_lock, K_FOREVER);
	if (change == DASHIO_INS_SET_BY_MOVE && strcmp(store.cur.prefix, ins->prefix) == 0 &&
	    (store.moving || ins->prefix[0] == '\0')) {
		k_mutex_unlock(&ins_lock);
		return -EALREADY; // The server sends it again after each WHO while the move is
				  // pending
	}
	old = store;
	/* Where it goes back to: the last prefix the server confirmed, so it's kept through a move
	 * already going. Taking the unconfirmed one could leave nowhere to go back to. */
	if (!store.moving) {
		store.prev = store.cur;
		(void)load_metadata(META_KEY, prev_metadata, sizeof(prev_metadata));
		err = save_metadata(PREV_META_KEY, prev_metadata);
	}
	memset(&store.cur, 0, sizeof(store.cur));
	strcpy(store.cur.prefix, ins->prefix);
	strcpy(store.cur.role, ins->role);
	store.cur.has_location = ins->has_lat;
	store.cur.lat = ins->has_lat ? ins->lat : 0.0;
	store.cur.lon = ins->has_lat ? ins->lon : 0.0;
	store.moving = strcmp(store.prev.prefix, store.cur.prefix) != 0;
	if (!store.moving) { // A new role or coordinates in the same installation
		memset(&store.prev, 0, sizeof(store.prev));
		if (err == 0) {
			err = save_metadata(PREV_META_KEY, "");
		}
	}
	store.status = DASHIO_INS_STATUS_NONE;
	store.report_failed = false;
	if (err == 0) {
		err = save_metadata(META_KEY, ins->metadata);
	}
	if (err == 0) {
		err = save_state();
	}
	if (err != 0) {
		LOG_ERR("Installation not saved: %d", err);
		store = old;
		k_mutex_unlock(&ins_lock);
		return -DASHIO_INS_STORE_FAILED;
	}
	if (store.cur.prefix[0] == '\0') {
		LOG_INF("Moved home to the owner's account");
	} else {
		LOG_INF("%s installation %s, role %s",
			change == DASHIO_INS_SET_BY_MOVE ? "Moved to" : "Joined", store.cur.prefix,
			store.cur.role);
	}
	k_mutex_unlock(&ins_lock);
	(void)k_work_cancel_delayable(&role_work);
	reconnect();
	return 0;
}

/*
 * The broker refused the new prefix, or the server said it isn't an installation: back to the
 * previous one, ERR 423 on the next connection. Refused with no move to go back from, the device
 * stays (the broker also refuses when its database can't be read: a fleet mustn't leave at once),
 * reconnecting with a backoff capped at an hour, until it's set again on site or by the server.
 */
static void go_back(struct k_work *work)
{
	static char metadata[DASHIO_INS_METADATA_LEN];
	bool went_back = false;

	ARG_UNUSED(work);
	k_mutex_lock(&ins_lock, K_FOREVER);
	if (store.moving) {
		LOG_WRN("%s doesn't work: back to %s", prefix_name(store.cur.prefix),
			prefix_name(store.prev.prefix));
		store.cur = store.prev;
		memset(&store.prev, 0, sizeof(store.prev));
		store.moving = false;
		store.status = DASHIO_INS_STATUS_MOVE_FAILED;
		store.report_failed = true;
		(void)load_metadata(PREV_META_KEY, metadata, sizeof(metadata));
		if (save_metadata(META_KEY, metadata) != 0 || save_state() != 0) {
			LOG_ERR("Going back not saved"); // Goes back again after a restart
		}
		(void)settings_delete(PREV_META_KEY);
		went_back = true;
	} else {
		LOG_ERR("The broker refused %s's control topic, with no move to go back from",
			prefix_name(store.cur.prefix));
		if (store.status != DASHIO_INS_STATUS_MOVE_FAILED) {
			store.status = DASHIO_INS_STATUS_MOVE_FAILED;
			(void)save_state();
		}
	}
	k_mutex_unlock(&ins_lock);
	if (went_back) {
		server_event(DASHIO_APP_EVT_INSTALLATION_SET, DASHIO_INS_SET_BACK);
		reconnect();
	}
}
static K_WORK_DEFINE(go_back_work, go_back);

bool dashio_installation_topic_refused(void)
{
	bool moving = is_moving(); /* Before go_back() ends the move */

	(void)dashio_work_submit(&go_back_work);
	return moving;
}

void dashio_ins_role_answer(const struct dashio_ins_msg *ins)
{
	enum dashio_ins_status status = DASHIO_INS_STATUS_NONE;
	bool confirmed;

	for (size_t i = DASHIO_INS_STATUS_ASSIGNED; i <= DASHIO_INS_STATUS_NOT_INSTALLATION; i++) {
		if (strcmp(ins->status, status_names[i]) == 0) {
			status = i;
		}
	}
	if (status == DASHIO_INS_STATUS_NONE) {
		LOG_WRN("Role report answer %s unknown", ins->status);
		return;
	}
	k_mutex_lock(&ins_lock, K_FOREVER);
	if (strcmp(ins->role, store.cur.role) != 0) {
		k_mutex_unlock(&ins_lock);
		LOG_WRN("Role report answer for %s, not %s", ins->role, store.cur.role);
		return;
	}
	(void)k_work_cancel_delayable(&role_work);
	if (store.moving && status == DASHIO_INS_STATUS_NOT_INSTALLATION) {
		/* Retired during the move: as a refused one */
		k_mutex_unlock(&ins_lock);
		LOG_WRN("%s isn't an installation", store.cur.prefix);
		go_back(NULL);
		return;
	}
	/* The move is done once the server has heard from the device under the new prefix, even if
	 * the role turned out to be taken */
	confirmed = store.moving;
	if (confirmed) {
		memset(&store.prev, 0, sizeof(store.prev));
		store.moving = false;
		(void)settings_delete(PREV_META_KEY);
	}
	if (confirmed || store.status != status) {
		store.status = status;
		if (save_state() != 0) {
			LOG_ERR("Role report answer not saved");
		}
	}
	k_mutex_unlock(&ins_lock);
	LOG_INF("Role %s: %s%s", ins->role, ins->status, confirmed ? ", move confirmed" : "");
	if (status != DASHIO_INS_STATUS_ASSIGNED) {
		LOG_WRN("Unassigned: an administrator settles it on the server, or on site");
	}
	server_event(DASHIO_APP_EVT_INSTALLATION_STATUS, status);
}

int dashio_ins_info_json(char *out, size_t size)
{
	char owner[DASHIO_SERVER_USERNAME_LEN];
	struct dashio_installation ins;
	const char *prefix;
	int len;

	(void)dashio_installation_get(&ins);
	if (dashio_server_username(owner, sizeof(owner)) != 0) {
		owner[0] = '\0';
	}
	prefix = ins.prefix[0] != '\0' ? ins.prefix : owner;
	len = snprintk(out, size, "{\"action\":\"INFO\",\"prefix\":\"%s\",\"role\":\"%s\"", prefix,
		       ins.role);
	if (ins.has_location && len < (int)size) {
		len += snprintk(out + len, size - len, ",\"lat\":%.7f,\"lon\":%.7f", ins.lat,
				ins.lon);
	}
	if (len < (int)size) {
		len += snprintk(out + len, size - len, ",\"status\":\"%s\"",
				status_names[ins.status]);
	}
	if (ins.moving && len < (int)size) {
		len += snprintk(out + len, size - len, ",\"movingFrom\":\"%s\"",
				ins.moving_from[0] != '\0' ? ins.moving_from : owner);
	}
	if (len < (int)size) {
		len += snprintk(out + len, size - len, "}");
	}
	return len < (int)size ? len : -ENOMEM;
}

/* Nothing stored, as on a device that has never been in an installation. Under ins_lock. */
static void reset_store(void)
{
	store_init();
	(void)settings_delete(STATE_KEY);
	(void)settings_delete(META_KEY);
	(void)settings_delete(PREV_META_KEY);
}

/* Out of any installation: only the certificate stays. Returns true if it was in one. */
static bool leave(void)
{
	bool had = false;

	k_mutex_lock(&ins_lock, K_FOREVER);
	if (store.cur.prefix[0] != '\0' || store.moving) {
		had = true;
		reset_store();
	}
	k_mutex_unlock(&ins_lock);
	if (had) {
		(void)k_work_cancel_delayable(&role_work);
		server_event(DASHIO_APP_EVT_INSTALLATION_SET, DASHIO_INS_SET_CLEARED);
	}
	return had;
}

void dashio_installation_clear(void)
{
	if (leave()) {
		LOG_INF("New Dash login: left the installation");
		return;
	}
	/* In none, but a refused move's MOVE_FAILED (and its ERR 423) would outlive the login it
	 * was for: the status is the last role report's answer, and there's been none (dash#172) */
	k_mutex_lock(&ins_lock, K_FOREVER);
	if (store.status != DASHIO_INS_STATUS_NONE || store.report_failed) {
		reset_store();
		LOG_INF("New Dash login: installation status cleared");
	}
	k_mutex_unlock(&ins_lock);
}

static void move_silent(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(silence_work, move_silent);

/* Connected during a move, and nothing from the server since: the broker refused the topic */
static void move_silent(struct k_work *work)
{
	ARG_UNUSED(work);
	if (is_moving() && installation_session()) {
		LOG_WRN("Nothing from the server for %d s under the new prefix: taken as refused",
			DASHIO_INS_MOVE_SILENCE_S);
		go_back(NULL);
	}
}

void dashio_installation_server_heard(void)
{
	bool going_home;

	if (!k_work_delayable_is_pending(&silence_work)) {
		return; // Not checking a move
	}
	(void)k_work_cancel_delayable(&silence_work);
	k_mutex_lock(&ins_lock, K_FOREVER);
	going_home = store.moving && store.cur.prefix[0] == '\0';
	k_mutex_unlock(&ins_lock);
	if (going_home && leave()) {
		/* Home, and the server hears it there: there's no role to report */
		LOG_INF("Moved home: left the installation");
	}
}

static void server_connected(void)
{
	bool report_failed;
	bool moving;
	bool has_role;

	if (!installation_session()) {
		return; // The password login, or a transport that doesn't use the prefix
	}
	k_mutex_lock(&ins_lock, K_FOREVER);
	report_failed = store.report_failed;
	has_role = store.cur.role[0] != '\0';
	moving = store.moving;
	k_mutex_unlock(&ins_lock);
	if (moving) {
		(void)dashio_work_reschedule(&silence_work, K_SECONDS(DASHIO_INS_MOVE_SILENCE_S));
	}
	if (report_failed && dashio_ins_send_move_failed() == 0) {
		k_mutex_lock(&ins_lock, K_FOREVER);
		store.report_failed = false;
		(void)save_state();
		k_mutex_unlock(&ins_lock);
	}
	if (has_role) {
		role_retry_s = ROLE_RETRY_MIN_S;
		(void)dashio_work_reschedule(&role_work, K_NO_WAIT);
	}
}

static void installation_event(const struct dashio_app_event_msg *evt)
{
	switch (evt->event) {
	case DASHIO_APP_EVT_MQTT_CONNECTED:
	case DASHIO_APP_EVT_LTE_CONNECTED:
		server_connected();
		break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
	case DASHIO_APP_EVT_LTE_DISCONNECTED:
		(void)k_work_cancel_delayable(&role_work);
		(void)k_work_cancel_delayable(&silence_work);
		break;
	default:
		break;
	}
}
/* After the server's ONLINE and WHO (0): SVR_ROLE follows WHO */
DASHIO_EVENT_HANDLER_DEFINE(installation, 1, installation_event);
