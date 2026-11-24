"""
Pure-Python stand-in for the `bsdiff4` package's patch() (BSDIFF40 format), so QuadM's dev tools
can run upstream patchers without installing anything. Only patching is implemented.
"""

from __future__ import annotations

import bz2


def _offtin(b: bytes) -> int:
    x = int.from_bytes(b[:8], "little")
    if x & (1 << 63):
        x = -(x & ~(1 << 63))
    return x


def patch(src: bytes, patch_data: bytes) -> bytes:
    if patch_data[:8] != b"BSDIFF40":
        raise ValueError("not a BSDIFF40 patch")
    len_ctrl = _offtin(patch_data[8:16])
    len_diff = _offtin(patch_data[16:24])
    new_size = _offtin(patch_data[24:32])
    ctrl = bz2.decompress(patch_data[32:32 + len_ctrl])
    diff = bz2.decompress(patch_data[32 + len_ctrl:32 + len_ctrl + len_diff])
    extra = bz2.decompress(patch_data[32 + len_ctrl + len_diff:])
    out = bytearray(new_size)
    old_pos = new_pos = ci = di = ei = 0
    while new_pos < new_size:
        x, y, z = (_offtin(ctrl[ci + 8 * k: ci + 8 * k + 8]) for k in range(3))
        ci += 24
        for i in range(x):
            o = old_pos + i
            out[new_pos + i] = (diff[di + i] + (src[o] if 0 <= o < len(src) else 0)) & 0xFF
        di += x
        new_pos += x
        old_pos += x
        out[new_pos:new_pos + y] = extra[ei:ei + y]
        ei += y
        new_pos += y
        old_pos += z
    return bytes(out)
