#!/usr/bin/env python3
"""Make the file the Dash app uploads to update a device's firmware, from a build.

The Dash app reads the update's details from its file name:

    application_<version>,<manufacturer ID>,<model ID>.bin

and the device takes the update only if they match its own (CONFIG_DASHIO_OTA_MANUFACTURER_ID,
CONFIG_DASHIO_OTA_MODEL_ID) and the version is newer than the one it runs. This script finds the
MCUboot-signed application image in a build directory (with or without sysbuild, Zephyr or nRF
Connect SDK), takes the version from the image's own MCUboot header, the IDs from the build's
.config, and copies the image to a file of that name.

    python3 dashio_ota_image.py <build dir> [-o <output dir>]
"""

import argparse
import re
import shutil
import struct
import sys
from pathlib import Path

IMAGE_MAGIC = 0x96F3B83D  # MCUboot's image header magic


def find_app(build_dir):
    """The application's zephyr/ directory: the image whose .config has DashIO OTA on"""
    for config in sorted(build_dir.glob("**/zephyr/.config")):
        text = config.read_text(errors="replace")
        if re.search(r"^CONFIG_DASHIO_DATA_OTA=y$", text, re.M):
            return config.parent, text
    sys.exit(f"No image with CONFIG_DASHIO_DATA_OTA=y under {build_dir}")


def kconfig_string(config, name):
    match = re.search(rf'^{name}="(.*)"$', config, re.M)
    return match.group(1) if match else ""


def image_version(image):
    """major.minor.revision+build from the MCUboot header"""
    header = image.read_bytes()[:32]
    if len(header) < 32 or struct.unpack_from("<I", header, 0)[0] != IMAGE_MAGIC:
        sys.exit(f"{image} isn't an MCUboot-signed image")
    major, minor, revision, build = struct.unpack_from("<BBHI", header, 20)
    return f"{major}.{minor}.{revision}+{build}"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("build_dir", type=Path, help="The build directory (west build -d)")
    parser.add_argument("-o", "--output", type=Path, help="Where to write the file (default: the build directory)")
    args = parser.parse_args()

    app_dir, config = find_app(args.build_dir)
    image = app_dir / "zephyr.signed.bin"
    if not image.exists():
        sys.exit(f"No {image}: build with MCUboot (--sysbuild) so the image is signed")

    manufacturer = kconfig_string(config, "CONFIG_DASHIO_OTA_MANUFACTURER_ID")
    model = kconfig_string(config, "CONFIG_DASHIO_OTA_MODEL_ID")
    for name, value in (("CONFIG_DASHIO_OTA_MANUFACTURER_ID", manufacturer), ("CONFIG_DASHIO_OTA_MODEL_ID", model)):
        if not value:
            sys.exit(f"{name} isn't set: the device only takes an update whose IDs match its own")
        if "," in value or "/" in value:
            sys.exit(f"{name} is \"{value}\": it goes in the file name, so it can't have a comma or a slash")

    version = image_version(image)
    output_dir = args.output or args.build_dir
    output_dir.mkdir(parents=True, exist_ok=True)
    output = output_dir / f"application_{version},{manufacturer},{model}.bin"
    shutil.copyfile(image, output)
    print(f"Version {version}, manufacturer {manufacturer}, model {model} ({image.stat().st_size} bytes):")
    print(output)


if __name__ == "__main__":
    main()
