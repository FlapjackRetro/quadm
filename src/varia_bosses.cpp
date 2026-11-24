// SPDX-License-Identifier: GPL-3.0-or-later
// Port of VARIA (github.com/theonlydude/RandomMetroidSolver, as shipped in Archipelago's SM world),
// GPL-3.0. Line references are to variaRandomizer/logic/helpers.py.
#include "varia_bosses.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace quadm::varia {

// (varia_bosses.h) Python's round(x, ndigits), so difficulties match VARIA's exactly.
double python_round(double x, int ndigits) {
    // printf with an exact decimal expansion rounds the exact binary value half-to-even, which is
    // what CPython's round() does (glibc and the UCRT both print exactly).
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", ndigits, x);
    return std::strtod(buf, nullptr);
}

// The native section's item keys, in Item order.
static const char *const kItemKeys[] = {"Missile", "Super", "PowerBomb", "ETank", "Reserve", "Charge", "Ice",
                                        "Wave", "Spazer", "Plasma", "Varia", "Gravity", "Morph", "ScrewAttack",
                                        "Grapple", "XRayScope", "SpeedBooster"};

// (varia_bosses.h) The logic file's native section: which items are which, VARIA's
// settings (algo), each boss's energy table and rate, the preset's techniques (knows)
// and patches, and the easy/medium difficulty marks.
bool Bosses::load(const Json &native, const logic::Game &game, std::string &error) {
    if (native["engine"].as_string() != "varia_bosses") {
        error = "logic file has no varia_bosses native section";
        return false;
    }
    for (int i = 0; i < ItemCount; ++i) {
        const Json &name = native["items"][kItemKeys[i]];
        auto it = name.is_string() ? game.item_ids.find(name.as_string()) : game.item_ids.end();
        ids_[i] = it == game.item_ids.end() ? -1 : it->second;  // -1: never held
    }
    for (const auto &[k, v] : native["algo"].members()) algo_[k] = v.as_number();
    for (const auto &[name, b] : native["bosses"].members()) {
        Boss boss;
        if (b["rate"].is_number()) boss.rate = b["rate"].as_number();
        for (const Json &pair : b["energy"].items()) boss.energy.emplace_back(pair[0].as_number(), pair[1].as_number());
        bosses_[name] = boss;
    }
    for (const auto &[name, k] : native["knows"].members())
        knows_[name] = SMB{k["known"].as_bool(), k["difficulty"].as_number()};
    for (const auto &[name, p] : native["patches"].members()) patches_[name] = p.as_bool();
    easy_ = native["easy"].as_number();
    medium_ = native["medium"].as_number();
    return true;
}

// A setting the port needs is missing: the logic file and this code disagree, so throw.
double Bosses::algo(const char *key) const {
    auto it = algo_.find(key);
    if (it == algo_.end()) throw std::runtime_error(std::string("VARIA setting missing: ") + key);
    return it->second;
}

Bosses::SMB Bosses::knows(const char *name) const {
    auto it = knows_.find(name);
    if (it == knows_.end()) throw std::runtime_error(std::string("VARIA technique missing: ") + name);
    return it->second;
}

// A patch not listed is off.
bool Bosses::patch(const char *name) const {
    auto it = patches_.find(name);
    return it != patches_.end() && it->second;
}

// ---------------------------------------------------------------- one evaluation

// One evaluation against one inventory. SMB is VARIA's SMBool: possible or not, and how
// hard (diff). wand adds difficulties, wandmax takes the largest, wor the easiest
// possible. Functions keep VARIA's names; trailing numbers are helpers.py lines.
struct Bosses::Ctx {
    const Bosses &b;
    const logic::Inventory &inv;

    int count(Item i) const {
        int id = b.ids_[i];
        return id >= 0 && id < static_cast<int>(inv.size()) ? inv[static_cast<size_t>(id)] : 0;
    }
    SMB have(Item i) const { return SMB{count(i) > 0, 0}; }
    static SMB wand(std::initializer_list<SMB> args) {
        double d = 0;
        for (const SMB &a : args) {
            if (!a.ok) return {};
            d += a.diff;
        }
        return {true, d};
    }
    static SMB wandmax(std::initializer_list<SMB> args) {
        double d = 0;
        for (const SMB &a : args) {
            if (!a.ok) return {};
            if (a.diff > d) d = a.diff;
        }
        return {true, d};
    }
    static SMB wor(std::initializer_list<SMB> args) {  // min(args): true before false, then difficulty
        const SMB *best = nullptr;
        for (const SMB &a : args)
            if (a.ok && (!best || a.diff < best->diff)) best = &a;
        return best ? *best : SMB{};
    }

