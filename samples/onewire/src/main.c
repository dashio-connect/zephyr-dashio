/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The 1-Wire sensor board's temperatures on the Dash server, for testing the board over days.
 *
 * Every CONFIG_APP_READ_INTERVAL seconds the device searches both 1-Wire buses (the board's two
 * DS2482-100s), converts every sensor at once, then reads each DS1820, DS18S20 and DS18B20 found
 * so far by its ROM. The table shows every reading. Each sensor has a line on the time graph, with
 * one reading every storage interval ("Store every" in the app: 1 to 60 min): sent live, and kept
 * in flash and uploaded to the Dash server, so the history has no gaps while the WiFi or the server
 * is down. The table counts each sensor's good and bad reads and each bus's searches; the event log
 * has each run of failures, when it began and when it ended, which the Dash server keeps too.
 *
 * Apart from the WiFi and Dash login, the app sets only the storage interval. A sensor gets the
 * first free slot (T1 to T8) when it's first found, and keeps it: the slots are saved in flash, so
 * a sensor's line stays its own across restarts. A factory reset (hold the BLE button for 10 s)
 * frees them.
 *
 * The sensors are read here, not with Zephyr's ds18b20 driver, for the board's strong pull-up: a
 * parasite-powered sensor's conversion needs it, and the driver doesn't use it.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/w1.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/zbus/zbus.h>
#include <dashio.h>

LOG_MODULE_REGISTER(onewire, LOG_LEVEL_INF);

#define FAMILY_DS18S20 0x10 /* DS1820 and DS18S20 */
#define FAMILY_DS18B20 0x28

#define CMD_CONVERT_T       0x44
#define CMD_READ_SCRATCHPAD 0xbe
#define CMD_READ_POWER      0xb4

#define CONVERSION_MS 750
#define MAX_SENSORS   8
#define GRAPH         "TG1"
#define LOG_ID        "EVENTS"
#define STORE_RATE    "STORE"

/* "Store every": the choices in the app, and their minutes */
static const char *store_rates[] = {"1 min", "5 min", "10 min", "15 min", "30 min", "60 min"};
static const int store_rate_min[] = {1, 5, 10, 15, 30, 60};
BUILD_ASSERT(ARRAY_SIZE(store_rates) == ARRAY_SIZE(store_rate_min));

static const struct device *const buses[] = {
	DEVICE_DT_GET(DT_ALIAS(w1_0)),
	DEVICE_DT_GET(DT_ALIAS(w1_1)),
};
/* Both DS2482s are on one I2C bus */
static const struct device *const i2c = DEVICE_DT_GET(DT_BUS(DT_ALIAS(w1_0)));
BUILD_ASSERT(DT_SAME_NODE(DT_BUS(DT_ALIAS(w1_0)), DT_BUS(DT_ALIAS(w1_1))));

/* Each slot's line colour: for the live line, and by name for the Dash server's store */
static const struct {
	dashio_color_t color;
	const char *name;
} line_colors[MAX_SENSORS] = {
	{DASHIO_COLOR_RED, "red"},       {DASHIO_COLOR_BLUE, "blue"},
	{DASHIO_COLOR_LIME, "lime"},     {DASHIO_COLOR_ORANGE, "orange"},
	{DASHIO_COLOR_PURPLE, "purple"}, {DASHIO_COLOR_AQUA, "aqua"},
	{DASHIO_COLOR_GOLD, "gold"},     {DASHIO_COLOR_PINK, "pink"},
};

/* --- The slots and the storage interval, saved in flash. dashio_init() loads them. --- */

static struct saved_slots {
	uint64_t rom[MAX_SENSORS]; /* 0: free */
	uint8_t bus[MAX_SENSORS];
} saved;

static atomic_t store_rate;    /* Index into store_rates: 1 min until the app sets another */
static atomic_t store_changed; /* Set by the app: store at the next reading, then every interval */

