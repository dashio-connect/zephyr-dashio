/*
 * Host test for the S2 key store in src/security/dashio_sec_keys.c: key generation and
 * announcement, promotion on the server's echo, rotation timing and
 * persistence. Run with ./run.sh.
 */
#include "../../src/security/dashio_sec_keys.c" /* Included to reach its statics for "reboot" */

#include <stdio.h>

unsigned char test_settings_buf[512];
ssize_t test_settings_len;
int test_settings_fail_save;
char test_announce[256];
int test_announce_count;
time_t test_now;
int test_key_confirmed_events;

dashio_device_t dashio_device = {.device_id = "DEV1"};

int dashio_send_announce(const char *message)
{
	snprintf(test_announce, sizeof(test_announce), "%s", message);
	test_announce_count++;
	return 0;
}

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } else { printf("ok   %s\n", #c); } } while (0)

static void reboot(void)
{
	memset(&keystore, 0xAA, sizeof(keystore));
	keystore_loaded = false;
}

/* Key from the last announce, which must be "\tDEV1\tSEC\tKEY\t<44 chars>\n" */
static const char *announced_key(void)
{
	static char key[DASH_SEC_KEY_STR_LEN + 1];
	const char *prefix = "\tDEV1\tSEC\tKEY\t";
	size_t plen = strlen(prefix);
	if (strncmp(test_announce, prefix, plen) != 0 || strlen(test_announce) != plen + DASH_SEC_KEY_STR_LEN + 1 || test_announce[plen + DASH_SEC_KEY_STR_LEN] != '\n') {
		return "";
	}
	memcpy(key, test_announce + plen, DASH_SEC_KEY_STR_LEN);
	key[DASH_SEC_KEY_STR_LEN] = '\0';
	return key;
}

int main(void)
{
	struct dash_sec_key_set ks;
	char k1[DASH_SEC_KEY_STR_LEN + 1], k2[DASH_SEC_KEY_STR_LEN + 1];
	const time_t day = 24 * 60 * 60;

	test_now = 1760000000;

	/* New device: S1 until a key is confirmed */
	CHECK(!dash_sec_keys_s2_active());
	CHECK(dash_sec_keys_get(&ks) == -ENOENT);

	/* First MQTT connection generates and announces a key */
	dash_sec_keys_on_mqtt_connected();
	CHECK(test_announce_count == 1);
	strcpy(k1, announced_key());
	CHECK(strlen(k1) == DASH_SEC_KEY_STR_LEN);
	CHECK(!dash_sec_keys_s2_active());

	/* Not confirmed yet: the same key is announced again, also after a reboot */
	dash_sec_keys_on_mqtt_connected();
	CHECK(test_announce_count == 2 && strcmp(announced_key(), k1) == 0);
	reboot();
	dash_sec_keys_on_mqtt_connected();
	CHECK(test_announce_count == 3 && strcmp(announced_key(), k1) == 0);

	/* A non-matching echo is ignored; the matching one promotes the key */
	dash_sec_keys_on_server_key("bm90LXRoZS1yaWdodC1rZXktbm90LXRoZS1yaWdodC1rZXk=");
	CHECK(test_key_confirmed_events == 0); /* A wrong echo raises no event */
	CHECK(!dash_sec_keys_s2_active());
	dash_sec_keys_on_server_key(k1);
	CHECK(dash_sec_keys_s2_active());
	CHECK(test_key_confirmed_events == 1);
	CHECK(dash_sec_keys_get(&ks) == 0 && strcmp(ks.primary, k1) == 0 && ks.num_alts == 0);
	reboot();
	CHECK(dash_sec_keys_s2_active());

	/* Before the interval: nothing announced */
	test_now += 3 * day - 1;
	dash_sec_keys_on_mqtt_connected();
	CHECK(test_announce_count == 3);

	/* Interval reached: new pending key, accepted alongside the current one */
	test_now += 1;
	dash_sec_keys_on_mqtt_connected();
	CHECK(test_announce_count == 4);
	strcpy(k2, announced_key());
	CHECK(strlen(k2) == DASH_SEC_KEY_STR_LEN && strcmp(k2, k1) != 0);
	CHECK(dash_sec_keys_get(&ks) == 0 && strcmp(ks.primary, k1) == 0 && ks.num_alts == 1 && strcmp(ks.alts[0], k2) == 0);

	/* A repeated echo of the old key changes nothing */
	dash_sec_keys_on_server_key(k1);
	CHECK(dash_sec_keys_get(&ks) == 0 && strcmp(ks.primary, k1) == 0);

	/* Confirmed: current is the new key, previous the old one */
	dash_sec_keys_on_server_key(k2);
	CHECK(dash_sec_keys_get(&ks) == 0 && strcmp(ks.primary, k2) == 0 && ks.num_alts == 1 && strcmp(ks.alts[0], k1) == 0);

	/* Confirmed while the clock wasn't set: the interval starts when it is */
	test_now += 3 * day;
	dash_sec_keys_on_mqtt_connected();
	char k3[DASH_SEC_KEY_STR_LEN + 1];
	strcpy(k3, announced_key());
	time_t real_now = test_now;
	test_now = 1000; /* Clock lost */
	dash_sec_keys_on_server_key(k3);
	CHECK(keystore.current_since == 0);
	int before = test_announce_count;
	test_now = real_now + 10 * day; /* Clock set again, long after */
	dash_sec_keys_on_mqtt_connected();
	CHECK(test_announce_count == before && keystore.current_since == test_now);
	test_now = 500; /* And with no clock, nothing rotates */
	dash_sec_keys_on_mqtt_connected();
	CHECK(test_announce_count == before);

	/* A key that can't be saved is never announced */
	test_now = real_now + 20 * day;
	test_settings_fail_save = 1;
	before = test_announce_count;
	dash_sec_keys_on_mqtt_connected();
	CHECK(test_announce_count == before && keystore.pending[0] == '\0');
	test_settings_fail_save = 0;

	/* Corrupt store is discarded */
	test_settings_len = 10;
	reboot();
	CHECK(!dash_sec_keys_s2_active());

	/* Clear returns to S1 */
	dash_sec_keys_on_mqtt_connected();
	dash_sec_keys_on_server_key(announced_key());
	CHECK(dash_sec_keys_s2_active());
	CHECK(dash_sec_keys_clear() == 0 && !dash_sec_keys_s2_active());
	reboot();
	CHECK(!dash_sec_keys_s2_active());

	printf("%s: %d failure(s)\n", fails ? "FAILED" : "PASSED", fails);
	return fails != 0;
}
