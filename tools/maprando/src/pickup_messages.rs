// SPDX-License-Identifier: GPL-3.0-or-later
use anyhow::{Context, Result, ensure};
use maprando::patch::{Rom, snes2pc};
use serde_json::Value;
use std::collections::BTreeMap;

// Each location points to a byte length followed by one or two tilemap rows
// in bank $85. Identical pickups share a record. Zero means a silent check.
const TABLE: usize = 0x85CA00;
const TEXT: usize = 0x85CC00;
const LINE_WIDTH: usize = 20;

fn message_row(text: &str) -> Result<Vec<u8>> {
    // Match the borders, typeface and palette of the small Energy Tank box.
    ensure!(
        text.len() <= LINE_WIDTH,
        "Pickup message line too long: {text}"
    );
    let start = 6 + (LINE_WIDTH - text.len()) / 2;
    let mut row = [0x000Eu16; 32];
    row[6..6 + LINE_WIDTH].fill(0x2C0F);
    for (i, ch) in text.bytes().map(|ch| ch.to_ascii_uppercase()).enumerate() {
        row[start + i] = match ch {
            b'A'..=b'Z' => 0x2CC0 + (ch - b'A') as u16,
            // The HUD digits use a different white palette than the message letters.
            b'0'..=b'9' => 0x3C00 + (ch - b'0') as u16,
            b' ' => 0x2C0F,
            b'-' => 0x2CDD,
            b'(' => 0x2CFF,
            b')' => 0x6CFF, // horizontal flip of the same glyph
            _ => anyhow::bail!("Unsupported pickup message character in {text}"),
        };
    }
    Ok(row.into_iter().flat_map(u16::to_le_bytes).collect())
}

// One row when the complete terminal label fits. Otherwise keep the whole
// parenthetical together on the next row.
fn message_tiles(item: &str, suffix: &str) -> Result<Vec<u8>> {
    let full = format!("{item} {suffix}");
    if full.len() <= LINE_WIDTH {
        return message_row(&full);
    }
    let mut tiles = message_row(item)?;
    tiles.extend(message_row(suffix)?);
    Ok(tiles)
}

fn write_free(rom: &mut Rom, address: usize, bytes: &[u8]) -> Result<()> {
    let pc = snes2pc(address);
    ensure!(
        rom.read_n(pc, bytes.len())?.iter().all(|&v| v == 0xff),
        "Pickup message overlaps existing data at {address:06X}"
    );
    rom.write_n(pc, bytes)
}

