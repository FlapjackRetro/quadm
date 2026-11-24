# AM2R save format (Multisquared 1.4.3, Community Updates 1.5.5)

Worked out from two saves in the same slot (one at the ship, one at another station).
Decoder: `tools/am2r_save.py`.

## Location

Multisquared: `%LOCALAPPDATA%\AM2R\multiworld\save1` (`save2`, `save3` for slots B and C).
Community Updates: `%LOCALAPPDATA%\AM2R\save1` etc., at the top of the folder.
QuadM's install renames the game (patches/am2r/quadm.csx), so its saves are in
`%LOCALAPPDATA%\QuadM-AM2R\` (Community Updates) and `...\QuadM-AM2R\multiworld\` (Multisquared),
never mixing with another AM2R install's. Both variants use the same format and crypt key; the
game ID differs (the hub reads it from each variant's `data.win`).
One file per slot, rewritten on every save.

## Layers

1. A 32-byte header line, then CRLF-separated lines (10 data lines in Multisquared 1.4.3).
2. Each line is base64 text.
3. The base64 decodes to the uppercase hex text of a GameMaker `ds_list_write()` dump:
   `2E010000` (format marker), a uint32 count, then per entry a uint32 type
   (0 = real: a little-endian double follows; 1 = string: uint32 length + bytes).
4. **Obfuscation:** the game's `crypt(file, key, 2)` script (called by `sv6_save`/`sv6_load`)
   XORs every (rate+1)-th byte, rate = round(2 × file size / 10000) (52 for these saves, so every
   53rd byte), with a key stream built from the data.win's GEN8 game ID and the string
   `XOR_DFJykQ8xX3PuNnkLt6QviqALOLF8cxIDx1D63DAdph4KGQ4rOJ7`. It is its own inverse, so the
   decoders undo it exactly. Multisquared 1.4.3's game ID is 971912648; the hub reads it from
   `data.win`. The header line is additionally RC4-encrypted (key `HEADER_KEY`); not needed.

## Known fields

| List | Index | Meaning | Evidence |
|---|---|---|---|
| 0 | 0 | Save point ID. **0 = ship** | three saves: ship 0, two other stations 2 and 1 |
| 0 | 2 | Probably play time in frames (60/s) | 148, 3729, 8111 across the three saves, in order |
| 0 | 10, 11 | Probably Metroid counters (47→46, 43→42) | dropped together between saves 2 and 3 |
| 7 | — | 6400 entries (80×80): map tiles explored | grew between saves |

## Use in QuadM

Save-at-home detection for AM2R, without changing Multisquared:
watch the slot's save file, wait for its size and mtime to stay unchanged, decode it, and
treat list 0 index 0 == 0 as "saved at the ship".

Confirmed 2026-11-15 with a third save at another station (value 1).