static int slots_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	struct saved_slots loaded;

	if (strcmp(name, "store") == 0) {
		uint8_t rate;

		if (len != sizeof(rate) || read_cb(cb_arg, &rate, sizeof(rate)) != sizeof(rate) ||
		    rate >= ARRAY_SIZE(store_rates)) {
			return -EINVAL;
		}
		atomic_set(&store_rate, rate);
		return 0;
	}
	if (strcmp(name, "slots") != 0) {
		return -ENOENT;
	}
	if (len != sizeof(loaded) || read_cb(cb_arg, &loaded, sizeof(loaded)) != sizeof(loaded)) {
		return -EINVAL; /* Saved by a build with other slots: start again */
	}
	for (int slot = 0; slot < MAX_SENSORS; slot++) {
		if (loaded.bus[slot] >= ARRAY_SIZE(buses)) {
			return -EINVAL;
		}
	}
	saved = loaded;
	return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(onewire, "onewire", NULL, slots_set, NULL, NULL);

static void slots_changed(void)
{
	if (settings_save_one("onewire/slots", &saved, sizeof(saved)) != 0) {
		LOG_ERR("Slots not saved");
	}
}

/* --- What's known about each bus and sensor --- */

struct bus_state {
	bool down;  /* The DS2482 hasn't started: tried again each reading */
	int starts; /* Tries since it first failed */
	uint32_t searches;
	uint32_t failed;
	int found;       /* Devices in the last good search, of any family */
	int err;         /* The last search's error, 0 if it worked */
	bool only_temp;  /* The last good search found only DS18x20s: they convert together */
	bool converting; /* This reading's conversion started on the whole bus */
	bool parasite;   /* ...with the strong pull-up */
	int convert_err; /* ...or failed to start */
};

struct sensor {
	struct w1_rom rom;
	char line_id[3]; /* T1 to T8 */
	char name[24];   /* w1-<bus> <ROM>, as on the console */
	int row;         /* The table row, or -1 */
	uint32_t good;
	uint32_t bad;
	uint32_t run; /* Failures since the last good read */
	int err;      /* The last read's error, 0 if it worked */
	int parasite; /* -1 until known */
};

static struct bus_state bus_states[ARRAY_SIZE(buses)];
static struct sensor sensors[MAX_SENSORS];

static dashio_table_control_t table;
static int row_uptime;
static int row_bus[ARRAY_SIZE(buses)];

static bool slot_used(int slot)
{
	return saved.rom[slot] != 0;
}

static const char *error_text(int err)
{
	switch (err) {
	case -ENODEV:
		return "no answer";
	case -EBADMSG:
		return "CRC error";
	case -EAGAIN:
		return "85 C power-on value";
	case -EIO:
		return "I2C error";
	default:
		return "error";
	}
}

/* --- The event log: sent, and stored for the Dash server --- */

enum event_kind {
	EVENT_INFO,
	EVENT_CHANGE,
	EVENT_FAILED,
	EVENT_RECOVERED,
};

static const struct {
	dashio_color_t color;
	const char *name;
} event_colors[] = {
	[EVENT_INFO] = {DASHIO_COLOR_WHITE, "white"},
	[EVENT_CHANGE] = {DASHIO_COLOR_YELLOW, "yellow"},
	[EVENT_FAILED] = {DASHIO_COLOR_ORANGE, "orange"},
	[EVENT_RECOVERED] = {DASHIO_COLOR_LIME, "lime"},
};

static void log_event(enum event_kind kind, const char *first, const char *format, ...)
{
	char text[64];
	const char *lines[] = {first, text};
	va_list args;

	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);

	if (kind == EVENT_FAILED) {
		LOG_WRN("%s: %s", first, text);
	} else {
		LOG_INF("%s: %s", first, text);
	}
	dashio_send_debug_log(event_colors[kind].color, "%s: %s", first, text);
	dashio_send_event_log(LOG_ID, event_colors[kind].color, lines, ARRAY_SIZE(lines));
	/* False until the Dash server has set the clock */
	(void)dashio_store_event_log(LOG_ID, event_colors[kind].name, (char **)lines,
				     ARRAY_SIZE(lines));
}

