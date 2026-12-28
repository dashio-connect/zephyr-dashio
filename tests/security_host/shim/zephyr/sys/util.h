#pragma once
/* Host stand-in: what the security code uses from Zephyr's util.h */
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define ARG_UNUSED(x) (void)(x)
