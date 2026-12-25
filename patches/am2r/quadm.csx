// SPDX-License-Identifier: GPL-3.0-or-later
// QuadM's patch for an installed AM2R: either AM2R Community Updates 1.5.5 (vanilla QuadM) or
// Multisquared (randomized QuadM) (decisions #12, #14). Run by scripts/install-am2r with the
// UndertaleModTool CLI, after the variant is installed. Contains only QuadM's own code; neither
// variant's files are edited or redistributed.
//
// The two variants differ only where noted: Multisquared keeps saves in multiworld/ (via
// global.savedirectory) and has the oMWConnector object; Community Updates keeps saves at the top
// of its save folder ("save1".."save3") and has no connection to make.
//
//  1. Own save folder: renames the game so GameMaker keeps its files (saves, settings) in
//     %LOCALAPPDATA%\QuadM-AM2R instead of %LOCALAPPDATA%\AM2R (Linux runner: ~/.config/QuadM-AM2R
//     instead of ~/.config/AM2R), so QuadM never touches the saves of a separate AM2R or
//     Multisquared install. Works the same on data.win (Windows) and game.unx (Linux).
//  2. Boot file: when the hub starts the game it writes quadm_boot.ini into the game's save
//     folder. At the title screen the patch reads it, closes and deletes it, and then
//       - Multisquared only: opens the connection (replaces Options > Multiworld > Connect),
//       - Slot=N (1-3) with a save in that slot: loads it straight away, skipping the title screen
//         and file select.
//     The file is closed before the connection object is created: oMWConnector's Create event
//     opens and closes its own INI file, and GameMaker has only one INI file open at a time.
//     Deleting the file makes this happen once per launch: quitting to the title later is normal.
//  3. Started by the hub (boot file present): the 3-second "A controller is recommended" screen
//     (rm_controller) moves on after one frame instead, and the display settings the hub asks for
//     ([Display] Widescreen, Scale) are applied the way AM2R's own options menu does it, then
//     saved with the game's save_gameoptions(). (The hub used to edit config.ini itself; when that
//     file didn't exist yet, the partial file it created made AM2R skip writing its defaults, so
//     every controller setting read back with the wrong fallback value.)
//  4. Multisquared only: another QuadM game's item (multi-world pool). The hub sends its
//     look-alike item number in the placement and writes quadm_names.ini ([Names] <location
//     number>=<text>, e.g. "Charge Beam (M1)"; [Sprites] <location number>=<sprite name>) into
//     the save folder. When an item is set up (scr_multiItem_Create, which picks its sprite and
//     pickup text), a name for its location replaces the pickup text, and a sprite name replaces
//     the sprite (AM2R's own, or a stand-in quadm-sprites added: DECISIONS.md #31). The game grants nothing on pickup either way: only what the hub
//     sends back.
//
// The controller reads launch settings from the hub's INI file. An earlier attempt to
// pass them through parameter_count()/parameter_string() crashed this GameMaker 1.4 build.

const string QuadmName = "QuadM-AM2R";

void Require(bool ok, string what)
{
    if (!ok) throw new ScriptException("QuadM patch: " + what);
}

Require(Data.GeneralInfo.Name.Content == "AM2R" || Data.GeneralInfo.Name.Content == QuadmName,
        "unexpected game name '" + Data.GeneralInfo.Name.Content + "' (is this an AM2R data.win?)");
bool multiworld = Data.GameObjects.ByName("oMWConnector") != null;
Require(Data.GameObjects.ByName("oDrawTitleBG") != null, "oDrawTitleBG not found");
Require(Data.Rooms.ByName("rm_loading") != null, "rm_loading not found");
var introCreate = Data.Code.ByName("gml_Object_oIntroController_Create_0");
Require(introCreate != null, "oIntroController Create event not found");

// Refuse to stack a second copy of the boot code.
var titleCreate = Data.Code.ByName("gml_Object_oDrawTitleBG_Create_0");
Require(titleCreate != null, "oDrawTitleBG Create event not found");
Require(!GetDecompiledText(titleCreate).Contains("quadm_boot.ini"), "data.win is already patched");

// 1. Save folder
Data.GeneralInfo.Name = Data.Strings.MakeString(QuadmName);
Data.GeneralInfo.FileName = Data.Strings.MakeString(QuadmName);

