#include <rtc_utils.h>
#include <zephyr/drivers/rtc.h>

LOG_MODULE_REGISTER(rtc_utils, CONFIG_DASHIO_LOG_LEVEL);

static const struct device *rtc;

/**
 * Get current time as time_t (your existing function)
 */
time_t get_time_time_t(void)
{
	struct timespec ts;
	int ret;

	ret = clock_gettime(CLOCK_REALTIME, &ts);
	if (ret < 0) {
		LOG_ERR("Failed to get time: %d", ret);
		return 0;
	}
	return ts.tv_sec;
}

/**
 * Get current time as ms
 */
uint64_t get_time_ms(void)
{
	struct timespec ts;
	int ret;

	ret = clock_gettime(CLOCK_REALTIME, &ts);
	if (ret < 0) {
		LOG_ERR("Failed to get time: %d", ret);
		return 0;
	}

	return (uint64_t)(ts.tv_sec) * 1000 + (uint64_t)(ts.tv_nsec) / 1000000;
}

/**
 * Get current time as us
 */
uint64_t get_time_us(void)
{
	struct timespec ts;
	int ret;

	ret = clock_gettime(CLOCK_REALTIME, &ts);
	if (ret < 0) {
		LOG_ERR("Failed to get time: %d", ret);
		return 0;
	}

	return (uint64_t)(ts.tv_sec) * 1000000 + (uint64_t)(ts.tv_nsec) / 1000;
}

/**
 * Set the system time to a known value (your existing function updated)
 */
bool set_utc_unix_time(time_t new_time)
{
	struct timespec ts = {.tv_sec = new_time, .tv_nsec = 0};

	/* Set system time */
	int ret = clock_settime(CLOCK_REALTIME, &ts);
	if (ret < 0) {
		LOG_ERR("Failed to set system time: %d", ret);
		return false;
	}

	/* Also set the DS3231 hardware RTC */
	struct rtc_time rtc_time;
	gmtime_r(&new_time, (struct tm *)&rtc_time);

	ret = rtc_set_time(rtc, &rtc_time);
	if (ret < 0) {
		LOG_ERR("Failed to set DS3231 RTC: %d", ret);
		return false;
	}

	// Log the time change
	struct tm *timeinfo = localtime(&new_time);
	if (timeinfo) {
		LOG_INF("System and RTC time set to: %04d-%02d-%02d %02d:%02d:%02d UTC", timeinfo->tm_year + 1900, timeinfo->tm_mon + 1, timeinfo->tm_mday, timeinfo->tm_hour, timeinfo->tm_min,
			timeinfo->tm_sec);
	}

	return true;
}

/**
 * Updated set_initial_time function using your set_utc_unix_time
 */
void set_initial_time(void)
{
	struct tm time_info = {
		.tm_year = 125, /* 2025 - 1900 */
		.tm_mon = 4,    /* May (0-based) */
		.tm_mday = 20,  /* 20th */
		.tm_hour = 12,  /* 12 hours */
		.tm_min = 0,    /* 0 minutes */
		.tm_sec = 0     /* 0 seconds */
	};

	time_t initial_time = mktime(&time_info);

	// Use your existing function - it now handles timer updates
	if (!set_utc_unix_time(initial_time)) {
		LOG_ERR("Failed to set initial time");
		return;
	}
	// The clock is not set to the correct time.
	LOG_INF("Initial system time set and storage timer synchronized");
}

bool restore_time_from_rtc(void)
{
	struct rtc_time rtc_time;
	int ret = rtc_get_time(rtc, &rtc_time);

	if (ret < 0) {
		LOG_ERR("Failed to read time from DS3231: %d", ret);
		return false;
	}

	/* Convert RTC time to Unix timestamp */
	struct tm tm_time = {.tm_sec = rtc_time.tm_sec,
			     .tm_min = rtc_time.tm_min,
			     .tm_hour = rtc_time.tm_hour,
			     .tm_mday = rtc_time.tm_mday,
			     .tm_mon = rtc_time.tm_mon,
			     .tm_year = rtc_time.tm_year,
			     .tm_wday = rtc_time.tm_wday,
			     .tm_yday = rtc_time.tm_yday,
			     .tm_isdst = rtc_time.tm_isdst};

	time_t unix_time = mktime(&tm_time);

	/* Set system time from RTC */
	struct timespec ts = {.tv_sec = unix_time, .tv_nsec = 0};
	ret = clock_settime(CLOCK_REALTIME, &ts);

	if (ret < 0) {
		LOG_ERR("Failed to restore system time from RTC: %d", ret);
		return false;
	}
	return true;
}

