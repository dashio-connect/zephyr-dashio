/*
 * Host test for src/security/dashio_sec_join.c: the responder's side of a join, with the S2 key
 * store (dashio_sec_keys.c) and the protocol (dashio_security.c). The device's passwords are its
 * S2 keys and the caller's, never S1's built-in key. Run with ./run.sh.
 */
#include <dashio_security.h>
#include <dashio_sec_keys.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>

unsigned char test_settings_buf[512];
ssize_t test_settings_len;
int test_settings_fail_save;
time_t test_now = 1760000000;
int test_key_confirmed_events;
static char announced[256];

typedef struct {
	char device_id[16];
} dashio_device_t;
dashio_device_t dashio_device = {.device_id = "DEV1"};

int dashio_send_announce(const char *message)
{
	snprintf(announced, sizeof(announced), "%s", message);
	return 0;
}

static int fails;
#define CHECK(c)                                                                                   \
	do {                                                                                       \
		if (!(c)) {                                                                        \
			printf("FAIL line %d: %s\n", __LINE__, #c);                                \
			fails++;                                                                   \
		} else {                                                                           \
			printf("ok   %s\n", #c);                                                   \
		}                                                                                  \
	} while (0)

/* The admitter's side, with password pw: does the new device take it? */
static bool join(const char *pw, const struct dash_sec_password *passwords, size_t count,
		 int *matched, int *respond_err)
{
	struct dash_sec_session ini, dev;
	uint8_t nonce_i[16], pub_i[32], nonce_r[16], pub_r[32], tag[32];

	dash_sec_reset(&dev);
	dash_sec_initiator_start(&ini, nonce_i, pub_i);
	*respond_err =
		dashio_sec_join_respond(&dev, nonce_i, pub_i, passwords, count, nonce_r, pub_r);
	if (*respond_err != 0) {
		return false;
	}
	dash_sec_initiator_finish(&ini, nonce_r, pub_r, (const uint8_t *)pw, strlen(pw), tag);
	return dashio_sec_join_verify(&dev, tag, passwords, count, matched);
}

int main(void)
{
	const char *code = "K7Q2-M9XD-44TR";
	const char *tap = "tap-key-0123456789";
	struct dash_sec_password pws[] = {{(const uint8_t *)code, strlen(code)},
					  {(const uint8_t *)tap, strlen(tap)}};
	int matched, err;

	/* No S2 key and no password: nothing to join with */
	CHECK(!dashio_sec_s2_active());
	CHECK(!join(code, NULL, 0, &matched, &err) && err == -ENOENT);
	CHECK(!join(code, (struct dash_sec_password[]){{NULL, 0}}, 1, &matched, &err) &&
	      err == -ENOENT);

	/* An install code, or an NFC tap's key; not S1's built-in key, not a wrong code */
	CHECK(join(code, pws, 2, &matched, &err) && matched == 0);
	CHECK(join(tap, pws, 2, &matched, &err) && matched == 1);
	CHECK(!join(DASH_SEC_DEFAULT_KEY, pws, 2, &matched, &err) && err == 0 && matched == -1);
	CHECK(!join("K7Q2-M9XD-44TS", pws, 2, &matched, &err));
	/* An empty password the caller gives keeps the others' indexes */
	struct dash_sec_password gap[] = {{NULL, 0}, {(const uint8_t *)tap, strlen(tap)}};
	CHECK(join(tap, gap, 2, &matched, &err) && matched == 1);

	/* With an S2 key: it joins, and the caller's passwords still do */
	char key[DASH_SEC_KEY_STR_LEN + 1];
	dash_sec_keys_on_mqtt_connected();
	snprintf(key, sizeof(key), "%.44s", announced + strlen("\tDEV1\tSEC\tKEY\t"));
	dash_sec_keys_on_server_key(key);
	CHECK(dashio_sec_s2_active());
	CHECK(join(key, NULL, 0, &matched, &err) && matched == -1);
	CHECK(join(code, pws, 2, &matched, &err) && matched == 0);
	CHECK(!join(DASH_SEC_DEFAULT_KEY, pws, 2, &matched, &err));

	/* After a rotation, the previous and pending keys too, as over BLE */
	char key2[DASH_SEC_KEY_STR_LEN + 1];
	test_now += 4 * 24 * 60 * 60;
	dash_sec_keys_on_mqtt_connected();
	snprintf(key2, sizeof(key2), "%.44s", announced + strlen("\tDEV1\tSEC\tKEY\t"));
	CHECK(strcmp(key, key2) != 0);
	CHECK(join(key2, NULL, 0, &matched, &err) && matched == -1); /* pending */
	dash_sec_keys_on_server_key(key2);
	CHECK(join(key2, NULL, 0, &matched, &err)); /* current */
	CHECK(join(key, NULL, 0, &matched, &err));  /* previous */

	printf("%s: %d failure(s)\n", fails ? "FAILED" : "PASSED", fails);
	return fails != 0;
}
