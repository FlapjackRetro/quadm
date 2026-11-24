-- SPDX-License-Identifier: GPL-3.0-or-later
-- QuadM's PopTracker pack (DECISIONS.md #59). The hub writes the rest of the pack (items,
-- layouts, pictures, scripts/codes.lua) into userdata from data/tracker and the sprite bank.

Tracker:AddItems("items/items.json")
Tracker:AddLayouts("layouts/none.json")

if ScriptHost.AddVariableWatch then
    ScriptHost:LoadScript("scripts/codes.lua")
    ScriptHost:LoadScript("scripts/autotracking.lua")
end