/* Format and print the current time */
void print_current_time(void)
{
	struct timespec ts;
	struct tm *tm_info;
	char time_str[32];
	int ret;

	ret = clock_gettime(CLOCK_REALTIME, &ts);
	if (ret < 0) {
		LOG_ERR("Failed to get time: %d", ret);
		return;
	}

	tm_info = gmtime(&ts.tv_sec);
	if (!tm_info) {
		LOG_ERR("Failed to convert time");
		return;
	}

	strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", tm_info);
	LOG_INF("Current time: %s.%03ld UTC", time_str, ts.tv_nsec / 1000000);
	return;
}

/* Format and print the current time */
int get_current_time(char *time_str, size_t time_str_size)
{
	struct timespec ts;
	struct tm *tm_info;
	int ret;

	ret = clock_gettime(CLOCK_REALTIME, &ts);
	if (ret < 0) {
		LOG_ERR("Failed to get time: %d", ret);
		return ret;
	}

	tm_info = gmtime(&ts.tv_sec);
	if (!tm_info) {
		LOG_ERR("Failed to convert time");
		return -ENOTSUP;
	}

	strftime(time_str, time_str_size, "%Y-%m-%dT%H:%M:%SZ", tm_info);
	LOG_INF("Current time: %s.%03ld UTC", time_str, ts.tv_nsec / 1000000);
	return 0;
}

bool init_rtc(void)
{
	/* Get RTC device */
	rtc = DEVICE_DT_GET(DT_ALIAS(dashio_rtc));
	if (!device_is_ready(rtc)) {
		LOG_ERR("Error: RTC device %s not ready\n", rtc->name);
		return false;
	}

	LOG_INF("RTC device is ready");

	/* Set up initial time */
	// set_initial_time();
	restore_time_from_rtc();
	print_current_time();
	return true;
}

/**
 * Parse an ISO 8601 UTC timestamp string into a time_t value
 * Format: "YYYY-MM-DDTHH:MM:SSZ"
 *
 * @param iso_str The ISO 8601 formatted string
 * @return time_t value representing seconds since Unix epoch, or -1 on error
 *
 * Note sscanf free version as sscanf crashes the nrf5340
 */
time_t parse_iso8601_utc(const char *timestamp)
{
	if (!timestamp || timestamp[19] != 'Z') {
		return (time_t)-1; // Invalid format
	}

	struct tm tm = {0};

	// Manual substring parsing
	tm.tm_year = (timestamp[0] - '0') * 1000 + (timestamp[1] - '0') * 100 + (timestamp[2] - '0') * 10 + (timestamp[3] - '0') - 1900;
	tm.tm_mon = (timestamp[5] - '0') * 10 + (timestamp[6] - '0') - 1;
	tm.tm_mday = (timestamp[8] - '0') * 10 + (timestamp[9] - '0');
	tm.tm_hour = (timestamp[11] - '0') * 10 + (timestamp[12] - '0');
	tm.tm_min = (timestamp[14] - '0') * 10 + (timestamp[15] - '0');
	tm.tm_sec = (timestamp[17] - '0') * 10 + (timestamp[18] - '0');
	tm.tm_isdst = 0;

	return mktime(&tm); // Safe since system is UTC
}

/**
 * @brief Converts a Unix epoch timestamp to an ISO 8601 UTC string.
 *
 * Converts a time_t value representing seconds since the Unix epoch
 * into a string formatted as "YYYY-MM-DDTHH:MM:SSZ" in UTC time.
 *
 * @param epoch The time value to convert (in seconds since Unix epoch).
 * @param buffer Pointer to the buffer where the resulting string will be stored.
 * @param buffer_size Size of the buffer in bytes. Should be at least 21.
 *
 * @return None. The result is written into the provided buffer.
 */
bool epoch_to_iso8601(const time_t epoch, char *buffer, size_t buffer_size)
{
	struct tm utc_time;

	if (gmtime_r(&epoch, &utc_time) == NULL) { // Convert to UTC time
		return false;
	}

	// Format the time as "YYYY-MM-DDTHH:MM:SSZ"
	return strftime(buffer, buffer_size, "%Y-%m-%dT%H:%M:%SZ", &utc_time) > 0;
}
