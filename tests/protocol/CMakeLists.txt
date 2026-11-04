# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dashio_protocol_test)

target_sources(app PRIVATE src/main.c)
# Boards whose UARTs are USB CDC ACM ports (e.g. the Teensy 4.1)
target_sources_ifdef(CONFIG_USB_DEVICE_STACK_NEXT app PRIVATE src/usb.c)
