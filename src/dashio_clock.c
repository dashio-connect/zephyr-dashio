/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The device's clock, in UTC. It's set by the Dash server (its reply to the CLK the device sends
 * when MQTT connects), by the Dash app (CLK, offered with CLK in the layout's deviceSetup), by the
 * application (dashio_clock_set(), e.g. from GNSS), or at startup from the board's hardware RTC
 * (CONFIG_DASHIO_RTC). Each setting also writes the RTC, so the time survives a reboot while the
 * RTC has power, and publishes DASHIO_APP_EVT_CLOCK_SET. dashio_clock_source() says which set it
 * last, so a bus serves the time only when it came first-hand.
 */

#include <errno.h>
#include <string.h>
#include <time.h>
#include <zephyr/device.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/clock.h>
#include <zephyr/sys/timeutil.h>
#ifdef CONFIG_DASHIO_RTC
#include <zephyr/drivers/rtc.h>
#endif

#include <dashio_internals.h>

LOG_MODULE_REGISTER(dashio_clock, CONFIG_DASHIO_LOG_LEVEL);

#ifdef CONFIG_DASHIO_RTC
/* dashio_rtc first: a board whose rtc alias is the SoC's counter names its battery-backed RTC */
#if DT_NODE_HAS_STATUS_OKAY(DT_ALIAS(dashio_rtc))
#define RTC_NODE DT_ALIAS(dashio_rtc)
#else
#define RTC_NODE DT_ALIAS(rtc)
#endif

static const struct device *rtc;

/* The alias may name a device whose driver isn't built, or that isn't an RTC (e.g. a counter) */
static const struct device *find_rtc(void)
{
	const struct device *dev = device_get_binding(DEVICE_DT_NAME(RTC_NODE));

	if (dev == NULL || !DEVICE_API_IS(rtc, dev)) {
		LOG_WRN("%s isn't an RTC: the clock is kept only while running",
			DEVICE_DT_NAME(RTC_NODE));
		return NULL;
	}
	return dev;
}

/* The fields are copied here, as rtc_time_to_tm() differs between Zephyr releases: a cast up to
 * 4.4, a copy since */
static void rtc_write(time_t utc)
{
	struct rtc_time time;
	struct tm tm;
	int ret;

	if (rtc == NULL) {
		return;
	}
	gmtime_r(&utc, &tm);
	time = (struct rtc_time){
		.tm_sec = tm.tm_sec,
		.tm_min = tm.tm_min,
		.tm_hour = tm.tm_hour,
		.tm_mday = tm.tm_mday,
		.tm_mon = tm.tm_mon,
		.tm_year = tm.tm_year,
		.tm_wday = tm.tm_wday,
		.tm_yday = tm.tm_yday,
		.tm_isdst = tm.tm_isdst,
	};
	ret = rtc_set_time(rtc, &time);
	if (ret != 0) {
		LOG_ERR("RTC not set: %d", ret);
	}
}

/* The RTC's time, or 0 if it has none (e.g. it lost power) */
static time_t rtc_read(void)
{
	struct rtc_time time;

	if (rtc == NULL || rtc_get_time(rtc, &time) != 0) {
		return 0;
	}

	struct tm tm = {
		.tm_sec = time.tm_sec,
		.tm_min = time.tm_min,
		.tm_hour = time.tm_hour,
		.tm_mday = time.tm_mday,
		.tm_mon = time.tm_mon,
		.tm_year = time.tm_year,
	};

	return timeutil_timegm(&tm);
}
#endif /* CONFIG_DASHIO_RTC */

static atomic_t source = ATOMIC_INIT(DASHIO_CLOCK_SOURCE_NONE);

static time_t clock_now(void)
{
	struct timespec now;

	return sys_clock_gettime(SYS_CLOCK_REALTIME, &now) == 0 ? now.tv_sec : 0;
}

bool dashio_clock_valid(void)
{
	return clock_now() >= DASHIO_VALID_TIME;
}

enum dashio_clock_source dashio_clock_source(void)
{
	return (enum dashio_clock_source)atomic_get(&source);
}

/*
 * Sets the clock and, but for the RTC's own time, the RTC, and publishes CLOCK_SET with the
 * connection the time came from
 */
static int clock_set(const struct timespec *utc, enum dashio_clock_source from_source,
		     const dashio_connection_t *from)
{
	int ret;

	if (utc->tv_sec < DASHIO_VALID_TIME || utc->tv_nsec < 0 ||
	    utc->tv_nsec >= (long)NSEC_PER_SEC || from_source == DASHIO_CLOCK_SOURCE_NONE) {
		return -EINVAL;
	}
	ret = sys_clock_settime(SYS_CLOCK_REALTIME, utc);
	if (ret != 0) {
		return ret;
	}
	atomic_set(&source, from_source);
#ifdef CONFIG_DASHIO_RTC
	if (from_source != DASHIO_CLOCK_SOURCE_RTC) {
		rtc_write(utc->tv_sec);
	}
#endif
	dashio_app_event(DASHIO_APP_EVT_CLOCK_SET, from, utc->tv_sec);
	return 0;
}

int dashio_clock_set_from(const struct timespec *utc, enum dashio_clock_source from_source)
{
	if (utc == NULL) {
		return -EINVAL;
	}
	return clock_set(utc, from_source, NULL);
}

int dashio_clock_set(time_t utc)
{
	const struct timespec ts = {.tv_sec = utc};

	return clock_set(&ts, DASHIO_CLOCK_SOURCE_FIRMWARE, NULL);
}

void dashio_clock_init(void)
{
#ifdef CONFIG_DASHIO_RTC
	struct timespec utc = {0};

	rtc = find_rtc();
	utc.tv_sec = rtc_read();
	if (utc.tv_sec >= DASHIO_VALID_TIME &&
	    clock_set(&utc, DASHIO_CLOCK_SOURCE_RTC, NULL) == 0) {
		LOG_INF("Clock set from the RTC: %lld", (long long)utc.tv_sec);
	}
#endif
}

/*
 * The Dash server's reply to the device's CLK (request ID srv_clk, or none). It gets no reply:
 * a CLK to the server asks it for the time again.
 */
static bool from_server(const dashio_rx_msg_t *msg)
{
	const char *req_id = msg->control_data.dsm_request.req_id;

	return dashio_conn_is_dash_server(&msg->dashio_from_connection) &&
	       (req_id == NULL || strcmp(req_id, "srv_clk") == 0);
}

/* CLK, with the time: from the Dash server, or from the Dash app, which wants CLK back */
static enum dashio_msg_result clock_msg(dashio_rx_msg_t *msg)
{
	const struct timespec utc = {.tv_sec = msg->control_data.dsm_request.from_time};
	bool server = from_server(msg);
	char reply[DASHIO_MAX_DEVICE_ID_LEN + 8];
	int len;

	if (clock_set(&utc, server ? DASHIO_CLOCK_SOURCE_SERVER : DASHIO_CLOCK_SOURCE_APP,
		      &msg->dashio_from_connection) != 0) {
		LOG_WRN("Time not set: %lld", (long long)utc.tv_sec);
		return DASHIO_MSG_DONE;
	}
	LOG_INF("Clock set to %lld by connection type %d, request %s", (long long)utc.tv_sec,
		msg->dashio_from_connection.connection,
		msg->control_data.dsm_request.req_id ? msg->control_data.dsm_request.req_id : "-");
	if (!server) {
		len = make_clk_request_msg(reply, sizeof(reply));
		if (len > 0) {
			(void)dashio_send_message(reply, len, &msg->dashio_from_connection);
		}
	}
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(clock, DASHIO_CONTROL_CLOCK, clock_msg);