    int energyReserveCount() const { return count(ETank) + count(Reserve); }                       // 20
    SMB energyReserveCountOk(double n, double diff = 0) const { return {energyReserveCount() >= n, diff}; }
    SMB itemCountOk(Item i, int n) const { return {count(i) >= n, 0}; }
    SMB canFireChargedShots() const { return wor({have(Charge), SMB{b.patch("NerfedCharge"), 0}}); }  // 108
    SMB haveMissileOrSuper() const { return wor({have(Missile), have(Super)}); }                    // 192

    double getDmgReduction(bool envDmg) const {  // 47
        double ret = 1.0;
        bool varia = count(Varia) > 0, grav = count(Gravity) > 0;
        if (b.patch("NoGravityEnvProtection")) {
            if (varia) ret = envDmg ? 4.0 : 2.0;
            if (grav && !envDmg) ret = 4.0;
            return ret;
        }
        if (b.patch("ProgressiveSuits")) {
            if (varia) ret *= 2;
            if (grav) ret *= 2;
            return ret;
        }
        if (varia) ret = 2.0;
        if (grav) ret = 4.0;
        return ret;
    }

    double getBeamDamage() const {  // 325
        bool ice = count(Ice) > 0, wave = count(Wave) > 0, plasma = count(Plasma) > 0, spazer = count(Spazer) > 0;
        if (ice && wave && plasma) return 300;
        if (wave && plasma) return 250;
        if (ice && plasma) return 200;
        if (plasma) return 150;
        if (ice && wave && spazer) return 100;
        if (wave && spazer) return 70;
        if (ice && spazer) return 60;
        if (ice && wave) return 60;
        if (wave) return 50;
        if (spazer) return 40;
        if (ice) return 30;
        return 20;
    }

    struct Damage {
        double ammoMargin = 0, secs = 0;
    };

    Damage canInflictEnoughDamages(double bossEnergy, bool doubleSuper = false, bool charge = true, bool power = false,
                                   bool givesDrops = true, bool ignoreMissiles = false, bool ignoreSupers = false,
                                   int missilesOffset = 0, int supersOffset = 0, int powerBombsOffset = 0) const {  // 375
        double standardDamage = 0;
        if (canFireChargedShots().ok && charge) standardDamage = getBeamDamage();
        double chargeDamage = standardDamage;
        if (count(Charge) > 0) chargeDamage *= 3.0;

        long missilesAmount = std::max(0, count(Missile) - missilesOffset) * 5;
        double missilesDamage = ignoreMissiles ? 0 : static_cast<double>(missilesAmount * 100);
        long supersAmount = std::max(0, count(Super) - supersOffset) * 5;
        double oneSuper = ignoreSupers ? 0 : 300.0;
        if (doubleSuper) oneSuper *= 2;
        double supersDamage = static_cast<double>(supersAmount) * oneSuper;
        double powerDamage = 0;
        long powerAmount = 0;
        if (power && count(PowerBomb) > 0) {
            powerAmount = std::max(0, count(PowerBomb) - powerBombsOffset) * 5;
            powerDamage = static_cast<double>(powerAmount * 200);
        }
        bool canBeatBoss = chargeDamage > 0 || givesDrops || (missilesDamage + supersDamage + powerDamage) >= bossEnergy;
        if (!canBeatBoss) return {0, 0};

        double ammoMargin = (missilesDamage + supersDamage + powerDamage) / bossEnergy;
        if (chargeDamage > 0) ammoMargin += 2;

        double missilesDPS = b.algo("missilesPerSecond") * 100.0;
        double supersDPS = b.algo("supersPerSecond") * 300.0;
        if (doubleSuper) supersDPS *= 2;
        double powerDPS = powerDamage > 0 ? b.algo("powerBombsPerSecond") * 200.0 : 0.0;
        double chargeDPS = chargeDamage * b.algo("chargedShotsPerSecond");

        // dpsDict: a later entry with the same DPS replaces the earlier one (Python dict literal)
        std::map<double, std::pair<double, double>> dps;
        dps[missilesDPS] = {static_cast<double>(missilesAmount), 100.0};
        dps[supersDPS] = {static_cast<double>(supersAmount), oneSuper};
        dps[powerDPS] = {static_cast<double>(powerAmount), 200.0};
        dps[chargeDPS] = {10000.0, chargeDamage};

        double secs = 0;
        for (auto it = dps.rbegin(); it != dps.rend(); ++it) {
            double rate = it->first, amount = it->second.first, one = it->second.second;
            if (rate == 0 || one == 0 || amount == 0) continue;
            double fire = std::min(bossEnergy / one, amount);
            secs += fire * (one / rate);
            bossEnergy -= fire * one;
            if (bossEnergy <= 0) break;
        }
        if (bossEnergy > 0) secs += bossEnergy * b.algo("missileDropsPerMinute") * 100 / 60;
        return {ammoMargin, secs};
    }

