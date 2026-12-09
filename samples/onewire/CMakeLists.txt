# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

# The 1-Wire sensor board, on a Dash Device Mini
set(SHIELD dash_onewire)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(onewire)

target_sources(app PRIVATE src/main.c)
