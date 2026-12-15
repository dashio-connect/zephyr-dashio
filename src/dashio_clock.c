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
 * RTC has power, and publishes DASHIO_APP_EVT_CLOCK_SET.
 */

#include <errno.h>
#include <string.h>
#include <time.h>
#include <zephyr/device.h>
#include <zephyr/logging/log.h>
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

static void rtc_write(time_t utc)
{
	struct rtc_time time;
	int ret;

	if (rtc == NULL) {
		return;
	}
	gmtime_r(&utc, rtc_time_to_tm(&time));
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
	return timeutil_timegm(rtc_time_to_tm(&time));
}
#endif /* CONFIG_DASHIO_RTC */

static time_t clock_now(void)
{
	struct timespec now;

	return sys_clock_gettime(SYS_CLOCK_REALTIME, &now) == 0 ? now.tv_sec : 0;
}

bool dashio_clock_valid(void)
{
	return clock_now() >= DASHIO_VALID_TIME;
}

/* Sets the clock and the RTC, and publishes CLOCK_SET with where the time came from */
static int clock_set(time_t utc, const dashio_connection_t *from, bool write_rtc)
{
	struct timespec now = {.tv_sec = utc};
	int ret;

	if (utc < DASHIO_VALID_TIME) {
		return -EINVAL;
	}
	ret = sys_clock_settime(SYS_CLOCK_REALTIME, &now);
	if (ret != 0) {
		return ret;
	}
#ifdef CONFIG_DASHIO_RTC
	if (write_rtc) {
		rtc_write(utc);
	}
#else
	ARG_UNUSED(write_rtc);
#endif
	dashio_app_event(DASHIO_APP_EVT_CLOCK_SET, from, utc);
	return 0;
}

int dashio_clock_set(time_t utc)
{
	return clock_set(utc, NULL, true);
}

void dashio_clock_init(void)
{
#ifdef CONFIG_DASHIO_RTC
	time_t utc;

	rtc = find_rtc();
	utc = rtc_read();
	if (utc >= DASHIO_VALID_TIME && clock_set(utc, NULL, false) == 0) {
		LOG_INF("Clock set from the RTC: %lld", (long long)utc);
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
	time_t utc = msg->control_data.dsm_request.from_time;
	char reply[DASHIO_MAX_DEVICE_ID_LEN + 8];
	int len;

	if (clock_set(utc, &msg->dashio_from_connection, true) != 0) {
		LOG_WRN("Time not set: %lld", (long long)utc);
		return DASHIO_MSG_DONE;
	}
	LOG_INF("Clock set to %lld by connection type %d, request %s", (long long)utc,
		msg->dashio_from_connection.connection,
		msg->control_data.dsm_request.req_id ? msg->control_data.dsm_request.req_id : "-");
	if (!from_server(msg)) {
		len = make_clk_request_msg(reply, sizeof(reply));
		if (len > 0) {
			(void)dashio_send_message(reply, len, &msg->dashio_from_connection);
		}
	}
	return DASHIO_MSG_DONE;
}
DASHIO_MSG_HANDLER_DEFINE(clock, DASHIO_CONTROL_CLOCK, clock_msg);
