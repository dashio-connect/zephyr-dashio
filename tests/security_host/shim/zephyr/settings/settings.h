#pragma once
/* Host stand-in: one in-memory settings item, with an injectable save failure */
#include <errno.h>
#include <string.h>
#include <sys/types.h>
extern unsigned char test_settings_buf[512];
extern ssize_t test_settings_len;
extern int test_settings_fail_save;
static inline int settings_save_one(const char *name, const void *value, size_t len)
{
	(void)name;
	if (test_settings_fail_save || len > sizeof(test_settings_buf)) {
		return -EIO;
	}
	memcpy(test_settings_buf, value, len);
	test_settings_len = (ssize_t)len;
	return 0;
}
static inline ssize_t settings_load_one(const char *name, void *buf, size_t buf_len)
{
	(void)name;
	if (test_settings_len <= 0) {
		return -ENOENT;
	}
	memcpy(buf, test_settings_buf, (size_t)test_settings_len < buf_len ? (size_t)test_settings_len : buf_len);
	return test_settings_len;
}
static inline int settings_delete(const char *name)
{
	(void)name;
	test_settings_len = 0;
	return 0;
}
