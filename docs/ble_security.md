# BLE session security (S1 and S2)

This library implements the **device (responder) side** of the DashIO BLE security protocol that the Dash app uses: a key exchange when a phone connects, then encrypted messages. This page covers how to enable it, how it behaves, and how S2 keys work.

## Enabling it

In the application's `prj.conf`:

```
CONFIG_DASHIO_BLE_SECURITY=y      # S1
CONFIG_DASHIO_BLE_SECURITY_S2=y   # S2 as well; needs a Dash server connection (MQTT or LTE)
```

Both are off by default. With `CONFIG_DASHIO_BLE_SECURITY`:

- `WHO` ends with `\tS1` (or `\tS2`) over BLE. This is how the app learns the security level before the handshake: it sends `WHO` first, and the device's `CONNECT` reply carries only the nonce and public key. On other connections (TCP, MQTT, serial) `WHO` has no level: the Dash app starts the handshake on any connection but MQTT that reports one, and the device only does it over BLE, so a TCP connection that reported `S1` never got as far as the layout.
- A BLE connection gets answers to `WHO`, `CONNECT`, `SEC` and `ENC` only, until it completes the handshake: `CONNECT` with the app's nonce and public key, then `SEC TAG`. Everything else, including `CFG` and control messages, is dropped. A plain `CONNECT` (no nonce and key) is answered with `SEC TAG FAIL`.
- `ENC` messages are decrypted and then handled like plain ones, straight away and with the same check.
- `NAME`, `WIFI`, `DASHIO` and `TCP` replies are sent in **plain text** by default, because the Dash app expects them that way: it times out waiting for an encrypted provisioning reply. `CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES=y` encrypts them separately for each authenticated connection, as the protocol specifies; a connection that hasn't authenticated then doesn't get them. Messages from the app can be encrypted either way, and the application doesn't change.
- TCP, MQTT and serial are unchanged: no handshake, and no security level in `WHO`.

**After turning security on (or off) for a device the Dash app already knows, delete the device in the app and add it again.** The app keeps what it learned about the device, and won't start the handshake for a device it saved as unsecured.

It selects the PSA Crypto features it needs: X25519, HKDF-SHA256, HMAC-SHA256, AES-GCM. On NCS they come from the Oberon driver, on Zephyr main from TF-PSA-Crypto. Measured on the test apps:

| | Flash | RAM |
|---|---|---|
| nRF5340 (S1) | +17 KB | +3.6 KB |
| ESP32-S3 (S1 and S2) | +9 KB code | +3.8 KB internal |

The RAM is mostly larger thread stacks (`CONFIG_DASHIO_DCM_STACK_SIZE` defaults to 4096 rather than 3072, as the key exchange runs on the DCM thread), a 250-byte session per BLE client, and `CONFIG_DASHIO_RX_STRINGS_SIZE` rising to 320 so an `ENC` message fits a DCM slot. No heap is used.

## S2: per-device keys from the Dash server

`CONFIG_DASHIO_BLE_SECURITY_S2` replaces the built-in S1 key with a random per-device key that rotates every `CONFIG_DASHIO_BLE_SECURITY_KEY_ROTATION_DAYS` (default 3). The Dash app reads `S2` in `WHO` and downloads the device's key from the Dash server, which it can only do on the device's own Dash account: so only phones on that account can connect over BLE.

### How it works

1. When the device connects to the Dash server, if the device has no confirmed key, or its current key is older than the rotation interval, it generates a **pending** key and saves it to settings.
2. While a pending key exists, the device sends it to the server on every connection, on the announce topic `<username>/<deviceID>/announce`:
   ```
   \t<deviceID>\tSEC\tKEY\t<key>\n
   ```
3. The server stores the key and echoes the same message back on `<username>/<deviceID>/control`. If the echoed key matches the pending one, the device promotes it: pending becomes **current**, and the old current becomes **previous**.
4. If the echo never arrives (for example, an LTE session ends first), the same pending key is sent again on the next connection, including after a reboot. A new key is never generated while one is pending. The server stores and echoes a re-sent key just like a new one, so a lost echo is recovered on the next connection.

Until the first key is confirmed (a new device, or after a factory reset), the device stays at **S1** with the built-in key, so it can still be given its Dash credentials over BLE. Once a key is confirmed, `WHO` reports **S2**.

The keys belong to the Dash account that confirmed them. When the app sets a Dash login for a **different account**, the device forgets them and goes back to S1: the old owner can't keep connecting with their key, and the new owner, who couldn't fetch it, can connect. A new key is made and confirmed at the new account's first server connection. A new password for the same account keeps the keys. `DASHIO_APP_EVT_DASH_LOGIN_SET`'s `value` is 1 when the account changed.

