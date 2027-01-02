# Firmware updates (OTA)

The Dash app can update a device's firmware: you give it a new firmware file, and it sends it to the device, which writes it to flash and restarts into it. The device runs [MCUboot](https://docs.mcuboot.com/), which installs the new firmware and puts the old one back if the new one fails to start.

This page covers setting a device up for updates, making the file the app sends, and what happens during an update.

## Setting up

**MCUboot.** Build with sysbuild and MCUboot, and a signing key of your own. In the application's `sysbuild.conf`:

```
SB_CONFIG_BOOTLOADER_MCUBOOT=y
SB_CONFIG_BOOT_SIGNATURE_TYPE_RSA=y
SB_CONFIG_BOOT_SIGNATURE_KEY_FILE="${APPLICATION_CONFIG_DIR}/keys/mcuboot-signing-key.pem"
```

Then build with `west build --sysbuild`. MCUboot only installs firmware signed with this key, so keep it safe and use the same one for every build of the product. Make one with `imgtool keygen -k keys/mcuboot-signing-key.pem -t rsa-2048`. Don't ship MCUboot's development key: it's public.

The board needs two application partitions of the same size, `slot0_partition` and `slot1_partition`, as boards with MCUboot support define. Any of MCUboot's swap modes works: the library writes the update where the mode expects it (through Zephyr's `flash_img`). Sysbuild's default on Zephyr `main` is swap using offset.

**Kconfig**, in `prj.conf`:

