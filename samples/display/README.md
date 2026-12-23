# Display

The layout on the device's own screen (`CONFIG_DASHIO_DISPLAY`, work in progress). The library draws `config_1.c64`, the same layout the Dash app gets, with LVGL ([docs/display.md](../../docs/display.md)). The climate's values change every second. The buttons, mode, level, target and fan speed (under Settings) are the user's, from the screen or the app: each has a handler that sends back the new state, which the screen then shows. Tap the header for the next view; left alone, the two views take turns.

| File | |
|---|---|
| `src/main.c` | The firmware: the controls, their changing values, and the handlers for the ones the user sets |
| `config_1.c64` | The layout, drawn on the screen and in the app |
| `layout.py` | Makes `config_1.c64` with python-dashio, and `layouts/ble/config_1.c64`, the same offering BLE |
| `prj.conf` | `CONFIG_DASHIO_DISPLAY`, LVGL and its fonts |
| `app.conf` | BLE, so the Dash app can connect and show the same views as the screen |
| `boards/esp32s3_touch_lcd_7*` | Waveshare's ESP32-S3-Touch-LCD-7: its pixels' shape, the screen off after a minute untouched, and LVGL's pool in PSRAM so BLE fits |
| `boards/native_sim*` | A 240×320 portrait screen with touch and five keys (on the emulated GPIO), the views turning every 3 s, and a screenshot every 2 s |
| `src/screenshot.c` | `native_sim` only: saves the screen to `screen_<n>.ppm`; with `taps.conf`, taps through it first |
| `taps.conf` | Taps the header, buttons, the selector's list, a slider and the Settings menu, then wakes the screen once it has gone off, then does some of it with the keys, then types into the status box, saving the screen after each step |

## Build and run on native_sim

On Linux:

```sh
west build -b native_sim/native/64 modules/lib/dashio/samples/display
./build/zephyr/zephyr.exe
```

The screen opens in a window, and takes clicks as taps. Without one (over ssh), run it offscreen and look at the screenshots, which must exist before it runs:

```sh
for i in 0 1 2 3 4; do : > screen_$i.ppm; done
SDL_VIDEODRIVER=offscreen SDL_RENDER_DRIVER=software timeout 11 ./build/zephyr/zephyr.exe
magick screen_0.ppm screen_1.ppm +append screens.png
```

`SDL_RENDER_DRIVER=software` is needed offscreen: with the default renderer the screen reads back black.

To check the input, tap through the screen instead (`taps.conf` stops the views turning by themselves, and turns the screen off after 3 s untouched). It saves `screen_0.ppm` to `screen_21.ppm`, one after each tap, and prints what each shows:

```sh
west build -b native_sim/native/64 modules/lib/dashio/samples/display -- -DEXTRA_CONF_FILE=taps.conf
for i in $(seq 0 21); do : > screen_$i.ppm; done
SDL_VIDEODRIVER=offscreen SDL_RENDER_DRIVER=software timeout 30 ./build/zephyr/zephyr.exe
```

## On a board

A board with a display (`zephyr,display` chosen) builds it, e.g. the nRF5340 DK with Adafruit's 2.8" TFT shield (`-DSHIELD=adafruit_2_8_tft_touch_v2`) or an M5Stack CoreS3.

It runs on Waveshare's ESP32-S3-Touch-LCD-7 (800×480, landscape: two views side by side), whose board definition isn't in Zephyr yet. Mounted upright, as a portrait screen, add `CONFIG_DASHIO_DISPLAY_ROTATION=90`:

```sh
west build -b esp32s3_touch_lcd_7/esp32s3/procpu modules/lib/dashio/samples/display -- -DCONFIG_DASHIO_DISPLAY_ROTATION=90
```

## Beside the Dash app

To compare the screen with the app, add BLE with `app.conf`:

```sh
west build -b esp32s3_touch_lcd_7/esp32s3/procpu modules/lib/dashio/samples/display -- -DEXTRA_CONF_FILE=app.conf
```

In the Dash app, add "Display demo" over Bluetooth. The app shows the same views as the screen, and a control changed on either one changes on both. With BLE on, the sample's Kconfig chooses `layouts/ble`, whose layout offers BLE to the app (its deviceSetup).
