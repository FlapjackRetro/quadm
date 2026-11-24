// SPDX-License-Identifier: GPL-3.0-or-later
// QuadM stand-in sprites (DECISIONS.md #31), step 2: adds the other games' item sprites that AM2R
// has no look-alike for, converted by quadm-sprites from the user's own ROMs. QUADM_STANDINS names
// a folder with atlas.png (one texture page) and atlas.txt, one line per frame:
//     <sprite name> <frame> <x> <y>
// (16x16 frames). Each sprite is made like AM2R's own item sprites (16x16, origin 0,16, a
// rectangle mask). A sprite of that name from an earlier run is replaced. quadm.csx step 4 shows
// them, by name, at the locations quadm_names.ini lists.
using System;
using System.Collections.Generic;
using System.IO;
using ImageMagick;
using UndertaleModLib.Util;

string dir = Environment.GetEnvironmentVariable("QUADM_STANDINS");
if (string.IsNullOrEmpty(dir)) throw new ScriptException("QUADM_STANDINS is not set");
UndertaleSprite model = Data.Sprites.ByName("sItemMWGlass");
if (model == null) throw new ScriptException("QuadM: sItemMWGlass not found (is this Multisquared?)");

MagickImage atlas = TextureWorker.ReadBGRAImageFromFile(Path.Combine(dir, "atlas.png"));
UndertaleEmbeddedTexture page = new();
page.Name = new UndertaleString("Texture " + Data.EmbeddedTextures.Count);
page.TextureData.Image = GMImage.FromMagickImage(atlas).ConvertToPng();
Data.EmbeddedTextures.Add(page);
atlas.Dispose();

var frames = new Dictionary<string, SortedDictionary<int, UndertaleTexturePageItem>>();
foreach (string raw in File.ReadAllLines(Path.Combine(dir, "atlas.txt")))
{
    string line = raw.Trim();
    if (line.Length == 0) continue;
    string[] f = line.Split(' ');
    string name = f[0];
    int frame = int.Parse(f[1]), x = int.Parse(f[2]), y = int.Parse(f[3]);
    UndertaleTexturePageItem item = new();
    item.Name = new UndertaleString("PageItem " + Data.TexturePageItems.Count);
    item.SourceX = (ushort)x; item.SourceY = (ushort)y; item.SourceWidth = 16; item.SourceHeight = 16;
    item.TargetX = 0; item.TargetY = 0; item.TargetWidth = 16; item.TargetHeight = 16;
    item.BoundingWidth = 16; item.BoundingHeight = 16;
    item.TexturePage = page;
    Data.TexturePageItems.Add(item);
    if (!frames.ContainsKey(name)) frames[name] = new SortedDictionary<int, UndertaleTexturePageItem>();
    frames[name][frame] = item;
}

int made = 0;
foreach (var kv in frames)
{
    UndertaleSprite s = Data.Sprites.ByName(kv.Key);
    if (s == null)
    {
        s = new UndertaleSprite();
        s.Name = Data.Strings.MakeString(kv.Key);
        Data.Sprites.Add(s);
    }
    s.Width = 16; s.Height = 16;
    s.MarginLeft = model.MarginLeft; s.MarginRight = model.MarginRight;
    s.MarginTop = model.MarginTop; s.MarginBottom = model.MarginBottom;
    s.OriginX = model.OriginX; s.OriginY = model.OriginY;
    s.BBoxMode = model.BBoxMode; s.SepMasks = model.SepMasks;
    s.Transparent = model.Transparent; s.Smooth = model.Smooth; s.Preload = model.Preload;
    s.Textures.Clear();
    foreach (var fr in kv.Value) s.Textures.Add(new UndertaleSprite.TextureEntry() { Texture = fr.Value });
    s.CollisionMasks.Clear();
    foreach (var m in model.CollisionMasks) s.CollisionMasks.Add(m);
    made++;
}
ScriptMessage("QuadM: " + made + " stand-in sprites imported");
