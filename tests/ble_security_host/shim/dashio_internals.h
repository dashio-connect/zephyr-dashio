#pragma once
/* Host stand-in: what the S2 key store uses from the library */
typedef struct {
	char device_id[16];
} dashio_device_t;
extern dashio_device_t dashio_device;
int dashio_send_announce(const char *message);