// 2. Boot code, appended to the title background's Create event (by then oControl has set up
// globals, including global.savedirectory). Mirrors the title menu's own load path: oSlotMenu1
// requires oMWConnector, sets global.newgame = 0 and calls room_change(rm_loading).
var loadingRoom = Data.Rooms.IndexOf(Data.Rooms.ByName("rm_loading"));
UndertaleModLib.Compiler.CodeImportGroup importGroup = new(Data);
string saveFile = multiworld ? "global.savedirectory + string(ini_read_real(\"Boot\", \"Slot\", 0))"
                              : "\"save\" + string(ini_read_real(\"Boot\", \"Slot\", 0))";
string connect = multiworld ? @"
        if (!instance_exists(oMWConnector))
        {
            instance_create(0, 0, oMWConnector);
        }" : "";
importGroup.QueueAppend(titleCreate, @"
if (file_exists(""quadm_boot.ini""))
{
    ini_open(""quadm_boot.ini"");
    if (ini_read_real(""Boot"", ""Slot"", 0) >= 1 && ini_read_real(""Boot"", ""Slot"", 0) <= 3 && file_exists(" + saveFile + @"))
    {
        global.saveslot = ini_read_real(""Boot"", ""Slot"", 0) - 1;
        global.gamestarted = 1;
        global.newgame = 0;
        ini_close();
        file_delete(""quadm_boot.ini"");" + connect + @"
        room_change(" + loadingRoom + @", 0);
    }
    else
    {
        ini_close();
        file_delete(""quadm_boot.ini"");" + connect + @"
    }
}
");
// 3. Controller splash: its Create event sets alarm[0] = 180, and Alarm 0 goes to the title.
// It runs after oControl has loaded the options (and after AM2R created a full default config.ini
// if there was none), so display settings set here stick. The boot file stays for the title.
importGroup.QueueAppend(introCreate, @"
if (file_exists(""quadm_boot.ini""))
{
    alarm[0] = 1;
    ini_open(""quadm_boot.ini"");
    global.widescreen_enabled = ini_read_real(""Display"", ""Widescreen"", global.widescreen_enabled);
    global.opscale = ini_read_real(""Display"", ""Scale"", global.opscale);
    ini_close();
    global.opfullscreen = 0;
    oControl.widescreen = global.widescreen_enabled;
    apply_screenres();
    save_gameoptions();
}
");
// 4. Other games' item names (Multisquared only). Local variables only (see above).
if (multiworld)
{
    var multiItemCreate = Data.Code.ByName("gml_Script_scr_multiItem_Create");
    Require(multiItemCreate != null, "scr_multiItem_Create not found");
    importGroup.QueueAppend(multiItemCreate, @"
if (itemid >= 0 && file_exists(""quadm_names.ini""))
{
    ini_open(""quadm_names.ini"");
    var quadmName = ini_read_string(""Names"", string(itemid), """");
    var quadmSprite = ini_read_string(""Sprites"", string(itemid), """");
    ini_close();
    if (quadmName != """")
    {
        text1 = quadmName;
        text2 = """";
    }
    if (quadmSprite != """")
    {
        var quadmIndex = asset_get_index(quadmSprite);
        if (quadmIndex >= 0)
        {
            sprite_index = quadmIndex;
        }
    }
}
");

    // 5. QuadM region hints: only the pause map's down-arrow text is replaced.
    // global.currentroom is the gameplay room the subscreen returns to when closed.
    // Match its area prefix first, then its nest and room exceptions. The final name must
    // match the section written by the hub in quadm_dna.ini.
    var controlCreate = Data.Code.ByName("gml_Object_oControl_Create_0");
    Require(controlCreate != null, "oControl Create event not found");
    importGroup.QueueAppend(controlCreate, @"
quadmDnaHints = 0;
if (file_exists(""quadm_boot.ini""))
{
    ini_open(""quadm_boot.ini"");
    quadmDnaHints = ini_read_real(""Boot"", ""DnaHints"", 0);
    ini_close();
}
");
    var mapCreate = Data.Code.ByName("gml_Object_oSS_Fg_Create_0");
    Require(mapCreate != null && GetDecompiledText(mapCreate).Contains("metrtext2"), "pause-map counter not found");
    importGroup.QueueAppend(mapCreate, @"
if (oControl.quadmDnaHints && file_exists(""quadm_dna.ini""))
{
    var quadmRoom = room_get_name(global.currentroom);
    var quadmRegion = """";
    switch (string_copy(quadmRoom, 1, 5))
    {
        case ""rm_a0"": quadmRegion = ""Main Caves""; break;
        case ""rm_a1"": quadmRegion = ""Golden Temple""; break;
        case ""rm_a2"": quadmRegion = ""Hydro Station""; break;
        case ""rm_a3"": quadmRegion = ""Industrial Complex""; break;
        case ""rm_a4"": quadmRegion = ""The Tower""; break;
        case ""rm_a5"": quadmRegion = ""Distribution Center""; break;
        case ""rm_a6"": quadmRegion = ""Deep Caves""; break;
        case ""rm_a8"": quadmRegion = ""GFS Thoth""; break;
    }
    switch (string_copy(quadmRoom, 1, 6))
    {
        case ""rm_a1b"": quadmRegion = ""Golden Temple Nest""; break;
        case ""rm_a2c"": quadmRegion = ""Hydro Nest""; break;
        case ""rm_a3b"": quadmRegion = ""Industrial Complex Nest""; break;
        case ""rm_a6b"": quadmRegion = ""Omega Nest""; break;
    }
    switch (quadmRoom)
    {
        case ""rm_a0h14"": quadmRegion = ""Research Camp Dual Alphas""; break;
        case ""rm_a0h15"": quadmRegion = ""GFS Thoth""; break;
        case ""rm_a0h18"": case ""rm_a0h19"": case ""rm_a0h20"":
        case ""rm_a0h21"": case ""rm_a0h22"": case ""rm_a0h23"": quadmRegion = ""Mines""; break;
        case ""rm_a0h30"": case ""rm_a0h30a"": case ""rm_a0h31"": case ""rm_a0h32"":
        case ""rm_a0h33"": case ""rm_a0h34"": case ""rm_a0h35"": quadmRegion = ""Deep Caves""; break;
        case ""rm_a2h01"": quadmRegion = ""Main Caves""; break;
        case ""rm_a2c10"": quadmRegion = ""Hydro Station""; break;
        case ""rm_a5c18"": quadmRegion = ""Distribution Center Alpha Squadron""; break;
    }
    var quadmCount = 0;
    if (quadmRegion != """")
    {
        ini_open(""quadm_dna.ini"");
        var quadmTotal = ini_read_real(quadmRegion, ""Count"", 0);
        for (var quadmI = 0; quadmI < quadmTotal; quadmI += 1)
        {
            var quadmId = ini_read_real(quadmRegion, string(quadmI), -1);
            if (quadmId >= 310 && quadmId <= 355)
            {
                if (global.metdead[quadmId - 310] != 1) quadmCount += 1;
            }
            else if (quadmId >= 0 && quadmId < 310)
            {
                if (global.item[quadmId] != 1) quadmCount += 1;
            }
        }
        ini_close();
    }
    metrtext2 = to_string_lz(quadmCount);
}
");
}
else
{
    // Community Updates has the same ship outro as Multisquared, but no GameCompleted link.
    // The hub supplies a fresh marker filename per launch so a previous ending cannot clear this slot.
    var controlCreate = Data.Code.ByName("gml_Object_oControl_Create_0");
    var shipOutro = Data.Code.ByName("gml_Object_oShipOutro_Create_0");
    Require(controlCreate != null && shipOutro != null, "Community Updates ending events not found");
    importGroup.QueueAppend(controlCreate, @"
quadmFinishFile = """";
if (file_exists(""quadm_boot.ini""))
{
    ini_open(""quadm_boot.ini"");
    quadmFinishFile = ini_read_string(""Boot"", ""FinishFile"", """");
    ini_close();
}
");
    importGroup.QueueAppend(shipOutro, @"
if (oControl.quadmFinishFile != """")
{
    var quadmFile = file_text_open_write(oControl.quadmFinishFile);
    if (quadmFile >= 0)
    {
        file_text_write_string(quadmFile, ""1"");
        file_text_close(quadmFile);
    }
}
");
}
importGroup.Import();
ScriptMessage("QuadM patch applied (" + (multiworld ? "Multisquared" : "Community Updates") +
              "): saves in %LOCALAPPDATA%\\" + QuadmName + " (Linux: ~/.config/" + QuadmName + "), boot file enabled" +
              (multiworld ? ", other games' item names" : ""));