    // 459; returns -1 when the energy is below the table
    double computeBossDifficulty(double ammoMargin, double secs, const Boss &tbl, double energyDiff = 0) const {
        double duration = tbl.rate ? secs / *tbl.rate : 120.0;
        double suitsCoeff = getDmgReduction(false) / 2.0;
        double energy = suitsCoeff * (1 + energyReserveCount() + energyDiff);
        double difficulty = b.medium_;
        if (!tbl.energy.empty()) {
            double current = tbl.energy.front().first;
            if (energy < current) return -1;
            std::optional<double> sup;
            difficulty = tbl.energy.front().second;
            double sup_diff = 0;
            for (const auto &[k, d] : tbl.energy) {
                if (k > energy) {
                    sup = k;
                    sup_diff = d;
                    break;
                }
                current = k;
                difficulty = d;
            }
            if (energy > current && sup) difficulty += (sup_diff - difficulty) / (*sup - current) * (energy - current);
        }
        difficulty *= duration / 120;
        double diffAdjust = 1 - (ammoMargin - b.algo("ammoMarginIfNoCharge"));
        if (diffAdjust > 1) difficulty *= diffAdjust;
        return python_round(difficulty, 2);
    }

    double adjustHealthDropDiff(double difficulty) const {  // 601
        double dmgRed = getDmgReduction(false);
        if (dmgRed < 2) difficulty *= b.algo("dmgReductionDifficultyFactor");
        else if (dmgRed > 2) difficulty /= b.algo("dmgReductionDifficultyFactor");
        return difficulty;
    }

    const Boss &boss(const char *name) const {
        auto it = b.bosses_.find(name);
        if (it == b.bosses_.end()) throw std::runtime_error(std::string("VARIA boss table missing: ") + name);
        return it->second;
    }

    SMB enoughStuffSporeSpawn() const { return wor({have(Missile), have(Super), have(Charge)}); }  // 517

    SMB enoughStuffCroc() const {  // 522
        Damage d = canInflictEnoughDamages(5000, false, true, false, /*givesDrops*/ false);
        if (d.ammoMargin == 0)
            return wand({b.knows("LowAmmoCroc"), wor({itemCountOk(Missile, 2), wand({have(Missile), have(Super)})})});
        return {true, b.easy_};
    }

    SMB lowStuffFight(double energy, double fullHp, double lowHp, const char *knowsName, bool ignoreMissiles,
                      bool fullDrops, bool lowDrops) const {  // Botwoon 535, GT 550
        SMB lowStuff = b.knows(knowsName);
        Damage d = canInflictEnoughDamages(fullHp, false, true, false, fullDrops, ignoreMissiles);
        SMB diff{true, b.easy_};
        if (d.ammoMargin == 0 && lowStuff.ok) {
            d = canInflictEnoughDamages(lowHp, false, true, false, lowDrops, ignoreMissiles);
            diff = lowStuff;
        }
        if (d.ammoMargin == 0) return {};
        SMB fight = wor({energyReserveCountOk(std::ceil(energy / getDmgReduction(false))), lowStuff});
        return wandmax({fight, diff});
    }

    SMB enoughStuffBotwoon() const { return lowStuffFight(4, 6000, 3500, "LowStuffBotwoon", false, false, false); }

    SMB enoughStuffGT() const {
        bool hasBeams = wand({have(Charge), have(Plasma)}).ok;
        return lowStuffFight(8, 9000, 3000, "LowStuffGT", true, hasBeams, true);
    }

    SMB bigBoss(Damage d, const char *name, double energyDiff = 0) const {
        if (d.ammoMargin == 0) return {};
        double diff = computeBossDifficulty(d.ammoMargin, d.secs, boss(name), energyDiff);
        if (diff < 0) return {};
        return {true, diff};
    }

    SMB enoughStuffsRidley() const {  // 566
        if (!have(Morph).ok && !have(ScrewAttack).ok) return {};
        return bigBoss(canInflictEnoughDamages(18000, true, true, true, false), "Ridley");
    }

    SMB enoughStuffsKraid() const { return bigBoss(canInflictEnoughDamages(1000), "Kraid"); }  // 585