/* --- Reading a sensor --- */

static int select_rom(const struct device *bus, const struct w1_rom *rom)
{
	struct w1_peripheral_config cfg = {.rom = *rom};

	return w1_reset_select(bus, &cfg);
}

/* Read Power Supply: 0 for a parasite-powered sensor, 1 for one with VDD */
static int read_power(const struct device *bus, const struct w1_rom *rom)
{
	int ret;

	w1_lock_bus(bus);
	ret = select_rom(bus, rom);
	if (ret == 0) {
		ret = w1_write_byte(bus, CMD_READ_POWER);
	}
	if (ret == 0) {
		ret = w1_read_bit(bus);
	}
	w1_unlock_bus(bus);

	return ret;
}

/* The strong pull-up (PCTLZ, the board's BSS84) carries a parasite-powered sensor's conversion;
 * the DS2482 ends it at the next 1-Wire command. Until Zephyr's DS2484 driver clears its copy of
 * SPU itself, it writes it back before the next Match ROM, and that reset then misreads the
 * presence pulse: so it's cleared here after each conversion.
 */
static int convert(const struct device *bus, bool parasite)
{
	int ret;

	if (parasite) {
		ret = w1_configure(bus, W1_SETTING_STRONG_PULLUP, 1);
		if (ret < 0) {
			return ret;
		}
	}
	return w1_write_byte(bus, CMD_CONVERT_T);
}

static int conversion_done(const struct device *bus, bool parasite)
{
	return parasite ? w1_configure(bus, W1_SETTING_STRONG_PULLUP, 0) : 0;
}

/* Reads a converted sensor: the temperature in thousandths of a degree */
static int read_scratchpad(const struct device *bus, const struct w1_rom *rom, int32_t *milli_c)
{
	uint8_t sp[9];
	int ret;

	ret = select_rom(bus, rom);
	if (ret < 0) {
		return ret;
	}
	ret = w1_write_byte(bus, CMD_READ_SCRATCHPAD);
	if (ret < 0) {
		return ret;
	}
	ret = w1_read_block(bus, sp, sizeof(sp));
	if (ret < 0) {
		return ret;
	}

	if (w1_crc8(sp, 8) != sp[8]) {
		LOG_HEXDUMP_WRN(sp, sizeof(sp), "Scratchpad CRC error");
		return -EBADMSG;
	}

	int16_t raw = (int16_t)sys_get_le16(sp);

	/* The power-on value: the sensor reset during the conversion, e.g. a floating VDD. A real
	 * 85 °C reads the same, which a test bench doesn't see.
	 */
	if ((rom->family == FAMILY_DS18S20 && raw == 0x00aa) ||
	    (rom->family == FAMILY_DS18B20 && raw == 0x0550)) {
		return -EAGAIN;
	}

	if (rom->family == FAMILY_DS18S20) {
		/* 0.5 degree steps; the counts give the extended resolution */
		int32_t per_c = sp[7] ? sp[7] : 16;

		*milli_c = (raw >> 1) * 1000 - 250 + ((per_c - sp[6]) * 1000) / per_c;
	} else {
		*milli_c = (raw * 1000) / 16;
	}
	return 0;
}

/* Converts and reads one sensor on its own */
static int read_temp(const struct device *bus, const struct w1_rom *rom, bool parasite,
		     int32_t *milli_c)
{
	int ret;

	w1_lock_bus(bus);
	ret = select_rom(bus, rom);
	if (ret == 0) {
		ret = convert(bus, parasite);
	}
	if (ret == 0) {
		k_msleep(CONVERSION_MS);
		ret = conversion_done(bus, parasite);
	}
	if (ret == 0) {
		ret = read_scratchpad(bus, rom, milli_c);
	}
	w1_unlock_bus(bus);

	return ret;
}

