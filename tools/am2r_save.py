#!/usr/bin/env python3
"""Decode an AM2R / Multisquared save file (e.g. %LOCALAPPDATA%\\AM2R\\multiworld\\save1).

Format (see docs/AM2R_SAVE.md): the game's crypt() XORs every (rate+1)-th byte with a key stream
built from the data.win's GEN8 game ID; after undoing that, line 1+ are base64 of the hex text of
GameMaker ds_list_write() dumps.

Usage: am2r_save.py [--game-id N | --data-win PATH] SAVE [SAVE2]
  one file: dump list 0; two files: diff every list. Default game ID: Multisquared 1.4.3's.
"""
import base64, struct, sys

KEY = "XOR_DFJykQ8xX3PuNnkLt6QviqALOLF8cxIDx1D63DAdph4KGQ4rOJ7"
MULTISQUARED_143_GAME_ID = 971912648
HEADER = 34  # 32-byte header + CRLF


def crypt(data, game_id):
    gid = str(game_id)
    gmid = gid
    for _ in range(5):
        gmid += gmid
    keys, keypos = [], 0
    for epos in range(len(gid) * 5):
        c1 = ord(gmid[max(epos, 1) - 1])
        c2 = ord(KEY[keypos - 1]) if keypos >= 1 else 0
        keys.append(c1 ^ (c2 - epos // 3))
        keypos = keypos + 1 if keypos < len(KEY) else 1
    out = bytearray(data)
    rate = round(2 * len(out) / 10000)
    k, p = 0, 0
    while p < len(out):
        out[p] ^= keys[k] & 0xFF
        k = k + 1 if k < len(keys) - 1 else 1
        p += 1 + rate
    return bytes(out)


def read_game_id(data_win):
    head = open(data_win, "rb").read(4096)
    i = head.find(b"GEN8")
    return struct.unpack_from("<I", head, i + 8 + 20)[0]


def _ds_list(hextext):
    b = bytes.fromhex(hextext.decode())
    n = struct.unpack_from("<I", b, 4)[0]
    out, o = [], 8
    for _ in range(n):
        kind = struct.unpack_from("<I", b, o)[0]
        if kind == 0:
            out.append(struct.unpack_from("<d", b, o + 4)[0])
            o += 12
        else:
            size = struct.unpack_from("<I", b, o + 4)[0]
            out.append(b[o + 8:o + 8 + size])
            o += 8 + size
    return out


def load(path, game_id):
    plain = crypt(open(path, "rb").read(), game_id)
    lists = []
    for line in plain[HEADER:].split(b"\r\n"):
        if len(line) < 16:
            continue
        try:
            lists.append(_ds_list(base64.b64decode(line, validate=True)))
        except (ValueError, struct.error):
            lists.append(None)
    return lists


def main(argv):
    args = argv[1:]
    game_id = MULTISQUARED_143_GAME_ID
    if len(args) >= 2 and args[0] == "--game-id":
        game_id, args = int(args[1]), args[2:]
    elif len(args) >= 2 and args[0] == "--data-win":
        game_id, args = read_game_id(args[1]), args[2:]
    if len(args) == 1:
        for i, v in enumerate(load(args[0], game_id)[0]):
            if isinstance(v, float):
                print(f"[{i}] {v:g}")
    elif len(args) == 2:
        a, b = load(args[0], game_id), load(args[1], game_id)
        for li, (la, lb) in enumerate(zip(a, b)):
            if la is None or lb is None:
                continue
            diffs = [(i, x, y) for i, (x, y) in enumerate(zip(la, lb)) if x != y]
            if diffs:
                print(f"list {li} ({len(la)} entries): {len(diffs)} differ")
                for i, x, y in diffs[:20]:
                    if isinstance(x, float):
                        print(f"  [{i}] {x:g} -> {y:g}")
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
