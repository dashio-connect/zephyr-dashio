/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* The device's NFC tag (CONFIG_DASHIO_NFC), inside the library: see docs/nfc.md */

#ifndef DASHIO_NFC_H
#define DASHIO_NFC_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A tap key: 32 random bytes, base64url without padding, as it is in the tag's URL */
#define DASHIO_NFC_TAP_KEY_LEN 43

/* The tap keys accepted at once. A new read replaces an unused key before one a handshake used:
 * a phone left lying on the device reads the tag again and again, which mustn't stop the key the
 * app already has from working.
 */
#define DASHIO_NFC_TAP_KEYS 3

/**
 * @brief Start the tag, with the device's ID in its URL.
 *
 * Called by dashio_init() once the device ID is known.
 *
 * @return 0, or a negative error from the NFC library.
 */
int dashio_nfc_init(void);

/**
 * @brief The tap keys a phone has read and that are still accepted.
 *
 * @param keys Filled with up to DASHIO_NFC_TAP_KEYS keys, each terminated.
 * @return How many.
 */
size_t dashio_nfc_tap_keys(char keys[DASHIO_NFC_TAP_KEYS][DASHIO_NFC_TAP_KEY_LEN + 1]);

/**
 * @brief A handshake used this tap key: it stays accepted for another
 *	  CONFIG_DASHIO_NFC_TAP_KEY_TIMEOUT seconds.
 */
void dashio_nfc_tap_key_used(const char *key);

#ifdef __cplusplus
}
#endif

#endif /* DASHIO_NFC_H */
