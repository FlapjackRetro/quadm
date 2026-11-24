// SPDX-License-Identifier: GPL-3.0-or-later
// QuadM stand-in sprites (DECISIONS.md #31), step 1: exports AM2R's item pickup sprites from the
// user's installed data file, one PNG per frame (<sprite>_<frame>.png, padded to the sprite's
// full size), into the folder named by QUADM_SPRITES_OUT. Run by quadm-sprites with the
// UndertaleModTool CLI; nothing is saved back to the data file.
using System;
using System.IO;
using UndertaleModLib.Util;

string outDir = Environment.GetEnvironmentVariable("QUADM_SPRITES_OUT");
if (string.IsNullOrEmpty(outDir)) throw new ScriptException("QUADM_SPRITES_OUT is not set");
Directory.CreateDirectory(outDir);
string[] names = {
    "sItemBomb", "sItemSpiderBall", "sItemJumpBall", "sItemHijump", "sItemVariaSuit", "sItemSpaceJump",
    "sItemSpeedBooster", "sItemScrewAttack", "sItemGravitySuit", "sItemChargeBeam", "sItemIceBeam",
    "sItemWaveBeam", "sItemSpazerBeam", "sItemPlasmaBeam", "sItemMissile", "sItemSuperMissile",
    "sItemEnergyTank", "sItemPowerBomb", "sItemDNA", "sItemMorphBall"
};
int count = 0;
using (TextureWorker worker = new())
{
    foreach (string n in names)
    {
        UndertaleSprite s = Data.Sprites.ByName(n);
        if (s == null) continue;
        for (int i = 0; i < s.Textures.Count; i++)
        {
            if (s.Textures[i]?.Texture == null) continue;
            worker.ExportAsPNG(s.Textures[i].Texture, Path.Combine(outDir, n + "_" + i + ".png"), null, true);
            count++;
        }
    }
}
ScriptMessage("QuadM: exported " + count + " AM2R item sprite frames");
