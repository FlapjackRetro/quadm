// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "randomize.h"

namespace quadm {

// The SM portion of the local seed wizard. Keep both branches' picks when
// backing up, but export only the settings of the selected backend.
class SmSetup {
    struct Value { const char *name, *detail; };
    struct Picker {
        const char *label;
        std::vector<Value> choices;
        int index = 0;
        const Value &value() const { return choices[index]; }
    };
    enum Field { Backend, Skill, Progression, Quality, Objectives, Layout, Doors, Start, Animals, VariaSkill };
    Picker pickers_[10] = {
        {"Backend", {
            {"VARIA Randomizer", "Use QuadM's original Super Metroid backend. Pick a VARIA skill preset and defeat the four main bosses to open Tourian."},
            {"MapRandomizer (Experimental)", "Choose skill and item pacing separately. Shuffled layouts use local map pools. Generate a new batch in Options."}}},
        {"Skill assumptions", {
            {"Basic", "Wall jumps, shinesparks, frozen enemies as platforms, and heat runs with energy to spare."},
            {"Medium", "Adds one-tap shortcharges, short bomb climbs, and underwater crouch and Spring Ball jumps."},
            {"Hard", "Adds mockballs, gate glitches, two-tap shortcharges, and horizontal midair shinesparks."},
            {"Very Hard", "Adds speedballs, three-tap shortcharges, short X-Ray climbs, and more complex shinesparks."},
            {"Expert", "Adds four-tap shortcharges, double Spring Ball jumps, precise ice clips, and grapple jumps."},
            {"Extreme", "Can require underwater wall jumps, moonfalls between frozen enemies, and advanced G-mode setups."}}},
        {"Item progression", {
            {"Normal", "Favors early Morph, Bombs, and an Energy Tank. Several routes can open up quickly."},
            {"Tricky", "Key items arrive at a steady pace and favor harder checks. More routes tend to open by midgame."},
            {"Technical", "Key items and stronger ammo can come late. One route may drive most of the seed."},
            {"Challenge", "Key items and Energy Tanks can both come late. A single route may stay mandatory into late game."}}},
        {"Quality of life", {
            {"Off", "Original door, elevator, and save speeds. Full Mother Brain fight. Simple map dots."},
            {"Low", "Faster doors, elevators, saves, and pause menus. Shorter Mother Brain fight. Unique items get large dots."},
            {"Default", "Adds room outlines, hazard markers, an escape autosave and refill, and 3-tier item markers."},
            {"High", "Animated maps reveal the far side of area transitions. 4-tier markers show Super and Power Bomb ammo as Xs."},
            {"Max", "Adds midair respin and skips the main Mother Brain fight. Uses 4-tier item markers."}}, 2},
        {"Objectives", {
            {"None", "The final barriers have no objective requirements."},
            {"Bosses", "Defeat Kraid, Phantoon, Draygon, and Ridley."},
            {"Minibosses", "Defeat Spore Spawn, Crocomire, Botwoon, and Golden Torizo."},
            {"Chozos", "Complete the Bomb Torizo, Golden Torizo, Bowling Statue, and Acid Chozo objectives."},
            {"Pirates", "Clear the pirates in Pit Room, Baby Kraid Room, Plasma Room, and Metal Pirates Room."},
            {"Metroids", "Clear the Metroids in all four Tourian Metroid rooms."},
            {"Random", "The seed chooses four objectives from across the categories."}}, 1},
        {"Map layout", {
            {"Vanilla", "Rooms keep their original positions and connections."},
            {"Small", "A shorter shuffled map. Omitted rooms have no checks or pickup hints. Map stations use your MapRandomizer settings."},
            {"Familiar", "Shuffles the full map. The ship and bosses stay in their home areas. Heated rooms favor Norfair and water rooms favor Maridia."},
            {"Standard", "Shuffles the full map with short return paths. The ship stays in Crateria and Mother Brain stays in Tourian."},
            {"Wild", "Shuffles the full map with longer return paths and more variation in area sizes. Bundled maps keep the ship and Mother Brain in their home areas."}}},
        {"Doors", {
            {"Blue", "Uses blue doors wherever MapRandomizer would place an ammo or beam lock."},
            {"Ammo", "Distributes red Missile, green Super Missile, and yellow Power Bomb locks."},
            {"Beam", "Mixes ammo locks with doors that require a specific beam."}}, 1},
        {"Start location", {
            {"Ship", "Start at Samus's ship in the Landing Site."},
            {"Random", "The generator chooses a starting location and checks progression from there."}}},
        {"Save the animals", {
            {"No", "The escape route goes straight to the ship."},
            {"Yes", "Visit the animals in the Bomb Torizo room before returning to the ship during the escape."},
            {"Random", "The seed has a 50% chance to require rescuing the animals."}}},
        {"Difficulty", {
            {"Newbie", "For players familiar with the vanilla game, wall jumps, shinesparks, and midair morphs."},
            {"Casual", "Allows easy tricks and avoids hell runs and suitless Maridia."},
            {"Regular", "Assumes experience with the tricks that open up Super Metroid routes."},
            {"Veteran", "Allows tougher traversal tricks and harder combat."},
            {"Expert", "Can require full suitless Maridia and Lower Norfair hell runs."},
            {"Master", "Allows VARIA's hardest tricks and combat requirements."}}, 2}
    };
    enum Page { ChooseBackend, Difficulty, World, Escape };
    Page page_ = ChooseBackend;
    bool varia() const { return pickers_[Backend].index == 0; }
    Field first() const {
        switch (page_) {
        case ChooseBackend: return Backend;
        case Difficulty: return varia() ? VariaSkill : Skill;
        case World: return Objectives;
        case Escape: return Start;
        }
        return Backend;
    }
public:
    void open(bool from_next) { page_ = from_next ? (varia() ? Difficulty : Escape) : ChooseBackend; }
    int rows() const {
        if (page_ == ChooseBackend || (page_ == Difficulty && varia())) return 1;
        return page_ == Escape ? 2 : 3;
    }
    const char *heading() const {
        if (page_ == ChooseBackend) return "Super Metroid backend";
        if (varia()) return "VARIA difficulty";
        if (page_ == Difficulty) return "MapRandomizer settings";
        return page_ == World ? "MapRandomizer world" : "MapRandomizer start and escape";
    }
    std::string label(int row) const {
        const Picker &p = pickers_[first() + row];
        if (page_ == ChooseBackend) return std::string("< ") + p.value().name + " >";
        return std::string(p.label) + "  < " + p.value().name + " >";
    }
    const char *detail(int row) const { return pickers_[first() + row].value().detail; }
    void change(int row, int delta) {
        if (row >= rows()) return;
        Picker &p = pickers_[first() + row];
        const int n = int(p.choices.size());
        p.index = (p.index + n + delta) % n;
    }
    bool advance() {
        if (page_ == Escape || (page_ == Difficulty && varia())) return false;
        page_ = Page(page_ + 1);
        return true;
    }
    bool back() {
        if (page_ == ChooseBackend) return false;
        page_ = Page(page_ - 1);
        return true;
    }
    randomize::LogicChoice choice() const {
        randomize::LogicChoice result;
        if (varia()) {
            static constexpr const char *presets[] = {"newbie", "casual", "regular", "veteran", "expert", "master"};
            result.preset = presets[pickers_[VariaSkill].index];
        } else {
            result.preset = pickers_[Skill].value().name;
            result.progression = pickers_[Progression].value().name;
            result.map = {pickers_[Quality].value().name, pickers_[Objectives].value().name,
                          pickers_[Doors].value().name, pickers_[Start].value().name, pickers_[Animals].value().name,
                          pickers_[Layout].value().name};
        }
        return result;
    }
};
} // namespace quadm
