// SPDX-License-Identifier: GPL-3.0-or-later
#include "slots.h"

#include <algorithm>
#include <cstring>

namespace quadm {

const SlotLayout *slot_layout(GameId id, bool maprando) {
    // Zero Mission: struct Sram { 2 x 0x40 screen options; SaveFile files[3]; SaveFile filesCopy[3];
    //   ... } (mzm decomp, include/structs/save_file.h). Each file starts with "ZERO_MISSION_010":
    //   in a real save that tag is at 128 and its backup at 14048, so sizeof(SaveFile) = 4640.
    // Super Metroid: three 0x65C-byte files from 0x0010, checksums at 0x0000 and 0x1FF0.
    // Fusion: file n at 0x200 + sizeof(SaveFile) * 2n with its backup after it, sizeof = 0x1200
    //   (mf decomp, src/data/generic_data.c); each file starts with "MetroidEpisode4A".
    // Backups: Zero Mission's filesCopy[3] follows files[3] (128 + 3*4640 = 14048); Fusion's backup
    // of file n sits right after it. Erased flash reads 0xFF; Super Metroid's empty files are 0x00.
    static const SlotLayout m1{128, 4640, 4640, 14048, 0xFF};
    static const SlotLayout m3{0x10, 0x65C, 0x65C, 0, 0x00};
    static const SlotLayout m3_maprando{0x10, 0xA00, 0xA00, 0, 0x00};   // saveload.asm SRAMAddressTable
    static const SlotLayout m4{0x200, 0x2400, 0x1200, 0x200 + 0x1200, 0xFF};
    switch (id) {
    case GameId::M1: return &m1;
    case GameId::M3: return maprando ? &m3_maprando : &m3;
    case GameId::M4: return &m4;
    default: return nullptr;
    }
}

int changed_slot(GameId id, const uint8_t *before, size_t before_size, const uint8_t *after, size_t after_size) {
    const SlotLayout *l = slot_layout(id);
    if (!l || !before || !after) return 0;
    const size_t n = before_size < after_size ? before_size : after_size;
    for (int s = 0; s < kSlots; ++s) {
        const size_t start = l->base + size_t(s) * l->stride;
        if (start + l->size > n) break;
        if (std::memcmp(before + start, after + start, l->size) != 0) return s + 1;
    }
    return 0;
}

bool slot_has_data(GameId id, const uint8_t *sram, size_t size, int slot, bool maprando) {
    const SlotLayout *l = slot_layout(id, maprando);
    if (!l || !sram || slot < 1 || slot > kSlots) return false;
    const size_t start = l->base + size_t(slot - 1) * l->stride;
    if (start + l->size > size) return false;
    bool all00 = true, allFF = true;
    for (size_t i = start; i < start + l->size && (all00 || allFF); ++i) {
        all00 &= sram[i] == 0x00;
        allFF &= sram[i] == 0xFF;
    }
    return !all00 && !allFF;
}

bool erase_slot(GameId id, std::vector<uint8_t> &sram, int slot) {
    const SlotLayout *l = slot_layout(id);
    if (!l || slot < 1 || slot > kSlots) return false;
    const size_t n = size_t(slot - 1);
    const size_t start = l->base + n * l->stride;
    if (start + l->size > sram.size()) return false;
    std::fill(sram.begin() + long(start), sram.begin() + long(start + l->size), l->blank);
    if (l->backup) {
        const size_t b = l->backup + n * l->stride;
        if (b + l->size > sram.size()) return false;
        std::fill(sram.begin() + long(b), sram.begin() + long(b + l->size), l->blank);
    }
    if (id == GameId::M3) {
        // Checksum of file n at 0x0000+2n, its complement at 0x0008+2n, both mirrored at 0x1FF0.
        // An empty file has 0xFFFF in all four (as in a fresh save).
        if (sram.size() < 0x2000) return false;
        for (size_t at : {size_t(0x0000), size_t(0x0008), size_t(0x1FF0), size_t(0x1FF8)}) {
            sram[at + 2 * n] = 0xFF;
            sram[at + 2 * n + 1] = 0xFF;
        }
    }
    return true;
}

}  // namespace quadm
