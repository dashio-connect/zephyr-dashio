# Session security (S1 and S2) over BLE and TCP

This library implements the **device (responder) side** of the DashIO session security protocol that the Dash app uses: a key exchange when the app connects, then encrypted messages. It's available on BLE and on TCP. This page covers how to enable it, how it behaves on each connection, and how S2 keys work.

## Enabling it

In the application's `prj.conf`:

```
CONFIG_DASHIO_BLE_SECURITY=y      # S1 over BLE
CONFIG_DASHIO_TCP_SECURITY=y      # S1 over TCP: every message encrypted
CONFIG_DASHIO_SECURITY_S2=y       # S2 on both; needs a Dash server connection (MQTT or LTE)
```

All are off by default, and BLE and TCP are independent: either or both. MQTT and serial are unchanged, with no handshake and no security level in `WHO`. MQTT goes over TLS to the Dash server.

**After turning security on (or off) for a device the Dash app already knows, delete the device in the app and add it again.** The app keeps what it learned about the device, and won't start the handshake for a device it saved as unsecured.

The handshake is the same on both connections:

```
App                                              Device
  |-- WHO ---------------------------------------->|
  |<-- WHO ... "sec":"S1" (or "S2") --------------|
  |-- CONNECT <app nonce> <app public key> ------->|
  |<-- CONNECT <device nonce> <device public key> -|
  |-- SEC TAG <confirmation tag> ----------------->|
  |<-- SEC TAG SUCCESS (or FAIL) ------------------|
```

`ENC` messages follow: `\t<id>\tENC\t<counter>\t<GCM tag>\t<ciphertext>\n`, AES-256-GCM with keys from an X25519 exchange and HKDF-SHA256. A plain `CONNECT` (no nonce and key) is answered with `SEC TAG FAIL`.

### What BLE does

With `CONFIG_DASHIO_BLE_SECURITY`:

