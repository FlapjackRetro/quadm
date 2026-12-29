"""Check overlapping map markers in a QuadM vanilla-lock test ROM (simple dots, fade)."""

from pathlib import Path
from struct import unpack_from
import sys


def pc(address):
    return ((address >> 16) & 0x7F) * 0x8000 + (address & 0x7FFF)


def word(rom, offset):
    return unpack_from("<H", rom, offset)[0]


def overlays(rom, start, count, offset):
    records = (unpack_from("<BBHH", rom, start + 6 * i) for i in range(count))
    return [(byte, mask, tile) for byte, mask, dest, tile in records if dest == offset]


def pixel(rom, tile, x, y):
    """Read a palette index, honoring the SNES tile's horizontal and vertical flips."""
    if tile & 0x4000:
        x = 7 - x
    if tile & 0x8000:
        y = 7 - y
    row = pc(0xE28000) + 32 * (tile & 0x3FF) + 2 * y
    planes = [rom[row + delta] for delta in (0, 1, 16, 17)]
    return sum(((plane >> (7 - x)) & 1) << bit for bit, plane in enumerate(planes))


def check_cell(rom, room, dx, dy, probes):
    # These four room headers start with the default state, in every test seed.
    assert word(rom, room + 11) == 0xE5E6
    extra = pc(0xB80000 + word(rom, room + 13 + 16))
    area = rom[extra]
    x, y = rom[room + 2] + dx, rom[room + 3] + dy
    offset = 2 * ((y + 1 + 32 * (x // 32)) * 32 + x % 32)

    ptr = pc(0x830000 + word(rom, pc(0x83E000) + 2 * area))
    pause = overlays(rom, ptr, word(rom, pc(0x83E00C) + 2 * area), offset)
    ptr = pc(0xE40000 + word(rom, extra + 7))
    hud = overlays(rom, ptr + 2, word(rom, ptr), offset)
    assert len(pause) == 3 and [r[:2] for r in hud] == [r[:2] for r in pause]
    assert pause[0][0] < 128 and pause[1][0] < 128 and pause[2][0] >= 128

    ptr = pc(0x82964A) + 3 * area
    base = word(rom, pc(int.from_bytes(rom[ptr:ptr + 3], "little")) + offset)
    gfx = pc(0xE40000 + word(rom, extra + 3))
    for (_, _, local), (_, _, global_tile) in zip(hud, pause):
        global_idx = word(rom, gfx + 2 * ((local & 0x3FF) - 0x50))
        assert (global_idx | (local & 0xC000)) == (global_tile & 0xC3FF)

    def markers(tile):
        return tuple(pixel(rom, tile, px, py) == color for px, py, color in probes)

    # The base is used when both flags are set. Each single overlay must show
    # exactly one marker, and the final compound overlay must show both.
    assert markers(base) == (False, False)
    assert {markers(pause[i][2]) for i in (0, 1)} == {(True, False), (False, True)}
    assert markers(pause[2][2]) == (True, True)
    for byte, _, tile in pause[:2]:
        # Door flags start 64 bytes after the item flags in Super Metroid RAM.
        shows_item = probes[0] == (3, 3, 13) and markers(tile)[0]
        assert (byte < 64) == shows_item


def verify(path):
    rom = Path(path).read_bytes()
    dot = (3, 3, 13)
    red_left, red_right = (0, 3, 7), (7, 3, 7)
    green_left, green_right = (0, 3, 14), (7, 3, 14)
    cases = [
        ("Cathedral", 0x7A788, 2, 1, (dot, green_right)),
        ("Speed Booster Hall", 0x7ACF0, 11, 1, (dot, red_right)),
        ("Etecoon Energy Tank Room", 0x7A011, 0, 0, (dot, green_left)),
        ("Green Brinstar Main Shaft", 0x79AD9, 0, 4, (red_left, red_right)),
        ("Green Brinstar Main Shaft", 0x79AD9, 0, 6, (red_left, red_right)),
    ]
    for name, room, x, y, probes in cases:
        try:
            check_cell(rom, room, x, y, probes)
        except AssertionError as error:
            raise AssertionError(f"{path}: {name} ({x}, {y})") from error


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: python visible_doors.py VANILLA_LOCK_TEST_ROM.sfc")
    verify(sys.argv[1])
    print("Verified HUD and pause-map markers at all five overlap cells.")
