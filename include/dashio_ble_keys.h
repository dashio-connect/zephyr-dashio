/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file dashio_ble_keys.h
 * @brief S2 per-device BLE keys, rotated through the Dash server.
 *
 * The device generates a random key, stores it as "pending" and sends
 * \t<id>\tSEC\tKEY\t<key>\n on the MQTT announce topic each time MQTT
 * connects. When the server has stored it, it echoes the same message back on
 * the device's control topic, and the pending key becomes "current" (the old
 * current key becomes "previous"). A new key is generated every
 * CONFIG_DASHIO_BLE_SECURITY_KEY_ROTATION_DAYS.
 *
 * Until a key has been confirmed the device stays at S1 (built-in key). After
 * that, WHO reports S2 and a BLE handshake is accepted with the current,
 * previous or pending key. The key is used as a password in the BLE key
 * derivation as its ASCII base64 text, exactly as sent in SEC KEY.
 */

#ifndef DASHIO_BLE_KEYS_H
#define DASHIO_BLE_KEYS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DASH_SEC_KEY_STR_LEN 44 /* 32 random bytes, base64 */

/* Passwords to try for a BLE handshake, in order */
struct dash_sec_key_set {
	char primary[DASH_SEC_KEY_STR_LEN + 1];
	char alts[2][DASH_SEC_KEY_STR_LEN + 1];
	size_t num_alts;
};

/**
 * @brief True once the server has confirmed a key, i.e. the device is at S2.
 */
bool dash_sec_keys_s2_active(void);

/**
 * @brief Get the passwords for a BLE handshake.
 *
 * At S2: primary is the current key, alternatives are the previous and the
 * pending key (whichever exist).
 *
 * @return 0 on success, -ENOENT if the device isn't at S2 yet (use the S1 key).
 */
int dash_sec_keys_get(struct dash_sec_key_set *keys);

/**
 * @brief Call when MQTT connects to the Dash server.
 *
 * Generates a new pending key if none has been confirmed yet or the current
 * one is due for rotation, and queues SEC KEY for the pending key on the
 * announce topic.
 */
void dash_sec_keys_on_mqtt_connected(void);

/**
 * @brief Handle SEC KEY received from the server (its confirmation echo).
 *
 * Promotes the pending key if it matches; anything else is ignored.
 */
void dash_sec_keys_on_server_key(const char *key);

/**
 * @brief Forget all keys and return to S1. Also happens on a settings erase.
 */
int dash_sec_keys_clear(void);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_BLE_KEYS_H */
