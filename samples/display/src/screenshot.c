/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * native_sim only: save the screen every CONFIG_SCREENSHOT_SECONDS to screen_<n>.ppm, read back
 * from the SDL display, so it can be looked at without a window (SDL_VIDEODRIVER=offscreen).
 *
 * With CONFIG_SCREENSHOT_TAPS, tap the screen instead, as a finger would on the SDL touch input,
 * and save it after each tap: the views, the buttons, the selector, a slider dragged, a Menu
 * opened and closed.
 */

#include <stdio.h>

#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <nsi_host_trampolines.h>

#define HOST_O_WRONLY 01 /* The host's (Linux's) open() flags, not the embedded C library's */
#define HOST_O_TRUNC  01000
#define WIDTH         DT_PROP(DT_CHOSEN(zephyr_display), width)
#define HEIGHT        DT_PROP(DT_CHOSEN(zephyr_display), height)

static uint32_t pixels[WIDTH * HEIGHT]; /* XRGB8888 */
static uint8_t row[WIDTH * 3];

static void save(int n)
{
	const struct device *display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
	struct display_buffer_descriptor desc = {
		.buf_size = sizeof(pixels), .width = WIDTH, .height = HEIGHT, .pitch = WIDTH};
	char name[24];
	char header[32];

	if (display_read(display, 0, 0, &desc, pixels) != 0) {
		printk("screenshot: display_read failed\n");
		return;
	}
	snprintf(name, sizeof(name), "screen_%d.ppm", n);
	int fd = nsi_host_open(name, HOST_O_WRONLY | HOST_O_TRUNC);

	if (fd < 0) {
		printk("screenshot: can't open %s (it must exist)\n", name);
		return;
	}
	int len = snprintf(header, sizeof(header), "P6\n%d %d\n255\n", WIDTH, HEIGHT);

	nsi_host_write(fd, header, len);
	for (int y = 0; y < HEIGHT; y++) {
		for (int x = 0; x < WIDTH; x++) {
			uint32_t p = pixels[y * WIDTH + x];

			row[3 * x] = p >> 16;
			row[3 * x + 1] = p >> 8;
			row[3 * x + 2] = p;
		}
		nsi_host_write(fd, row, sizeof(row));
	}
	nsi_host_close(fd);
	printk("screenshot: %s\n", name);
}

#if IS_ENABLED(CONFIG_SCREENSHOT_TAPS)
/* A tap at x, y, or a drag from there to to_x; for the 240x320 portrait screen */
struct tap {
	const char *what;
	int16_t x;
	int16_t y;
	int16_t to_x;
};

static const struct tap taps[] = {
	{"the first view", -1, -1, 0},
	{"the header: the next view", 120, 12, 0},
	{"Heater: off", 40, 105, 0},
	{"Lights: on", 200, 105, 0},
	{"Mode: the next", 120, 45, 0},
	{"Level: dragged", 55, 165, 190},
	{"Settings: open", 120, 280, 0},
	{"Close", 216, 39, 0},
	{"the header: back to the first view", 120, 12, 0},
};

static void touch(const struct device *dev, int16_t x, int16_t y, bool down)
{
	input_report_abs(dev, INPUT_ABS_X, x, false, K_FOREVER);
	input_report_abs(dev, INPUT_ABS_Y, y, false, K_FOREVER);
	input_report_key(dev, INPUT_BTN_TOUCH, down, true, K_FOREVER);
	k_sleep(K_MSEC(100)); // LVGL reads its input every 30 ms
}

static void tap_through(void)
{
	const struct device *dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_touch));

	k_sleep(K_SECONDS(2));
	for (int n = 0; n < ARRAY_SIZE(taps); n++) {
		const struct tap *t = &taps[n];

		if (t->x >= 0) {
			touch(dev, t->x, t->y, true);
			for (int i = 1; t->to_x != 0 && i <= 8; i++) {
				touch(dev, t->x + (t->to_x - t->x) * i / 8, t->y, true);
			}
			touch(dev, (t->to_x != 0) ? t->to_x : t->x, t->y, false);
		}
		k_sleep(K_MSEC(500)); // The device's reply, and LVGL drawing it
		printk("screenshot %d: %s\n", n, t->what);
		save(n);
	}
}
#endif

static void screenshot_thread(void *p1, void *p2, void *p3)
{
#if IS_ENABLED(CONFIG_SCREENSHOT_TAPS)
	tap_through();
	return;
#endif
	for (int n = 0; n < 10 && CONFIG_SCREENSHOT_SECONDS > 0; n++) {
		k_sleep(K_SECONDS(CONFIG_SCREENSHOT_SECONDS));
		save(n);
	}
}

K_THREAD_DEFINE(screenshot, 2048, screenshot_thread, NULL, NULL, NULL, 10, 0, 0);
