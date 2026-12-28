/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The responder's side of a handshake from another device, such as a member of a secure bus
 * admitting this one (dashio_security.h): the device's own passwords, its S2 keys then the
 * caller's, never S1's built-in key. Only the protocol and the S2 key store, so the host test
 * builds it.
 */

#include <errno.h>
#include <string.h>
#include <zephyr/sys/util.h>

#include <dashio_security.h>
#include <dashio_sec_keys.h> /* Its types: the keys only with CONFIG_DASHIO_SECURITY_S2 */

bool dashio_sec_s2_active(void)
{
#ifdef CONFIG_DASHIO_SECURITY_S2
	return dash_sec_keys_s2_active();
#else
	return false;
#endif
}

#define JOIN_MAX_PASSWORDS 8

/*
 * The passwords a join takes, in order: the S2 keys (current, previous, pending), then the
 * caller's; never S1's built-in key. into[i] for i >= *n_s2 is the caller's [i - *n_s2].
 */
static size_t join_passwords(struct dash_sec_password *into, size_t max,
			     const struct dash_sec_password *passwords, size_t count,
			     struct dash_sec_key_set *keys, size_t *n_s2)
{
	size_t n = 0;

	*n_s2 = 0;
#ifdef CONFIG_DASHIO_SECURITY_S2
	if (dash_sec_keys_get(keys) == 0) {
		into[n].password = (const uint8_t *)keys->primary;
		into[n++].len = strlen(keys->primary);
		for (size_t i = 0; i < keys->num_alts && n < max; i++) {
			into[n].password = (const uint8_t *)keys->alts[i];
			into[n++].len = strlen(keys->alts[i]);
		}
	}
#else
	ARG_UNUSED(keys);
#endif
	*n_s2 = n;
	for (size_t i = 0; i < count && n < max; i++) {
		if (passwords[i].password != NULL && passwords[i].len > 0) {
			into[n++] = passwords[i];
		} else {
			/* Keep the caller's indexes: an empty one never matches */
			into[n].password = NULL;
			into[n++].len = 0;
		}
	}
	return n;
}

int dashio_sec_join_respond(struct dash_sec_session *s, const uint8_t nonce_i[DASH_SEC_NONCE_LEN],
			    const uint8_t pub_i[DASH_SEC_PUB_KEY_LEN],
			    const struct dash_sec_password *passwords, size_t count,
			    uint8_t nonce_r[DASH_SEC_NONCE_LEN],
			    uint8_t pub_r[DASH_SEC_PUB_KEY_LEN])
{
	struct dash_sec_password all[JOIN_MAX_PASSWORDS];
	struct dash_sec_key_set keys = {0};
	size_t n_s2;
	size_t n = join_passwords(all, ARRAY_SIZE(all), passwords, count, &keys, &n_s2);
	size_t first = 0;
	int err;

	while (first < n && all[first].len == 0) {
		first++;
	}
	if (first == n) {
		dash_sec_reset(s);
		err = -ENOENT;
	} else {
		err = dash_sec_responder_connect_bin(s, nonce_i, pub_i, all[first].password,
						     all[first].len, nonce_r, pub_r);
	}
	memset(&keys, 0, sizeof(keys));
	return err;
}

bool dashio_sec_join_verify(struct dash_sec_session *s, const uint8_t tag[DASH_SEC_TAG_LEN],
			    const struct dash_sec_password *passwords, size_t count, int *matched)
{
	struct dash_sec_password all[JOIN_MAX_PASSWORDS];
	struct dash_sec_key_set keys = {0};
	size_t n_s2;
	size_t n = join_passwords(all, ARRAY_SIZE(all), passwords, count, &keys, &n_s2);
	size_t first = 0;
	int alt = -1;

	while (first < n && all[first].len == 0) {
		first++;
	}
	/* The first derived the keys at dashio_sec_join_respond(): the others are alternatives */
	bool ok =
		first < n && dash_sec_verify_tag_alt(s, tag, &all[first + 1], n - first - 1, &alt);
	size_t index = (alt >= 0) ? first + 1 + (size_t)alt : first;

	if (first == n) {
		dash_sec_reset(s);
	}

	if (matched != NULL) {
		*matched = (ok && index >= n_s2) ? (int)(index - n_s2) : -1;
	}
	memset(&keys, 0, sizeof(keys));
	return ok;
}