/*
 * Starts every sensor on a bus converting at once: Skip ROM, then Convert T. Read Power Supply
 * after Skip ROM reads 0 if any device on the bus is parasite powered, and then the strong
 * pull-up carries them all. The bus stays locked until its sensors have been read.
 */
static void start_bus_conversion(int b)
{
	struct bus_state *state = &bus_states[b];
	const struct device *bus = buses[b];
	struct w1_peripheral_config cfg = {0};
	int ret;

	w1_lock_bus(bus);
	state->converting = true;
	ret = w1_skip_rom(bus, &cfg);
	if (ret == 0) {
		ret = w1_write_byte(bus, CMD_READ_POWER);
	}
	if (ret == 0) {
		ret = w1_read_bit(bus);
	}
	if (ret >= 0) {
		state->parasite = (ret == 0);
		ret = w1_skip_rom(bus, &cfg);
	}
	if (ret == 0) {
		ret = convert(bus, state->parasite);
	}
	state->convert_err = ret;
}

static void end_bus_conversion(int b)
{
	struct bus_state *state = &bus_states[b];

	if (state->convert_err == 0) {
		state->convert_err = conversion_done(buses[b], state->parasite);
	}
}

/* --- The slots --- */

static void name_sensor(int slot)
{
	struct sensor *s = &sensors[slot];

	w1_uint64_to_rom(saved.rom[slot], &s->rom);
	snprintf(s->name, sizeof(s->name), "w1-%u %016llx", saved.bus[slot],
		 (unsigned long long)saved.rom[slot]);
}

static void add_row(int slot)
{
	char label[DASHIO_TABLE_MAX_RAW_NAME_LEN];

	snprintf(label, sizeof(label), "%s w1-%u", sensors[slot].line_id, saved.bus[slot]);
	sensors[slot].row = dashio_table_add_row(&table, label, NULL);
}

/* A sensor found by a search: its slot, a new one if it has none */
static void found_sensor(int bus, const struct w1_rom *rom)
{
	uint64_t id = w1_rom_to_uint64(rom);
	int free_slot = -1;

	for (int slot = 0; slot < MAX_SENSORS; slot++) {
		if (saved.rom[slot] == id) {
			if (saved.bus[slot] != bus) {
				saved.bus[slot] = bus;
				slots_changed();
				name_sensor(slot);
				log_event(EVENT_CHANGE, sensors[slot].line_id, "Moved to w1-%d",
					  bus);
			}
			return;
		}
		if (free_slot < 0 && !slot_used(slot)) {
			free_slot = slot;
		}
	}

	if (free_slot < 0) {
		LOG_WRN("w1-%d %016llx: no free slot", bus, (unsigned long long)id);
		return;
	}
	saved.rom[free_slot] = id;
	saved.bus[free_slot] = bus;
	slots_changed();
	name_sensor(free_slot);
	add_row(free_slot);
	log_event(EVENT_INFO, sensors[free_slot].line_id, "New sensor %s", sensors[free_slot].name);
}

struct search {
	struct w1_rom roms[MAX_SENSORS];
	int count;
};

static void search_cb(struct w1_rom rom, void *user_data)
{
	struct search *search = user_data;

	if (search->count < ARRAY_SIZE(search->roms)) {
		search->roms[search->count++] = rom;
	}
}

/*
 * A DS2482 that failed to start (seen after the flash tool reset the ESP32, perhaps in the middle
 * of an I2C transfer): free the I2C bus, in case a chip is holding SDA low, and start it again
 */
