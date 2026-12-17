#pragma once
/* Host stand-in for Zephyr logging */
#include <stdio.h>
#define LOG_MODULE_REGISTER(...)
#define LOG_ERR(fmt, ...) fprintf(stderr, "ERR: " fmt "\n", ##__VA_ARGS__)
#define LOG_WRN(fmt, ...) fprintf(stderr, "WRN: " fmt "\n", ##__VA_ARGS__)
#define LOG_INF(fmt, ...) fprintf(stderr, "INF: " fmt "\n", ##__VA_ARGS__)
