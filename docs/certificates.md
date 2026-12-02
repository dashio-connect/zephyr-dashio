# Certificates

With `CONFIG_DASHIO_CERT`, a device logs in to the Dash server with its own key and a certificate
DashIO signed for it, instead of its owner's password. Each device then has its own identity:
no account password is kept on the device, and one device can be cut off by revoking its
certificate, without changing the owner's password. The protocol is in dash_docs,
`ClientCertificates/DashIO_Client_Certificates.md`.

It works over WiFi or Ethernet (`CONFIG_DASHIO_MQTT`) and over an LTE modem (`CONFIG_DASHIO_LTE`).
The modems run TLS themselves, and can't make a key: the device makes it and gives it, the
certificate and the DashIO Server CA to the modem, which keeps them in its own file store (the
SIM7672's certificate store, the EG800G's UFS) and checks the server against the CA. They're
written again only when they change. The key passes through the UART, and on the EG800G it can be
read back with `AT+QFREAD`: on LTE it's only as safe as the board.

## Turning it on

```
CONFIG_DASHIO_CERT=y
```

That's all. The device makes an ECC P-256 key pair, kept in PSA storage (it never leaves the
device), and the next time it connects with its owner's password it asks the Dash server to sign
it (`CONFIG_DASHIO_CERT_AUTO_ISSUE`, on by default). It asks once the server has answered its clock
request, so that a new device's `WHO` has put it on the account first. The server signs a certificate for a device on
the account it's logged in as, and from then on the device logs in with that. So a firmware update
alone moves a device in the field onto certificates. The owner sees the certificate in the
device's settings in the Dash app, and can revoke it.

The device's login moves through three states:

| State | Logs in with | Moves on when |
|---|---|---|
| PASSWORD | the password, port 8883 | a certificate is installed: PENDING |
| PENDING | the certificate, port 8885; the password if that's refused, trying the certificate again an hour later | the certificate login works: CERT |
| CERT | the certificate only, never the password | (stays) |

On its first certificate login the device **erases the stored Dash password**, so a revoked
certificate can't be got round with it. A refused certificate in CERT means it was revoked or has
expired: the device keeps retrying, backing off to once an hour, and needs a new certificate.
The same goes for a certificate the device can't use: over LTE, a key the modem can't be given
(see below). It doesn't connect rather than log in with a password, which a device in an
installation must never do, and which has usually been erased.
Giving the device a Dash login again from the app (its provisioning menu) moves it back to
PASSWORD; it then asks for a new certificate, for a new key.

**Renewal.** Certificates last 5 years. In the last year
(`CONFIG_DASHIO_CERT_RENEW_DAYS`, by the clock the Dash server sets on each connection) the device
asks for a new certificate, for a new key, at each connection and at most once a day. The new
certificate is tried at once; the old one and its key are kept until it has logged in, and if the
server refuses it the device goes back to the old one. If renewal keeps failing, the device keeps
using its certificate until it expires.

A password built into the firmware (`CONFIG_DASHIO_DASH_PASSWORD`) can't be erased: use the app's
login (`CONFIG_DASHIO_APP_SET_DASH_LOGIN`) for devices on certificates.

## Options

| Option | Default | |
|---|---|---|
| `CONFIG_DASHIO_CERT_AUTO_ISSUE` | y | Ask the server for a certificate over the password login. Without it, only the app installs one |
| `CONFIG_DASHIO_CERT_KEEP_PASSWORD` | n | Development only: keep the password once the certificate works |
| `CONFIG_DASHIO_CERT_RENEW_DAYS` | 365 | Renew this many days before expiry. 1830 makes a certificate due at once, to try it (the server answers 411 until the last year) |
| `CONFIG_DASHIO_CERT_MAX_SIZE` | 768 | The longest certificate or CA, in bytes. The receive buffers grow to hold a certificate and a CA |
| `CONFIG_DASHIO_CERT_KEY_EXPORTABLE` | y on a board with a modem (`lte_io`) | Make the key exportable, so a later firmware with LTE can log in with it. Builds with LTE always do |

## Moving between WiFi and LTE firmware

WiFi and Ethernet sign with the key inside PSA, but an LTE modem has to be given the key, so a build
with LTE needs one that can be exported. A key's usage is fixed when it's made. So on a board with a
modem (the devicetree's `lte_io`), even a build without LTE makes an exportable key, and a firmware
update to a build with LTE logs in with the same certificate. Both connections use the same key and
certificate: the server keeps one live certificate per device.

A key made before 0.19.0 by a build without LTE can't be exported. An LTE build then logs `The key
was made by a build that can't export it` and can't log in with the certificate; in CERT it
doesn't connect (`Certificate login not set up ... Not connecting`), backing off to once an hour,
and a new certificate or login is tried at once. Give the device a
Dash login from the app: it goes back to PASSWORD, makes a new key that can be exported, and gets a
certificate for it. For a device in an installation that means a visit, as it has no password to
fall back to.

## Events

- `DASHIO_APP_EVT_CERT_INSTALLED`: a certificate was installed; `value` is the state now.
- `DASHIO_APP_EVT_CERT_INSTALLED` also follows a renewal.
- `DASHIO_APP_EVT_CERT_REFUSED`: the server wouldn't sign the request (410 to 413; 411 is a renewal before the last year).
- `DASHIO_APP_EVT_SERVER_LOGIN_REFUSED` with `value` 420: the server refused the certificate.

## What it costs

On an ESP32-S3 without PSRAM, about 8 KB of RAM: mostly the larger receive buffers (2.3 KB each,
`CONFIG_DASHIO_RX_BUF_COUNT` of them), a received certificate and the installed one. Flash is
little more, as the TLS connection already has the X.509 code.

## The Dash app

The app will also be able to give a device its certificate, over BLE, TCP or MQTT (the CRT
messages REQUEST and UPDATE, which the library already answers). Over BLE with
`CONFIG_DASHIO_BLE_SECURITY`, they're taken only on an authenticated link.