static bool bus_ready(int b)
{
	struct bus_state *state = &bus_states[b];
	char name[8];
	int ret;

	if (device_is_ready(buses[b])) {
		return true;
	}
	snprintf(name, sizeof(name), "w1-%d", b);
	if (!state->down) {
		state->down = true;
		log_event(EVENT_FAILED, name, "DS2482 at 0x%02x not started", 0x18 + b);
	}
	state->starts++;
	(void)i2c_recover_bus(i2c);
	ret = device_init(buses[b]);
	if (ret == 0 || ret == -EALREADY) {
		state->down = false;
		log_event(EVENT_RECOVERED, name, "DS2482 started, try %d", state->starts);
		state->starts = 0;
		return true;
	}
	LOG_WRN("%s: DS2482 start failed: %d", name, ret);
	state->err = ret;
	return false;
}

static void search_bus(int b)
{
	struct bus_state *state = &bus_states[b];
	struct search search = {0};
	char name[8];
	int ret;

	snprintf(name, sizeof(name), "w1-%d", b);
	state->searches++;
	ret = w1_search_rom(buses[b], search_cb, &search);
	if (ret < 0) {
		state->failed++;
		if (state->err == 0) {
			log_event(EVENT_FAILED, name, "Search failed: %d", ret);
		}
		state->err = ret;
		return;
	}
	if (state->err != 0) {
		log_event(EVENT_RECOVERED, name, "Search works again");
	}
	if (ret != state->found) {
		log_event(EVENT_CHANGE, name, "%d device%s on the bus, was %d", ret,
			  ret == 1 ? "" : "s", state->found);
	}
	state->err = 0;
	state->found = ret;
	/* More devices than the search kept count as other kinds */
	state->only_temp = (ret > 0 && ret == search.count);

	for (int i = 0; i < search.count; i++) {
		if (search.roms[i].family == FAMILY_DS18S20 ||
		    search.roms[i].family == FAMILY_DS18B20) {
			found_sensor(b, &search.roms[i]);
		} else {
			state->only_temp = false;
		}
	}
}

/* Each reading goes to the table; store: this reading is also the time graph's, live and stored */
static void read_sensor(int slot, bool store)
{
	struct sensor *s = &sensors[slot];
	const struct bus_state *state = &bus_states[saved.bus[slot]];
	const struct device *bus = buses[saved.bus[slot]];
	int32_t mc = 0;
	int ret;

	ret = state->converting ? state->convert_err : 0;
	if (ret == 0) {
		ret = read_power(bus, &s->rom);
	}
	if (ret >= 0) {
		bool parasite = (ret == 0);

		if (s->parasite >= 0 && parasite != s->parasite) {
			log_event(EVENT_CHANGE, s->line_id, "Now %s",
				  parasite ? "parasite powered" : "on VDD");
		}
		s->parasite = parasite;
		if (state->converting) {
			ret = read_scratchpad(bus, &s->rom, &mc);
		} else {
			ret = read_temp(bus, &s->rom, s->parasite, &mc);
		}
	}

	if (ret < 0) {
		s->bad++;
		if (s->run++ == 0) {
			log_event(EVENT_FAILED, s->line_id, "%s (%d)", error_text(ret), ret);
		} else {
			LOG_WRN("%s %s: %s (%d), %u in a row", s->line_id, s->name, error_text(ret),
				ret, s->run);
			dashio_send_debug_log(DASHIO_COLOR_ORANGE, "%s: %s (%d), %u in a row",
					      s->line_id, error_text(ret), ret, s->run);
		}
		s->err = ret;
		return;
	}

	if (s->run > 0) {
		log_event(EVENT_RECOVERED, s->line_id, "Reads again, after %u failure%s", s->run,
			  s->run == 1 ? "" : "s");
	}
	s->good++;
	s->run = 0;
	s->err = 0;
	LOG_INF("%s %s%s: %s%d.%03d C", s->line_id, s->name, s->parasite ? " (parasite)" : "",
		mc < 0 ? "-" : "", abs(mc) / 1000, abs(mc) % 1000);
	dashio_send_debug_log(DASHIO_COLOR_WHITE, "%s %s%s: %s%d.%03d C", s->line_id, s->name,
			      s->parasite ? " (parasite)" : "", mc < 0 ? "-" : "", abs(mc) / 1000,
			      abs(mc) % 1000);

	float celsius = (float)mc / 1000.0f;

	if (store) {
		dashio_send_time_graph_line(GRAPH, s->line_id, s->name, line_colors[slot].color,
					    'L', celsius);
		(void)dashio_store_time_graph_float(GRAPH, s->line_id, celsius);
	}
	if (s->row >= 0) {
		dashio_table_add_data_float(&table, s->row, 0, celsius);
	}
}

