// SPDX-License-Identifier: GPL-3.0-or-later
use anyhow::{Result, ensure};
use maprando::patch::{Rom, compress::compress, decompress::decompress, snes2pc};

// The pinned MapRandomizer writer redirects the two Mode 7 resources and
// changes the laboratory lighting, palette effects and animated infant. Restore
// those title-only edits from the player's ROM. Other bank $8B patches also
// live here (including credits and save handling) and must stay installed.
const LABORATORY: &[(usize, usize)] = &[
    (0x8B9BA8, 1),
    (0x8B9BAC, 2), // background graphics pointer
    (0x8B9BB9, 1),
    (0x8B9BBD, 2),   // background tilemap pointer
    (0x8CE1E9, 512), // title CGRAM
    (0x8B9A34, 4),
    (0x8B9D43, 3),                   // palette animation and blue camera pan
    (0x8CBC7D, 0x8CBEC3 - 0x8CBC7D), // gradient HDMA tables 3..15
    (0x8BA131, 16),
    (0x8BA337, 30),
    (0x8BA359, 2),
    (0x95A5E1, 590), // title_map_animation.ips
    (0x8B9B21, 2),
    (0x8B9EBA, 2), // original logo position, full and skipped intro
    (0x8BA0C7, 2),
    (0x8BA0CD, 2), // original logo spritemap
];

// Cinematic objects supply their own palette, overriding the palette in every
// spritemap entry. Spawn the silver subtitle alongside the gold logo on both
// paths to the title. The normal cinematic engine handles drawing and cleanup.
fn install_subtitle_object(output: &mut Rom) -> Result<()> {
    let base = snes2pc(0x8BFF00);
    ensure!(
        output.read_n(base, 0x3C)?.iter().all(|&b| b == 0xFF),
        "QuadM title object overlaps another patch"
    );
    for hook in [0x8B9B26, 0x8B9EBF] {
        let pc = snes2pc(hook);
        ensure!(
            output.read_n(pc, 6)? == [0xA9, 0, 4, 0x99, 0xBD, 0x1A],
            "Unexpected title logo initializer"
        );
        output.write_n(pc, &[0x20, 0x00, 0xFF, 0xEA, 0xEA, 0xEA])?; // JSR $FF00
    }
    output.write_n(
        base,
        &[
            0xA9, 0, 4, 0x99, 0xBD, 0x1A, // displaced LDA #$0400 / STA $1ABD,Y (gold logo)
            0x5A, 0xA0, 0x10, 0xFF, 0x20, 0x8A, 0x93, 0x7A,
            0x60, // PHY / spawn $FF10 / PLY / RTS
        ],
    )?;
    // init, empty pre-instruction, instruction list, all in bank $8B
    output.write_n(base + 0x10, &[0x20, 0xFF, 0xD9, 0x93, 0x34, 0xFF])?;
    output.write_n(
        base + 0x20,
        &[
            0xA9, 0x80, 0, 0x99, 0x7D, 0x1A, // X = 128
            0xA9, 0x30, 0, 0x99, 0x9D, 0x1A, // Y = 48
            0xA9, 0, 8, 0x99, 0xBD, 0x1A, 0x60, // OBJ palette 4 / RTS
        ],
    )?;
    // Display our map for one frame and loop, like the steady vanilla logo.
    output.write_n(base + 0x34, &[1, 0, 0xE9, 0xF3, 0xBC, 0x94, 0x34, 0xFF])
}

pub fn install(original: &Rom, output: &mut Rom) -> Result<()> {
    for &(address, size) in LABORATORY {
        let pc = snes2pc(address);
        output.write_n(pc, original.read_n(pc, size)?)?;
    }

    install_subtitle_object(output)?;
    // Use the tile slots and spritemap space upstream reserved for its subtitle.
    let map = snes2pc(0x8CF3E9);
    output.write_u16(map, 4)?;
    let mut gfx = decompress(original, snes2pc(0x9580D8))?;
    ensure!(
        gfx.len() == 512 * 32,
        "Unexpected title object graphics size"
    );
    const TILE: usize = 0xA0;
    for i in 0..4 {
        let tile = TILE + i * 2;
        let entry = map + 2 + i * 5;
        // Four 16x16 sprites, starting at native screen pixel (98,85).
        let x = 98 + i as isize * 16 - 128;
        output.write_u16(entry, 0x8000 | (x & 0x1FF))?;
        output.write_n(entry + 2, &[85 - 48, tile as u8, 0x28])?; // priority 1, OBJ palette 4
        for t in [tile, tile + 1, tile + 16, tile + 17] {
            gfx[t * 32..(t + 1) * 32].fill(0);
        }
    }
    // Literal pixels of the approved subtitle. The title's palette FX also
    // animates $CA; use the empty slots $CB..$CE. Color zero is transparent.
    for (y, row) in include_str!("quadm-title.txt").lines().enumerate() {
        ensure!(
            row.len() == 64 && y < 16,
            "Invalid QuadM title sprite dimensions"
        );
        for (x, ink) in row.bytes().enumerate() {
            let color = match ink {
                b'.' => continue,
                b's' => 14,
                b'L' => 11,
                b'M' => 12,
                b'H' => 13,
                _ => anyhow::bail!("Unknown QuadM title sprite color"),
            };
            let tile = TILE + x / 8 + (y / 8) * 16;
            for plane in 0..4 {
                let offset = tile * 32 + (plane / 2) * 16 + (y % 8) * 2 + plane % 2;
                gfx[offset] |= ((color >> plane) & 1) << (7 - x % 8);
            }
        }
    }
    for (i, (r, g, b)) in [
        (117, 144, 156),
        (204, 217, 214),
        (244, 244, 229),
        (16, 26, 32),
    ]
    .into_iter()
    .enumerate()
    {
        let to_five = |v: isize| (v * 31 + 127) / 255;
        let rgb555 = to_five(r) | (to_five(g) << 5) | (to_five(b) << 10);
        output.write_u16(snes2pc(0x8CE1E9) + 2 * (0xCB + i), rgb555)?;
    }
    // Reuse the upstream title allocation now that both background resources
    // point back to the originals. The title spritemap also stays in its bank.
    let encoded = compress(&gfx);
    ensure!(
        encoded.len() <= 0x7C00,
        "QuadM title graphics exceed bank E9"
    );
    output.write_n(snes2pc(0xE98400), &encoded)?;
    output.write_u8(snes2pc(0x8B9BCA), 0xE9)?;
    output.write_u16(snes2pc(0x8B9BCE), 0x8400)?;
    Ok(())
}
