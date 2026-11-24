-- SPDX-License-Identifier: GPL-3.0-or-later
-- Auto-tracking over UAT: the hub serves ws://localhost:65399 while it runs. Every variable is an
-- item code with the number of that item the game has, plus "layout", the layout file that fits
-- the seed being played (one grid per game, or shared majors). The list of names and layouts is
-- scripts/codes.lua, which the hub writes with the pack.

local function update(store, vars)
    for _, var in ipairs(vars) do
        local val = store:ReadVariable(var)
        if var == "layout" then
            -- only layouts the hub wrote, so a stray value can't name another file
            if type(val) == "string" and QUADM_LAYOUTS[val] then
                Tracker:AddLayouts("layouts/" .. val .. ".json")
            end
        else
            local o = Tracker:FindObjectForCode(var)
            if o then
                local n = type(val) == "number" and val or 0
                if o.Type == "consumable" then
                    o.AcquiredCount = n
                else
                    o.Active = n > 0
                end
            end
        end
    end
end

ScriptHost:AddVariableWatch("quadm", QUADM_VARIABLES, update)
