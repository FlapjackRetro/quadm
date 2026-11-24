// SPDX-License-Identifier: GPL-3.0-or-later
// Port of VARIA's boss-fight checks (logic/helpers.py: canInflictEnoughDamages,
// computeBossDifficulty and the enoughStuff* helpers), for Super Metroid's {"native"} leaves.
// The preset's numbers come from the logic file's "native" section (tools/logic/extract_sm.py);
// tests compare against data/logic/m3_native_vectors.json, produced by VARIA itself.
#pragma once

#include "json.h"
#include "logic.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace quadm::varia {

class Bosses {
public:
    // Reads doc["native"] (engine "varia_bosses") and maps its items onto the game's item ids.
    bool load(const Json &native, const logic::Game &game, std::string &error);

    // VARIA helper `name` for this inventory: its difficulty, or nothing if the fight fails.
    std::optional<double> run(const std::string &name, const logic::Inventory &inv) const;

    // Adapter for logic::sweep / fill::generate.
    logic::NativeFn native_fn() const;

private:
    struct SMB {
        bool ok = false;
        double diff = 0;
    };
    struct Boss {
        std::optional<double> rate;
        std::vector<std::pair<double, double>> energy;
    };
    struct Ctx;
    enum Item { Missile, Super, PowerBomb, ETank, Reserve, Charge, Ice, Wave, Spazer, Plasma, Varia,
                Gravity, Morph, ScrewAttack, Grapple, XRayScope, SpeedBooster, ItemCount };

    double algo(const char *key) const;
    SMB knows(const char *name) const;
    bool patch(const char *name) const;

    int ids_[ItemCount] = {};
    std::map<std::string, double> algo_;
    std::map<std::string, Boss> bosses_;
    std::map<std::string, SMB> knows_;
    std::map<std::string, bool> patches_;
    double easy_ = 1, medium_ = 5;
};

// Python's round(x, ndigits): correctly rounded, ties to even on the exact binary value.
double python_round(double x, int ndigits);

}  // namespace quadm::varia