    SMB enoughStuffsDraygon() const {  // 611
        if (!have(Morph).ok && !have(Gravity).ok) return {};
        if (!haveMissileOrSuper().ok) return {};
        Damage d = canInflictEnoughDamages(6000, false, true, false, true, false, false, 2, 2);
        SMB fight;
        if (d.ammoMargin > 0) {
            double diff = computeBossDifficulty(d.ammoMargin, d.secs, boss("Draygon"));
            if (diff >= 0) fight = {true, diff};
            if (!have(Gravity).ok) fight.diff *= b.algo("draygonNoGravityMalus");
            if (!have(Morph).ok) fight.diff *= b.algo("draygonNoMorphMalus");
            if (have(Gravity).ok && have(ScrewAttack).ok) fight.diff /= b.algo("draygonScrewBonus");
            fight.diff = adjustHealthDropDiff(fight.diff);
        }
        double nTanksGrapple = (240 / getDmgReduction(true) + 320 / getDmgReduction(false)) / 100;
        return wor({fight,
                    wand({b.knows("DraygonGrappleKill"), have(Grapple), energyReserveCountOk(nTanksGrapple)}),
                    wand({b.knows("MicrowaveDraygon"), have(Plasma), canFireChargedShots(), have(XRayScope)}),
                    wand({have(Gravity), energyReserveCountOk(3), b.knows("DraygonSparkKill"), have(SpeedBooster)})});
    }

    SMB enoughStuffsPhantoon() const {  // 659
        Damage d = canInflictEnoughDamages(2500, true);
        if (d.ammoMargin == 0) return {};
        double difficulty = computeBossDifficulty(d.ammoMargin, d.secs, boss("Phantoon"));
        if (difficulty < 0) return {};
        SMB hasCharge = canFireChargedShots();
        if (have(ScrewAttack).ok) difficulty /= b.algo("phantoonFlamesAvoidBonusScrew");
        else if (hasCharge.ok) difficulty /= b.algo("phantoonFlamesAvoidBonusCharge");
        else if (count(Missile) <= 2) difficulty *= b.algo("phantoonLowMissileMalus");
        difficulty = adjustHealthDropDiff(difficulty);
        SMB fight{true, difficulty};
        return wor({fight, wand({b.knows("MicrowavePhantoon"), have(Plasma), canFireChargedShots(), have(XRayScope)})});
    }

    bool mbEtankCheck(double &energyDiff) const {  // 691
        energyDiff = 0;
        if (b.patch("NerfedRainbowBeam") || b.patch("TourianSpeedup")) {
            energyDiff = count(Varia) > 0 ? 2.8 : 2.6;
            return true;
        }
        int nTanks = energyReserveCount();
        if (count(Varia) == 0) {
            if (nTanks < 6) return false;
            energyDiff = -3;
            return true;
        }
        return nTanks >= 3;
    }

    SMB enoughStuffsMotherbrain() const {  // 708
        if (canInflictEnoughDamages(3000, false, false, false, false).ammoMargin == 0) return {};
        if (count(Missile) <= 1 || count(Super) <= 1) return {};
        Damage d = canInflictEnoughDamages(21000, false, true, false, false);
        if (d.ammoMargin == 0) return {};
        double energyDiff;
        if (!mbEtankCheck(energyDiff)) return {};
        return bigBoss(d, "MotherBrain", energyDiff);
    }
};

// (varia_bosses.h) A boss rule by name: its difficulty, or nothing when not possible.
std::optional<double> Bosses::run(const std::string &name, const logic::Inventory &inv) const {
    Ctx c{*this, inv};
    SMB r;
    if (name == "enoughStuffSporeSpawn") r = c.enoughStuffSporeSpawn();
    else if (name == "enoughStuffCroc") r = c.enoughStuffCroc();
    else if (name == "enoughStuffBotwoon") r = c.enoughStuffBotwoon();
    else if (name == "enoughStuffGT") r = c.enoughStuffGT();
    else if (name == "enoughStuffsRidley") r = c.enoughStuffsRidley();
    else if (name == "enoughStuffsKraid") r = c.enoughStuffsKraid();
    else if (name == "enoughStuffsDraygon") r = c.enoughStuffsDraygon();
    else if (name == "enoughStuffsPhantoon") r = c.enoughStuffsPhantoon();
    else if (name == "enoughStuffsMotherbrain") r = c.enoughStuffsMotherbrain();
    else throw std::runtime_error("unknown VARIA native rule " + name);
    if (!r.ok) return std::nullopt;
    return r.diff;
}

// (varia_bosses.h) A native rule holds when its boss is possible at no more than the
// node's atMost difficulty (the preset's limit).
logic::NativeFn Bosses::native_fn() const {
    return [this](const logic::Game &g, int native, double at_most, const logic::Inventory &inv) {
        std::optional<double> d = run(g.native_names[static_cast<size_t>(native)], inv);
        return d && *d <= at_most;
    };
}

}  // namespace quadm::varia