/* --- The table --- */

static void table_error(int row, int err)
{
	char text[DASHIO_TABLE_MAX_ITEM_LEN];

	snprintf(text, sizeof(text), "err %d", err);
	dashio_table_add_data(&table, row, 3, text);
}

static void update_table(void)
{
	char text[DASHIO_TABLE_MAX_ITEM_LEN];
	uint32_t s = k_uptime_seconds();

	snprintf(text, sizeof(text), "%ud %02u:%02u", s / 86400, (s / 3600) % 24, (s / 60) % 60);
	dashio_table_add_data(&table, row_uptime, 0, text);

	for (int b = 0; b < ARRAY_SIZE(buses); b++) {
		struct bus_state *state = &bus_states[b];

		snprintf(text, sizeof(text), "%d found", state->found);
		dashio_table_add_data(&table, row_bus[b], 0, text);
		dashio_table_add_data_int(&table, row_bus[b], 1, state->searches - state->failed);
		dashio_table_add_data_int(&table, row_bus[b], 2, state->failed);
		if (state->err != 0) {
			table_error(row_bus[b], state->err);
		} else {
			dashio_table_add_data(&table, row_bus[b], 3, "ok");
		}
	}

	for (int slot = 0; slot < MAX_SENSORS; slot++) {
		struct sensor *s = &sensors[slot];

		if (s->row < 0) {
			continue;
		}
		dashio_table_add_data_int(&table, s->row, 1, s->good);
		dashio_table_add_data_int(&table, s->row, 2, s->bad);
		if (s->err != 0) {
			table_error(s->row, s->err);
		} else {
			dashio_table_add_data(&table, s->row, 3, s->parasite ? "parasite" : "VDD");
		}
	}

	dashio_send_table(&table);
}

/* --- The Dash server connection. A listener runs in the publisher's thread: be quick --- */

static atomic_t server_down_at; /* Uptime in s when it went down; 0 while it's up */
static atomic_t server_back_after;

static void dashio_events(const struct zbus_channel *chan)
{
	const struct dashio_app_event_msg *evt = zbus_chan_const_msg(chan);
	atomic_val_t down;

	switch (evt->event) {
	case DASHIO_APP_EVT_MQTT_CONNECTED:
		LOG_INF("Connected to the Dash server");
		down = atomic_set(&server_down_at, 0);
		if (down != 0) {
			atomic_set(&server_back_after, MAX(1, k_uptime_seconds() - down));
		}
		break;
	case DASHIO_APP_EVT_MQTT_DISCONNECTED:
		LOG_INF("Disconnected from the Dash server");
		atomic_cas(&server_down_at, 0, MAX(1, k_uptime_seconds()));
		break;
	default:
		break;
	}
}
ZBUS_LISTENER_DEFINE(dashio_events_listener, dashio_events);
ZBUS_CHAN_ADD_OBS(dashio_app_event_chan, dashio_events_listener, 0);

/* --- "Store every", from the app --- */

static void store_rate_handler(const dashio_rx_msg_t *msg)
{
	int position = msg->control_data.rx_int_value;

	if (position >= 0 && position < (int)ARRAY_SIZE(store_rates)) {
		uint8_t rate = position;

		atomic_set(&store_rate, rate);
		atomic_set(&store_changed, 1);
		if (settings_save_one("onewire/store", &rate, sizeof(rate)) != 0) {
			LOG_ERR("Storage interval not saved");
		}
		LOG_INF("Storing every %s", store_rates[rate]);
	}
	dashio_send_selector_position(STORE_RATE, atomic_get(&store_rate));
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SELECTOR, STORE_RATE, store_rate_handler);

