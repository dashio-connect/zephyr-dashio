#pragma once
/* Host stand-in: what the S2 key store uses from the library */
typedef struct {
	char device_id[16];
} dashio_device_t;
extern dashio_device_t dashio_device;
int dashio_send_announce(const char *message);

/* Events for the application: counted, to check a confirmed key raises one */
enum dashio_app_event {
	DASHIO_APP_EVT_BLE_KEY_CONFIRMED = 13,
};
extern int test_key_confirmed_events;
static inline void dashio_app_event(enum dashio_app_event event, const void *conn, long long value)
{
	(void)conn;
	(void)value;
	if (event == DASHIO_APP_EVT_BLE_KEY_CONFIRMED) {
		test_key_confirmed_events++;
	}
}
