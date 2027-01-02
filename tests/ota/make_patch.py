#!/usr/bin/env python3
# Copyright (c) 2027 DashIO Connect Ltd
# SPDX-License-Identifier: Apache-2.0
"""Makes src/delta_patch.h: the patch the Dash server would make between the test's two images.

Needs detools (pip install detools). The images are made the same way in src/main.c.
"""

import hashlib
import io
import pathlib
import struct

import detools

BODY = 24000
INSERTED = 300
INSERTED_AT = 5000


def noise(seed: int, length: int) -> bytes:
    out = bytearray()
    for _ in range(length):
        seed ^= (seed << 13) & 0xFFFFFFFF
        seed ^= seed >> 17
        seed ^= (seed << 5) & 0xFFFFFFFF
        out.append(seed & 0xFF)
    return bytes(out)


def signed(body: bytes) -> bytes:
    """As imgtool's: the header, the body, the protected trailers and the others"""
    header = struct.pack("<IIHHI", 0x96F3B83D, 0, 32, 8, len(body)).ljust(32, b"\0")
    return header + body + struct.pack("<HHI", 0x6908, 8, 1) + struct.pack("<HHQ", 0x6907, 12, 2)


old_body = noise(1, BODY)
new_body = bytearray(old_body)
new_body[::1000] = bytes(b ^ 0xFF for b in new_body[::1000])
new_body[INSERTED_AT:INSERTED_AT] = noise(2, INSERTED)
old, new = signed(old_body), signed(bytes(new_body))

made = io.BytesIO()
detools.create_patch(io.BytesIO(old), io.BytesIO(new), made, compression="heatshrink")
patch = struct.pack("<I", 0xFCCDDE10) + hashlib.sha256(old).digest() + bytes(28) + made.getvalue()

lines = [
    "/* Made by make_patch.py */",
    "",
    f'#define OLD_SHA256   "{hashlib.sha256(old).hexdigest()}"',
    f'#define NEW_SHA256   "{hashlib.sha256(new).hexdigest()}"',
    f'#define PATCH_SHA256 "{hashlib.sha256(patch).hexdigest()}"',
    f"#define NEW_SIZE     {len(new)}",
    f"#define PATCH_SIZE   {len(patch)}",
    "",
    "/* clang-format off */",
    "static const uint8_t patch_file[PATCH_SIZE] = {",
]
lines += ["\t" + " ".join(f"0x{b:02x}," for b in patch[i : i + 12]) for i in range(0, len(patch), 12)]
lines += ["};", "/* clang-format on */", ""]
pathlib.Path(__file__).with_name("src").joinpath("delta_patch.h").write_text("\n".join(lines))
print(f"{len(old)} to {len(new)} bytes: a patch of {len(patch)}")