| Kconfig | What it's for |
|---|---|
| `CONFIG_DASHIO_DATA_OTA=y` | Firmware updates |
| `CONFIG_DASHIO_OTA_MANUFACTURER_ID` | Who makes the device, e.g. `"Acme-Ltd"` |
| `CONFIG_DASHIO_OTA_MODEL_ID` | The hardware the firmware is for, e.g. `"Pump-Controller-Rev2"`. A device only takes firmware made for its model |
| `CONFIG_DASHIO_OTA_CHUNK_SIZE` | The most firmware in each message, in bytes (default 4096). Larger is faster; each chunk is held in RAM twice (base64 while it's received, then decoded). Over LTE the device asks for less if the modem's buffer holds less: `CONFIG_DASHIO_MODEM_RX_DATA_SIZE` less 192, so 3904 by default, and 3456 at most in a build for the SIM7672, which drops the connection when a larger message comes |
| `CONFIG_DASHIO_OTA_DELTA=y` | Take a patch from the Dash server in place of the whole image, when it has one ([below](#patches)). Needs a connection to the Dash server |

The build stops if either ID is empty, or has a comma or a slash, as both go in the update's file name. Set both: the manufacturer's default is DashIO's own.

**Keep each product's IDs its own.** The device and the Dash server compare the device type, IDs and version they're told, not what's in the file. Firmware uploaded under another product's IDs is stopped only by MCUboot's signature check, so give each product its own signing key too.

**The app.** It offers firmware updates for a device built with `CONFIG_DASHIO_DATA_OTA`, which says so in WHO, with the version it runs.

**The version.** The firmware's version comes from the `VERSION` file next to `prj.conf`, and MCUboot writes it into the signed image:

```
VERSION_MAJOR = 1
VERSION_MINOR = 2
PATCHLEVEL = 0
VERSION_TWEAK = 3
EXTRAVERSION =
```

That's version `1.2.0+3`. A device only takes a version newer than the one it runs, so raise it for every release.

## Making the update file

The app reads the update's version, manufacturer and model from the file's name:

```
application_<version>,<manufacturer ID>,<model ID>.bin
```

`scripts/dashio_ota_image.py` makes it from a build. It takes the version from the signed image itself, and the IDs from the build's configuration:

```sh
west build --sysbuild -b <board> -d build app
python3 modules/lib/dashio/scripts/dashio_ota_image.py build
```

```
Version 1.2.0+3, manufacturer Acme-Ltd, model Pump-Controller-Rev2 (1035332 bytes):
build/application_1.2.0+3,Acme-Ltd,Pump-Controller-Rev2.bin
```

`-o <directory>` writes it somewhere else. It works for builds from Zephyr and nRF Connect SDK, with or without sysbuild, as long as the image is MCUboot-signed.

Copy the file to the phone (AirDrop, or the Files app) and send it to the device from the Dash app's firmware update.

## During an update

1. The app asks the device whether it takes the update. The device checks the device type (from `dashio_init()`), the manufacturer and model IDs and the version, and answers with an error if any doesn't match, or the version isn't newer.
2. The app sends the firmware in chunks. The device checks each chunk's hash, writes it to the update slot and asks for the next; the app shows the progress.
3. After the last chunk, the device marks the new firmware for MCUboot to test and restarts (`DASHIO_APP_EVT_REBOOTING` with `DASHIO_REBOOT_OTA`).
4. MCUboot checks the firmware's signature, swaps it in and starts it on test. The library confirms it (see below); from then on MCUboot keeps it. Until then, a restart puts the old firmware back.

Writing flash is slow, so while an update downloads the library doesn't send to all connections (except while the [Dash server's chunks have stopped](#from-the-dash-server)): a control's `dashio_send_*()` stores its state and returns `-EBUSY`, and it's sent with the next send once the update is over. Replies to the app still go. Your application can follow the update and pause its own work:

| | |
|---|---|
| `dashio_ota_in_progress()` | True while an update downloads |
| `DASHIO_APP_EVT_OTA_STARTED` | One started |
| `DASHIO_APP_EVT_OTA_ENDED` | It stopped without installing: `value` is `-ETIMEDOUT` (no chunk in time: about 10 s from the app, 5 minutes from the Dash server), `-ECANCELED` (the app cancelled it) or `-EIO` (it failed) |

### Keeping the new firmware

By default the library confirms a new firmware as soon as it starts, in `dashio_init()`. A firmware that hangs or crashes a minute later is kept anyway. A device in the field can wait until the new firmware has proven itself:

| | |
|---|---|
| `CONFIG_DASHIO_OTA_CONFIRM_DELAY` | Confirm it once the device has been up this many seconds. A watchdog reset or a crash before then reverts it. Make it longer than the watchdog's timeout and the time the device takes to reach a connection, e.g. 300 |
| `CONFIG_DASHIO_OTA_CONFIRM_BY_APP` | Never confirm it: the application calls `dashio_ota_confirm()` once its own checks pass, e.g. after it has connected to the Dash server |
| `dashio_ota_pending()` | True while the running firmware is new and not yet confirmed |
| `DASHIO_APP_EVT_OTA_CONFIRMED` | A new firmware was confirmed, e.g. to log it |

The update works over any connection the app uses. It's been tested over BLE, with [BLE security](security.md) at S1: 200 chunks of 5 KB, about a megabyte, take 2 to 3 minutes.

### From the Dash server

The app, or the Dash server itself, can also have the device fetch an update from the server (REQUEST `DASH`). The device makes the same checks, asks the server for each chunk, at the size that suits its connection, and sends its progress to every connection. A request that names a version but not its size, as the Dash app's does, has the device ask the server for the size first (`SVR_INFO`), and refuse (`ERR 12`) if the server offers another version. The server reads only the device's announce topic, so the device also sends there:

- the answer to the server's own REQUEST `INFO` (`appID` `dash-server`): the firmware it runs;
- an update's `ERR`, when it's refused or fails, and its final `STATUS SUCCESS`, just before the restart.

An `ERR` after the request was accepted, such as the server having no firmware for the device (206), goes to every connection, as the progress does. A refused request is answered only where it came from.

If the chunks stop, as when the connection drops, the device carries on from where it was: when no chunk comes in time (10 s, and a second more for each KB of chunk), or as soon as it's connected again, it asks the server for the file's details, and then for the rest. If the file was replaced meanwhile, it starts again with the new one. Until it's connected again it tries every half minute or less. 5 minutes without a chunk, or 5 minutes after the last reconnection, the update ends (`-ETIMEDOUT`), without an `ERR`. While the chunks have stopped, your application's sends go as usual. A restart part way loses the download, and the next update starts from the beginning.

Over LTE, a connection that drops twice in a row while a chunk is awaited may mean that the chunk is too large for the modem, so the device asks for chunks of half the size, and half again down to 512 bytes, for the rest of that update.

Over WiFi or Ethernet, a megabyte takes about 3 minutes on an ESP32-S3, some 180 ms from the server. That's with the library's network buffers for updates (`CONFIG_NET_BUF_RX_COUNT=60`, `CONFIG_NET_TCP_MAX_RECV_WINDOW_SIZE=5840`), so that a whole chunk arrives at once. To save 3.7 KB of RAM, set `CONFIG_DASHIO_OTA_CHUNK_SIZE=3072`, with more and smaller chunks, or `CONFIG_NET_BUF_RX_COUNT=36`, with which updates take twice as long.

Updates add about 20 KB of RAM to a WiFi and BLE build. `samples/mqtt_history` with both and updates is 1 KB over an ESP32-S3's internal RAM with the defaults. If the board has PSRAM, turn it on (`CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM=y`), which frees 61 KB; if not, use the smaller chunk.

Updates from the server are covered by `tests/ota`, with the test as the server, and have been tested with the real one on an ESP32-S3 over Wi-Fi: about a megabyte in 251 chunks of 4 KB. An update whose network was cut part way carried on where it had stopped, and installed. Over LTE, a half-megabyte image came in about 4 minutes and installed, with a SIM7672 (150 chunks of 3456 bytes) and with an EG800G (134 of 3904).

### Patches

With `CONFIG_DASHIO_OTA_DELTA`, the device can take a patch in place of the whole image: between one release and the next, a few percent of its size. It's off by default. Without a patch, updates work as above.

- The device tells the server the SHA-256 of the image it runs (`imageSha256`). If the server has a patch from exactly that image to the new one, it offers it with the update.
- The device rebuilds the new image in the update slot as the patch arrives, from the running image and the patch. It then reads the image back and checks its SHA-256 before it marks it for MCUboot, which checks the signature as always.
- If the patch is for another image, doesn't apply or makes the wrong image, or the server no longer has it, the device downloads the whole image in the same update. The progress goes back to 0.
- A patch carries on after a dropped connection, as a whole image does. If the device restarts twice while it applies the same patch, it takes the whole image the next time.
- An update the app sends itself (over BLE or TCP) is always the whole image, and so is the first update to firmware with this option.

On an nRF5340 the option takes 3.2 KB of flash and 3.6 KB of RAM. A 1 KB piece of a patch can make 64 KB of the image, and nothing else the library does is handled while that's written to flash: up to 0.7 s on an ESP32-S3.

Tested on an ESP32-S3 with the real Dash server, over WiFi: a 17.5 KB patch made and installed a megabyte of firmware, the download taking 22 s. A device restarted part way through took the patch again from the start, and installed it. Over LTE, patches of 13 KB (SIM7672) and 9.5 KB (EG800G) for a half-megabyte image each came in 20 s.

## When an update doesn't install

| What you see | Why |
|---|---|
| The app reports a revision error at the start | The file's version isn't newer than the device's. Raise `VERSION` and build again |
| The app reports an invalid device at the start | The device type, manufacturer or model ID doesn't match the device's. The file name must be the script's, unchanged |
| The app reports "OTA Image Too Large" at the start | The file is bigger than the device's update slot (`slot1_partition`). Make the firmware smaller, or the slots bigger in the board's partitions (both slots, and MCUboot, must agree) |
| The update times out part way | The device hasn't had a chunk in time: 10 s and a second more for each KB of chunk from the app, or 5 minutes from the Dash server. Check the device's log (`CONFIG_DASHIO_DATA_LOG_LEVEL=4` shows each chunk) |
| The device restarts into the old firmware | MCUboot found the new image invalid, usually because it was signed with a different key from the one MCUboot was built with. MCUboot's log says `Image in the secondary slot is not valid!`, and it erases the image |
| The new firmware runs, then the old one comes back after a restart | The new firmware wasn't confirmed: it failed before `dashio_init()`, or restarted before `CONFIG_DASHIO_OTA_CONFIRM_DELAY` or the application's `dashio_ota_confirm()` |

To see which firmware a device runs, and whether it's confirmed, read the first slot's MCUboot header and trailer: on an ESP32, `esptool read-flash` at the partition's address.
