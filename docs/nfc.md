# NFC: hold a phone to the device

With `CONFIG_DASHIO_NFC` the device is an NFC tag. A phone held to it reads a URL with the device's ID, so the Dash app can open that device, and with `CONFIG_DASHIO_NFC_TAP_KEY` a tap key that the app can use in the BLE or TCP security handshake. Only a phone that was held to the device has that key.

NFC isn't a connection: the tag is only read, and the app talks to the device over BLE, TCP or the Dash server as before.

## What it needs

- nRF Connect SDK, whose NFC libraries (`CONFIG_NFC_T2T_NRFXLIB` and the NDEF libraries, which `CONFIG_DASHIO_NFC` selects) aren't in upstream Zephyr. Without them CMake stops with "CONFIG_DASHIO_NFC needs nRF Connect SDK's NFC libraries".
- A Nordic SoC with an NFCT peripheral (nRF52832, nRF52833, nRF52840, nRF5340's application core, nRF54L), its `nfct` node enabled in the devicetree, and an NFC antenna on its NFC pins. On the nRF5340 DK, plug the antenna into the NFC connector. The NFC pins must not be used as GPIOs.
- The phone: an iPhone XS or later reads the tag in the background and shows the URL as a notification. Android reads it whenever the screen is unlocked.

The tag gets its power from the device, not from the phone's field.

## Enabling it

```
CONFIG_DASHIO_NFC=y
CONFIG_DASHIO_BLE_SECURITY=y   # or CONFIG_DASHIO_TCP_SECURITY: the tap key needs one of them
```

The `ble_controls` sample has it in `nfc.conf`:

```sh
west build -b nrf5340dk/nrf5340/cpuapp modules/lib/dashio/samples/ble_controls -- \
  -DSB_CONFIG_NETCORE_IPC_RADIO=y -DSB_CONFIG_NETCORE_IPC_RADIO_BT_HCI_IPC=y \
  -DEXTRA_CONF_FILE=nfc.conf
```

| Option | Default | |
| --- | --- | --- |
| `CONFIG_DASHIO_NFC_URL` | `https://dash.dashio.io/nfc` | The URL before its query |
| `CONFIG_DASHIO_NFC_TAP_KEY` | y, with BLE or TCP security | A tap key in the URL |
| `CONFIG_DASHIO_NFC_TAP_KEY_TIMEOUT` | 120 | Seconds a tap key stays accepted without a handshake using it |
| `CONFIG_DASHIO_NFC_LOG_LEVEL` | 0 | 3 logs each read and each use of a tap key |

## What the tag holds

One NDEF URI record:

```
https://dash.dashio.io/nfc?id=<device ID>&k=<tap key>
```

- `id`: the device ID, as `WHO` reports it (12 hex digits).
- `k`: the tap key, 32 random bytes in base64url without padding (43 characters, `A–Z a–z 0–9 - _`). Not there without `CONFIG_DASHIO_NFC_TAP_KEY`.

An https URL works as a universal link (iOS) and an app link (Android): it opens the Dash app when it's installed and the page at that URL when it isn't. Each needs the domain's association file (`apple-app-site-association`, `assetlinks.json`) and the app's entitlement for it.

`DASHIO_APP_EVT_NFC_READ` is published each time a phone reads the tag, e.g. to start BLE advertising on a device that keeps it off.

## Without the internet

A tap works with the phone offline. The phone reads the URL from the tag, and the app takes the device ID and tap key from it without fetching the page. The handshake then runs over BLE, or TCP on the same network, with no Dash server involved.

- **iOS:** the tag opens Dash only once iOS has the domain's association file, which it fetches when the app is installed or updated, not when a tag is read. Until then the tag's link opens Safari, which offline can't load the page. Reading the tag from inside the app doesn't depend on the file.
- **The internet is still needed** to reach the device through the Dash server, for an S2 device's key (which the app gets from the server), and for the device itself to use a Dash login the app gives it. Giving it the login over BLE works offline.

## The tap key

At S1 the handshake's password is the built-in key, which is public, so a man in the middle can act as the device to the app. That matters most when the app gives a new device its WiFi and Dash logins. The tap key closes that gap: an app that uses it knows the device it reaches is the one it was held to.

- A key isn't accepted until a phone has read it. From that read it's accepted in the handshake's tag (`SEC TAG`), alongside the built-in key, until `CONFIG_DASHIO_NFC_TAP_KEY_TIMEOUT` seconds pass without a handshake using it. Each handshake with it starts that time again, so TCP's repeated handshakes and BLE reconnections keep it going.
- When the phone leaves the field, a new key goes on the tag for the next read. Three keys are accepted at once. A new read replaces an unused key before one a handshake used: a phone left lying on the device reads the tag again whenever its screen wakes, and those reads mustn't push out the key the app is using.
- At S2 it isn't accepted: the device's own key, from the Dash server, already limits who connects to the device's account.
- The keys are in RAM only: a reboot forgets them.

### Contract for the app

- Read `id` and `k` from the URL. Find the device by its ID: over BLE the app connects to each device it finds and reads its ID from `WHO`.
- When `WHO` reports `S1` and the app has read a tap key for that device in the last `CONFIG_DASHIO_NFC_TAP_KEY_TIMEOUT` seconds, use the key in the handshake in place of `DDK56038471`: its ASCII text, exactly as in the URL (43 bytes), is the password in the key derivation, as an S2 key's text is.
- On `SEC TAG FAIL` the key has lapsed or the device rebooted: ask for another tap rather than falling back to the built-in key for provisioning (WiFi and Dash logins), or the protection is lost.
- When `WHO` reports `S2`, use the S2 key as before.

## Where the code is

| File | |
| --- | --- |
| `src/nfc/dashio_nfc.c`, `include/dashio_nfc.h` | The tag: the URL, the tap keys, a new key after each read |
| `src/security/dashio_secure_link.c` | The tap keys among the handshake's alternative passwords at S1 |