- `WHO`'s JSON has `"sec":"S1"` (or `"S2"`) over BLE. This is how the app learns the security level before the handshake: it sends `WHO` first, and the device's `CONNECT` reply carries only the nonce and public key.
- A BLE connection gets answers to `WHO`, `CONNECT`, `SEC` and `ENC` only, until it completes the handshake. Everything else, including `CFG` and control messages, is dropped.
- `ENC` messages are decrypted and then handled like plain ones, straight away and with the same check.
- Only the provisioning messages need to be encrypted. Control values, `STATUS` and `CFG` replies go in plain text, which is acceptable at BLE's short range.
- `BUS` replies (a secure bus's device list and join results, docs/api.md) are always encrypted for the connection that asked.
- `NAME`, `WIFI`, `DASHIO` and `TCP` replies are sent in **plain text** by default, because the Dash app expects them that way: it times out waiting for an encrypted provisioning reply. `CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES=y` encrypts them separately for each authenticated connection, as the protocol specifies; a connection that hasn't authenticated then doesn't get them. Messages from the app can be encrypted either way, and the application doesn't change.
- An `ENC` message holds up to 200 bytes of plaintext.

### What TCP does

Anything on the local network can read TCP traffic, so with `CONFIG_DASHIO_TCP_SECURITY` **every message after the handshake is encrypted, both ways**:

- `WHO`'s JSON has `"sec":"S1"` (or `"S2"`) over TCP.
- Until a client completes the handshake, the device answers its `WHO`, `CONNECT` and `SEC`, and sends it nothing else: no control values, no broadcasts. Its other messages are dropped, including `ENC`, which gets `SEC ENC FAIL`.
- Once it has authenticated, everything the device sends that client goes as `ENC`, each client with its own keys and counter. That includes the messages the device sends to every connection.
- From an authenticated client, the device takes `ENC`, and only `WHO`, `CONNECT` and `SEC` in plain text; other plain messages are dropped. `CONNECT`, `SEC` and `ENC` inside `ENC` are dropped too.
- **A new handshake keeps the keys in use until its tag verifies.** The device replies to the new `CONNECT` in plain text and goes on using the old keys both ways. When its `SEC TAG` verifies, `SEC TAG SUCCESS` goes in plain text, and everything the device sends after it uses the new keys. The app uses the new keys for what it sends after its `SEC TAG`. A tag that fails ends the session, and the app starts again from `CONNECT`.
- There's no 200-byte limit. The device takes an `ENC` holding any message it would take in plain text (an OTA chunk included), and sends any message it makes. The largest it sends are a DATA chunk or a `PKG`: about `CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH` bytes, 1024 by default.
- Bad `ENC` (a wrong key, a replayed counter, tampering) gets `SEC ENC FAIL`; the session carries on.

It needs a Dash app that encrypts everything on TCP. An app that only knows BLE's scheme sends plain control messages after the handshake, and the device drops them.

**S1 over TCP stops passive listening only.** The S1 key is built in and public, so a man in the middle on the local network can act as either side. Use S2 where that matters.

## Cost

The protocol selects the PSA Crypto features it needs: X25519, HKDF-SHA256, HMAC-SHA256, AES-GCM. On NCS they come from the Oberon driver, on Zephyr main from TF-PSA-Crypto. Measured on the test apps:

| | Flash | RAM |
|---|---|---|
| nRF5340 (BLE, S1) | +17 KB | +3.6 KB |
| ESP32-S3 (BLE, S1 and S2) | +9 KB code | +3.8 KB internal |
| ESP32-S3, TCP added to the above, with OTA | +2.5 KB code | +4 KB internal, +35 KB PSRAM |

BLE's RAM is mostly larger thread stacks (`CONFIG_DASHIO_DCM_STACK_SIZE` defaults to 4096 rather than 3072, as the key exchange runs on the DCM thread), a 250-byte session per BLE client, and `CONFIG_DASHIO_RX_STRINGS_SIZE` rising to 320 so an `ENC` message fits a DCM slot.

TCP's handshake and decryption run on its receive thread (`CONFIG_DASHIO_TCP_RX_STACK_SIZE` defaults to 4096) and encryption on its send thread (`CONFIG_DASHIO_TCP_TX_STACK_SIZE`, 3072), with a session per client. Each receive buffer grows by a third, for an encrypted message, and `CONFIG_DASHIO_RX_BUF_COUNT` defaults to 3, as a decrypted message takes a buffer while its `ENC` holds another. The receive thread keeps a buffer for the longest message decrypted and the send thread one for the longest encrypted. With `CONFIG_DASHIO_BUFFERS_IN_PSRAM` all of these are in PSRAM. With OTA, the longest message received is an OTA chunk (`CONFIG_DASHIO_OTA_CHUNK_SIZE`, 4 KB by default, which is 5.5 KB in base64), so a smaller chunk saves most of the RAM. No heap is used.

## S2: per-device keys from the Dash server

`CONFIG_DASHIO_SECURITY_S2` replaces the built-in S1 key with a random per-device key that rotates every `CONFIG_DASHIO_SECURITY_KEY_ROTATION_DAYS` (default 3). The Dash app reads `S2` in `WHO` and downloads the device's key from the Dash server, which it can only do on the device's own Dash account: so only apps on that account can connect over BLE or TCP. The same key is used on both.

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

The handshake succeeds with the **current** key, the **previous** key (so an app that hasn't refreshed since the last rotation still connects), or the **pending** key (the server may have stored it, and the app fetched it, before the echo reaches the device). The device derives the session keys with the current key at `CONNECT`, and tries the other two at `SEC TAG` if the tag doesn't match.

An NFC tap's key (`CONFIG_DASHIO_NFC_TAP_KEY`) is accepted at S1 alongside the built-in key, never at S2: see [nfc.md](nfc.md#the-tap-key).

### Contract for the server and app

- **Key format:** 32 random bytes, standard base64 with padding: a 44-character string.
- **Password in the key derivation:** the key's **ASCII text**, exactly as sent in `SEC KEY` (44 bytes), not the decoded 32 bytes.
- **Server:** store the key and echo `\t<deviceID>\tSEC\tKEY\t<key>\n` on the device's control topic once it's stored, every time, including when the same key is sent again. The server keeps only the latest key per device. That's enough, because the device also accepts its previous and pending keys (see above), which covers both an app with an older cached key and a key the server has stored before its echo reached the device.
- **App:** read the security level from `WHO`, on BLE and TCP. When it reports `S2`, fetch the device's latest key from the server and use it for the handshake. On `SEC TAG FAIL`, retry from `CONNECT` with older cached keys. When `WHO` reports `S1`, use `DDK56038471`. Over TCP, encrypt everything after `SEC TAG`, and decrypt everything after `SEC TAG SUCCESS`.

### Clock and storage

- Rotation needs the device clock, which the Dash server sets on each connection (`CLK`). Before the clock is set, no rotation is due. If a key is confirmed while the clock isn't set, its interval starts once it is.
- The keys are one settings item, `dashio/sec_keys`. Erasing settings returns the device to S1 after a reboot; `dash_sec_keys_clear()` (`include/dashio_sec_keys.h`) does it straight away.
- The previous key stays valid until the next rotation, so a key can be used for up to two rotation intervals.

## Where the code is

| File | Contents |
|---|---|
| `src/security/dashio_security.c`, `include/dashio_security.h` | The protocol, both sides: key exchange, key derivation, the tag, keeping a session's keys through a new handshake, `ENC` encrypt and decrypt with replay rejection, in base64 and in bytes. Plain C over the PSA Crypto API. The header is public, for a secure connection in another module. |
| `src/security/dashio_sec_join.c` | A handshake from another device, for a secure connection in another module ([api.md](api.md#security-between-devices)): the device's S2 keys and the connection's passwords, never S1's built-in key. |
| `src/security/dashio_secure_link.c` | What BLE and TCP share: the level `WHO` reports, the handshake's two steps with their replies, and S2's `SEC KEY` on each Dash server connection, and the server's echo, which isn't passed to the app. |
| `src/security/dashio_sec_keys.c`, `include/dashio_sec_keys.h` | S2 key store: generating, announcing, promoting on the server's echo, rotation. |
| `src/ble/dashio_ble_secure_link.c` | BLE in the DCM: the handshake, decrypting `ENC` and handling the result in place, holding back an unauthenticated connection's messages, and which messages are private. |
| `src/ble/dashio_ble_peripheral.c` | A session per BLE client, reset on connect, on disconnect and when a handle is reused. The BLE thread encrypts private replies (`BUS`'s, and with `CONFIG_DASHIO_BLE_SECURITY_ENCRYPT_REPLIES` the provisioning ones) for each connection as it sends them. |
| `src/tcp/dashio_tcp_conn.c` | A session per TCP client. The receive thread does the handshake and decrypts `ENC`, in the stream's order; the send thread encrypts everything for each authenticated client. |
| `src/dashio_msg_formatters.c` | The security level in `WHO`, on a secure connection. |

## Behaviour details

None of these change the protocol:

- **Nothing encrypted falls back to plain text.** A message that can't be encrypted (over 200 bytes on BLE, or longer than the send thread's buffer on TCP) isn't sent, and a warning is logged.
- **Secrets stay out of the log.** Decrypted messages are logged by control type only.
- **Internal errors reply `FAIL`.** If the key exchange fails inside the device, it replies `SEC TAG FAIL`, which the app handles.
- **PSA Crypto** instead of Mbed TLS's legacy API. Keys are imported for each operation and destroyed straight away, so no PSA key slots are held between messages.

The device doesn't send a confirmation tag of its own: the app knows the device has the key when it decrypts the device's first `ENC` message.

## Testing

`tests/security_host/run.sh` builds the protocol on the host and checks it against the spec's test vectors: the derived keys, both `CONNECT` messages, the confirmation tag, and `ENC` in both directions. It also checks replay, a wrong tag or password, tampering, malformed counters and the 200-byte limit, a tag made with an alternative (previous or pending) S2 key, TCP's new handshake that keeps the keys in use until its tag (and a failed one ending the session), and 3000-byte messages with the caller's buffers. It checks the initiator against the same vectors from the app's side (its public key, the tag, the keys, `ENC` both ways, authenticated once the device's message decrypts), the byte forms against the text ones, and a handshake in bytes between two sessions with a right and a wrong password, a replay, tampering and the additional data. A second program checks the S2 key store: the first key, re-announcing an unconfirmed key across reboots, ignoring a wrong echo, promotion, rotation timing, an unset clock, a failed settings write, a corrupt store, and clearing. A third checks joining: an install code or a tap key without S2, an S2 key (current, previous and pending), and S1's built-in key refused. All run under AddressSanitizer and UBSan. `tests/ext_conn` runs a join's handshake on `native_sim`, with the targets' TF-PSA-Crypto.

The targets use TF-PSA-Crypto, which doesn't build on the host from a west checkout, so the tests use Mbed TLS 3.6 (the same PSA API). Set `MBEDTLS_DIR` to an Mbed TLS 3.6 source tree, or the script downloads the 3.6.4 release once into `tests/security_host/build/` and checks its SHA-256.

`tests/rx_host/run.sh` covers parsing `CONNECT`, `SEC` and `ENC`.

On hardware (ESP32-S3 example, Dash app over BLE, S1), the handshake completes and the app works. TCP security has been checked on a Teensy 4.1 (`samples/mqtt_history` over Ethernet) with a development build of the Dash app that encrypts everything on TCP, at S1 and at S2 with the key confirmed by the Dash server: the layout loads, a dial updates, and the app's repeated handshakes each authenticate in under 10 ms. Encrypted provisioning messages (`ENC`) over BLE, and S2 over BLE, haven't been checked on hardware yet.