int main(void)
{
	int64_t next;
	int64_t next_store;

	dashio_init("OneWire", "1-Wire Sensors"); /* Loads the slots and the storage interval too */
	dashio_init_selector(STORE_RATE, atomic_get(&store_rate), store_rates,
			     ARRAY_SIZE(store_rates));

	dashio_table_init(&table, "SENSORS", 4);
	row_uptime = dashio_table_add_row(&table, "Uptime", NULL);
	for (int b = 0; b < ARRAY_SIZE(buses); b++) {
		char label[8];

		snprintf(label, sizeof(label), "w1-%d", b);
		row_bus[b] = dashio_table_add_row(&table, label, NULL);
	}

	/* Every slot's line, in the same order every time: the storage manager keeps each line's
	 * stored values by its place in the list
	 */
	dashio_store_add_log(LOG_ID);
	for (int slot = 0; slot < MAX_SENSORS; slot++) {
		struct sensor *s = &sensors[slot];

		snprintf(s->line_id, sizeof(s->line_id), "T%d", slot + 1);
		strcpy(s->name, s->line_id);
		s->row = -1;
		s->parasite = -1;
		if (slot_used(slot)) {
			name_sensor(slot);
			add_row(slot);
		}
		dashio_store_add_time_graph_line(GRAPH, s->line_id, s->name, "LINE",
						 line_colors[slot].name, 'L');
	}

	LOG_INF("Reading every %d s, storing every %s", CONFIG_APP_READ_INTERVAL,
		store_rates[atomic_get(&store_rate)]);
	next = k_uptime_get();
	next_store = next;
	while (true) {
		atomic_val_t back = atomic_set(&server_back_after, 0);
		int64_t now = k_uptime_get();
		bool store = false;

		if (atomic_set(&store_changed, 0) != 0) {
			next_store = now;
		}
		if (now >= next_store) {
			int64_t every_ms = (int64_t)store_rate_min[atomic_get(&store_rate)] *
					   SEC_PER_MIN * MSEC_PER_SEC;

			store = true;
			next_store += every_ms;
			if (next_store <= now) { /* Fell behind: start again from now */
				next_store = now + every_ms;
			}
		}

		if (back != 0) {
			log_event(EVENT_INFO, "Dash server", "Back after %ld s", (long)back);
		}

		for (int b = 0; b < ARRAY_SIZE(buses); b++) {
			if (bus_ready(b)) {
				search_bus(b);
			}
		}

		/* Both buses convert together, then each sensor is read */
		bool converting = false;
		int64_t started = k_uptime_get();

		for (int b = 0; b < ARRAY_SIZE(buses); b++) {
			if (device_is_ready(buses[b]) && bus_states[b].only_temp) {
				start_bus_conversion(b);
				converting = true;
			}
		}
		if (converting) {
			k_sleep(K_TIMEOUT_ABS_MS(started + CONVERSION_MS));
			for (int b = 0; b < ARRAY_SIZE(buses); b++) {
				if (bus_states[b].converting) {
					end_bus_conversion(b);
				}
			}
		}
		for (int slot = 0; slot < MAX_SENSORS; slot++) {
			if (slot_used(slot) && device_is_ready(buses[saved.bus[slot]])) {
				read_sensor(slot, store);
			}
		}
		for (int b = 0; b < ARRAY_SIZE(buses); b++) {
			if (bus_states[b].converting) {
				bus_states[b].converting = false;
				w1_unlock_bus(buses[b]);
			}
		}
		LOG_DBG("Read in %lld ms", k_uptime_get() - started);
		update_table();

		next += CONFIG_APP_READ_INTERVAL * MSEC_PER_SEC;
		k_sleep(K_TIMEOUT_ABS_MS(next));
	}

	return 0;
}
