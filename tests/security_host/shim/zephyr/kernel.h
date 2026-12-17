#pragma once
/* Host stand-in: the test is single-threaded, so the mutex is a no-op */
#define K_MUTEX_DEFINE(name) int name
#define K_FOREVER 0
#define k_mutex_lock(m, t) ((void)(m), 0)
#define k_mutex_unlock(m) ((void)(m))