### What the device accepts at S2

The BLE handshake succeeds with the **current** key, the **previous** key (so a phone that hasn't refreshed since the last rotation still connects), or the **pending** key (the server may have stored it, and the app fetched it, before the echo reaches the device). The device derives the session keys with the current key at `CONNECT`, and tries the other two at `SEC TAG` if the tag doesn't match.

### Contract for the server and app

- **Key format:** 32 random bytes, standard base64 with padding: a 44-character string.
- **Password in the key derivation:** the key's **ASCII text**, exactly as sent in `SEC KEY` (44 bytes), not the decoded 32 bytes.
- **Server:** store the key and echo `\t<deviceID>\tSEC\tKEY\t<key>\n` on the device's control topic once it's stored, every time, including when the same key is sent again. The server keeps only the latest key per device. That's enough, because the device also accepts its previous and pending keys (see above), which covers both a phone with an older cached key and a key the server has stored before its echo reached the device.
- **App:** read the security level from `WHO`. When it reports `S2`, fetch the device's latest key from the server and use it for the handshake. On `SEC TAG FAIL`, retry from `CONNECT` with older cached keys. When `WHO` reports `S1`, use `DDK56038471`.

### Clock and storage

- Rotation needs the device clock, which the Dash server sets on each connection (`CLK`). Before the clock is set, no rotation is due. If a key is confirmed while the clock isn't set, its interval starts once it is.
- The keys are one settings item, `dashio/sec_keys`. Erasing settings returns the device to S1 after a reboot; `dash_sec_keys_clear()` does it straight away.
- The previous key stays valid until the next rotation, so a key can be used for up to two rotation intervals.

## Where the code is

| File | Contents |
|---|---|
| `src/ble/dashio_ble_security.c`, `include/dashio_ble_security.h` | The protocol: key exchange, key derivation, tag check, `ENC` encrypt and decrypt with replay rejection. Plain C over the PSA Crypto API. |
| `src/ble/dashio_ble_secure_link.c` | The DCM's side: the `CONNECT`/`SEC TAG` handshake, decrypting `ENC` and handling the result in place, holding back an unauthenticated connection's messages, and which messages are private; S2's `SEC KEY` on each Dash server connection, and the server's echo, which isn't passed to the app. |
| `src/ble/dashio_ble_peripheral.c` | A session per BLE client, reset on connect, on disconnect and when a handle is reused. With `CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES`, the BLE thread encrypts private replies for each connection as it sends them. |
| `src/dashio_connection_manager.c` | Passes BLE messages to the above. |
| `src/dashio_msg_formatters.c` | The security level in `WHO`, over BLE. |
| `src/ble/dashio_ble_keys.c`, `include/dashio_ble_keys.h` | S2 key store: generating, announcing, promoting on the server's echo, rotation. |

## Behaviour details

None of these change the protocol:

- **With encrypted replies, nothing falls back to plain text.** A private reply that can't be encrypted (for example over 200 bytes) isn't sent, and a warning is logged.
- **Secrets stay out of the log.** Decrypted messages are logged by control type only.
- **Internal errors reply `FAIL`.** If the key exchange fails inside the device, it replies `SEC TAG FAIL`, which the app handles.
- **PSA Crypto** instead of Mbed TLS's legacy API. Keys are imported for each operation and destroyed straight away, so no PSA key slots are held between messages.

Other messages from the device (control values, `STATUS`, `CFG` replies) go in plain text to every connection, and the device doesn't send a confirmation tag of its own.

## Testing

`tests/ble_security_host/run.sh` builds the protocol on the host and checks it against the spec's test vectors: the derived keys, both `CONNECT` messages, the confirmation tag, and `ENC` in both directions. It also checks replay, a wrong tag or password, tampering, malformed counters and the 200-byte limit, and that a tag made with an alternative (previous or pending) S2 key is accepted. A second program checks the S2 key store: the first key, re-announcing an unconfirmed key across reboots, ignoring a wrong echo, promotion, rotation timing, an unset clock, a failed settings write, a corrupt store, and clearing. Both run under AddressSanitizer and UBSan.

The targets use TF-PSA-Crypto, which doesn't build on the host from a west checkout, so the tests use Mbed TLS 3.6 (the same PSA API). Set `MBEDTLS_DIR` to an Mbed TLS 3.6 source tree, or the script downloads the 3.6.4 release once into `tests/ble_security_host/build/` and checks its SHA-256.

`tests/rx_host/run.sh` covers parsing `CONNECT`, `SEC` and `ENC`.

On hardware (ESP32-S3 example, Dash app over BLE, S1), the handshake completes and the app works. Encrypted provisioning messages (`ENC`) and S2 against the Dash server haven't been checked on hardware yet.
