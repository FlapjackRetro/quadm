#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Marks a GameMaker Linux runner's OpenSSL 1.0.0 version requirements weak (VER_FLG_WEAK), in place.
#
# The runner (32-bit ELF) links OpenSSL 1.0.0, which distros no longer ship. scripts/install-am2r.sh
# points those libraries at libcurl with patchelf (as the AM2RLauncher's Linux patcher does), but the
# runner still requires the version OPENSSL_1.0.0 from them, and glibc refuses to start a program
# whose required version is missing, unless the requirement is weak (then it only warns). AM2R never
# calls the OpenSSL functions (GameMaker's HTTPS), and lazy binding resolves them only when called.
#
#   weaken-openssl-versions.py <runner>      prints how many requirements it marked
import struct
import sys

SHT_GNU_VERNEED = 0x6FFFFFFE
VER_FLG_WEAK = 0x2


def main(path):
    with open(path, "rb") as f:
        data = bytearray(f.read())
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        sys.exit("not a 32-bit little-endian ELF file: " + path)
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)
    sections = [struct.unpack_from("<IIIIIIIIII", data, shoff + i * shentsize) for i in range(shnum)]
    marked = 0
    for sh in sections:
        if sh[1] != SHT_GNU_VERNEED:
            continue
        strtab = sections[sh[6]][4]          # sh_link -> .dynstr, its file offset
        name_at = lambda o: data[strtab + o:data.index(b"\0", strtab + o)].decode()
        vn = sh[4]
        while True:
            _, cnt, _, aux, nxt = struct.unpack_from("<HHIII", data, vn)
            a = vn + aux
            for _ in range(cnt):
                _, flags, _, name, anext = struct.unpack_from("<IHHII", data, a)
                if name_at(name).startswith("OPENSSL_") and not flags & VER_FLG_WEAK:
                    struct.pack_into("<H", data, a + 4, flags | VER_FLG_WEAK)
                    marked += 1
                if not anext:
                    break
                a += anext
            if not nxt:
                break
            vn += nxt
    if marked:
        with open(path, "r+b") as f:
            f.write(data)
    print(f"{path}: {marked} OpenSSL version requirement(s) marked weak")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: weaken-openssl-versions.py <runner>")
    main(sys.argv[1])
