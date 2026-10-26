#include <rtc_utils.h>

/* Time helpers for the storage manager. The clock and the hardware RTC are dashio_clock.c's */

LOG_MODULE_REGISTER(rtc_utils, CONFIG_DASHIO_LOG_LEVEL);

/**
 * Get current time as time_t (your existing function)
 */
time_t get_time_time_t(void)
{
	struct timespec ts;
	int ret;

	ret = sys_clock_gettime(SYS_CLOCK_REALTIME, &ts);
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

	ret = sys_clock_gettime(SYS_CLOCK_REALTIME, &ts);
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

	ret = sys_clock_gettime(SYS_CLOCK_REALTIME, &ts);
	if (ret < 0) {
		LOG_ERR("Failed to get time: %d", ret);
		return 0;
	}

	return (uint64_t)(ts.tv_sec) * 1000000 + (uint64_t)(ts.tv_nsec) / 1000;
}


/* Format and print the current time */
void print_current_time(void)
{
	struct timespec ts;
	struct tm *tm_info;
	char time_str[32];
	int ret;

	ret = sys_clock_gettime(SYS_CLOCK_REALTIME, &ts);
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

	ret = sys_clock_gettime(SYS_CLOCK_REALTIME, &ts);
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