pub fn install(rom: &mut Rom, game: &Value) -> Result<()> {
    let mut table = [0u8; 512];
    let mut text = Vec::new();
    let mut messages = BTreeMap::new();
    for (loc, p) in game["placements"]
        .as_object()
        .context("Missing placements")?
    {
        let owner = match p["game"].as_str() {
            Some("m1") => "(M1)",
            Some("m2") => "(M2)",
            Some("m4") => "(M4)",
            Some("m3" | "none") => continue,
            _ => anyhow::bail!("Unknown pickup owner at {loc}"),
        };
        let (item, label) = match p["shared"].as_str() {
            Some(shared) => (shared, "(Shared)"),
            None => (p["item"].as_str().context("Missing item")?, owner),
        };
        let id = game["maprando"]["logic"]["locations"][loc]["id"]
            .as_u64()
            .context("Missing pickup ID")?;
        ensure!(id < 256, "Invalid pickup ID at {loc}");
        let ptr = match messages.entry((item, label)) {
            std::collections::btree_map::Entry::Occupied(entry) => *entry.get(),
            std::collections::btree_map::Entry::Vacant(entry) => {
                let address = TEXT + text.len();
                let tiles = message_tiles(item, label)?;
                ensure!(
                    address + 2 + tiles.len() <= 0x860000,
                    "Pickup messages exceed bank 85"
                );
                text.extend((tiles.len() as u16).to_le_bytes());
                text.extend(tiles);
                *entry.insert(address as u16)
            }
        };
        table[id as usize * 2..id as usize * 2 + 2].copy_from_slice(&ptr.to_le_bytes());
    }
    write_free(rom, TABLE, &table)?;
    write_free(rom, TEXT, &text)?;

    // All three foreign PLM forms run this after setting the check bit. Skip
    // the donor's equipment and use SM's normal blocking pickup dialog instead.
    write_free(
        rom,
        0x84F140,
        &[
            0xC8, 0xC8, 0xC8, // INY x3: next PLM instruction
            0xDA, 0xBD, 0xC7, 0x1D, 0x0A, 0xAA, // PHX / LDA room argument,X / ASL / TAX
            0xBF, 0x00, 0xCA, 0x85, 0xFA, 0xC9, 0, 0, // LDA.l table,X / PLX / CMP #0
            0xF0, 0x07, 0xA9, 0x1E, 0, // BEQ done / LDA #$001E
            0x22, 0x80, 0x80, 0x85, 0x60, // JSL display message / done: RTS
        ],
    )?;
    // Use the small-box layout for our private ID. Retain upstream's native
    // and crash-dialog dispatch, including its timing and dismissal behavior.
    let dispatch = snes2pc(0x858243);
    ensure!(
        rom.read_n(dispatch, 3)? == [0xAD, 0x1F, 0x1C],
        "Unexpected message dispatch"
    );
    rom.write_n(dispatch, &[0x4C, 0xC0, 0xC8])?;
    write_free(
        rom,
        0x85C8C0,
        &[
            0xAD, 0x1F, 0x1C, 0xC9, 0x1E, 0, 0xF0, 3, 0x4C, 0x46,
            0x82, // original dispatch with the native message ID in A
            0xA2, 0x65, 0x42, // X = $C900 - native message table base $869B
            0x4C, 0x4F, 0x82, // dispatch our layout through the normal function table
        ],
    )?;
    write_free(rom, 0x85C900, &[0x36, 0x84, 0xA0, 0xC9])?;
    // The native small-box routine leaves X just past its bottom border.
    // Extend both borders by the same tile as column 25 in our text rows.
    write_free(
        rom,
        0x85C9A0,
        &[
            0x20, 0x89, 0x82, 0xA9, 0x0F, 0x2C, // JSR small box / LDA opaque space
            0x8F, 0x32, 0x32, 0x7E, // top border + 25 * 2
            0x9F, 0xF2, 0x31, 0x7E, 0x60, // end - 64 + 25 * 2 / RTS
        ],
    )?;
    let bounds = snes2pc(0x8582F1);
    ensure!(
        rom.read_n(bounds, 8)? == [0xBD, 0x9F, 0x86, 0x85, 0, 0xBD, 0xA5, 0x86],
        "Unexpected message tilemap lookup"
    );
    rom.write_n(bounds, &[0x20, 0x10, 0xC9, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA])?;
    write_free(
        rom,
        0x85C910,
        &[
            0xAD, 0x1F, 0x1C, 0xC9, 0x1E, 0, 0xF0, 9, 0xBD, 0x9F, 0x86, 0x85, 0, 0xBD, 0xA5, 0x86,
            0x60, // original start/end pointers
            0xAE, 0x27, 0x1C, 0xBD, 0xC7, 0x1D, 0x0A, 0xAA, // current PLM -> room argument x2
            0xBD, 0x00, 0xCA, 0xAA, 0x1A, 0x1A, 0x85, 0, // X = record, start = record + 2
            0x18, 0x7D, 0, 0, 0x60, // end = start + length at record
        ],
    )?;
    // The engine uploads its font on opening a dialog. Overlay tile FF in VRAM
    // only for a QuadM pickup. Native dialogs still load their entire original font.
    let font_upload = snes2pc(0x85A8C3);
    ensure!(
        rom.read_n(font_upload, 3)? == [0x20, 0x0E, 0xA9],
        "Unexpected message font DMA"
    );
    rom.write_n(font_upload, &[0x20, 0x50, 0xC9])?;
    write_free(
        rom,
        0x85C950,
        &[
            0x20, 0x0E, 0xA9, // original font DMA
            0xAD, 0x1F, 0x1C, 0xC9, 0x1E, 0, 0xF0, 1, 0x60, // return for native messages
            0xA9, 0xF8, 0x47, 0x8D, 0x16, 0x21, // VRAM destination: BG3 tile FF
            0xA9, 0x80, 0xC9, 0xA2, 0x10, 0, 0xA0, 0x85, 0, // 16 bytes from $85:C980
            0x4C, 0x0E, 0xA9, // tail call to the same DMA routine
        ],
    )?;
    // 2bpp left parenthesis, white (2) on the same opaque black (3) as the letters.
    let mut glyph = Vec::new();
    for ink in [0x0C_u8, 0x18, 0x30, 0x30, 0x30, 0x18, 0x0C, 0x00] {
        glyph.extend([!ink, 0xFF]);
    }
    write_free(rom, 0x85C980, &glyph)
}
