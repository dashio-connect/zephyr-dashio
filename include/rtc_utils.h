#ifndef RTC_UTILS_H
#define RTC_UTILS_H

#include <signal.h>
#include <unistd.h>
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <time.h>
#include <zephyr/posix/sys/time.h>

#ifdef __cplusplus
extern "C" {
#endif

void print_current_time(void);
int get_current_time(char *time_str, size_t time_str_size);
time_t get_time_time_t(void);
uint64_t get_time_ms(void);
uint64_t get_time_us(void);
void set_initial_time(void);
bool set_utc_unix_time(time_t new_time);
bool init_rtc(void);

/**
 * Parse an ISO 8601 UTC timestamp string into a time_t value
 * Format: "YYYY-MM-DDTHH:MM:SSZ"
 *
 * @param iso_str The ISO 8601 formatted string
 * @return time_t value representing seconds since Unix epoch, or -1 on error
 *
 * Note sscanf free version as sscanf crashes the nrf5340
 */
time_t parse_iso8601_utc(const char *iso_str);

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
 * @return bool. True is successful.
 */
bool epoch_to_iso8601(const time_t epoch, char *buffer, size_t buffer_size);

bool restore_time_from_rtc(void);
#ifdef __cplusplus
}
#endif

#endif /* SOLAR_ADC_H */
