# Display

The layout on the device's own screen (`CONFIG_DASHIO_DISPLAY`, work in progress: #40). The library draws `config_1.c64`, the same layout the Dash app gets, with LVGL; the values change every second. On a screen without input the two views take turns.

| File | |
|---|---|
| `src/main.c` | The firmware: the controls and their changing values |
| `config_1.c64` | The layout, drawn on the screen and in the app |
| `layout.py` | Makes `config_1.c64` with python-dashio |
| `prj.conf` | `CONFIG_DASHIO_DISPLAY`, LVGL and its fonts |
| `boards/native_sim*` | A 240×320 portrait screen, the views turning every 3 s, and a screenshot every 2 s |
| `src/screenshot.c` | `native_sim` only: saves the screen to `screen_<n>.ppm` |

## Build and run on native_sim

On Linux:

```sh
west build -b native_sim/native/64 modules/lib/dashio/samples/display
./build/zephyr/zephyr.exe
```

The screen opens in a window. Without one (over ssh), run it offscreen and look at the screenshots, which must exist before it runs:

```sh
for i in 0 1 2 3 4; do : > screen_$i.ppm; done
SDL_VIDEODRIVER=offscreen SDL_RENDER_DRIVER=software timeout 11 ./build/zephyr/zephyr.exe
magick screen_0.ppm screen_1.ppm +append screens.png
```

`SDL_RENDER_DRIVER=software` is needed offscreen: with the default renderer the screen reads back black.

## On a board

A board with a display (`zephyr,display` chosen) builds it, e.g. the nRF5340 DK with Adafruit's 2.8" TFT shield (`-DSHIELD=adafruit_2_8_tft_touch_v2`) or an M5Stack CoreS3. Not run on one yet.
