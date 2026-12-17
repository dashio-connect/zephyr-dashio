#pragma once
/* Host stand-in: a controllable realtime clock */
#include <time.h>
extern time_t test_now;
#define SYS_CLOCK_REALTIME 1
static inline int sys_clock_gettime(int clock_id, struct timespec *ts)
{
	(void)clock_id;
	ts->tv_sec = test_now;
	ts->tv_nsec = 0;
	return 0;
}
