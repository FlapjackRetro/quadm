# SPDX-License-Identifier: GPL-3.0-or-later
"""Super Metroid's boss fights for the logic's {"native"} leaves: a port of src/varia_bosses.cpp,
which ports VARIA (github.com/theonlydude/RandomMetroidSolver, GPL-3.0; line numbers are
variaRandomizer/logic/helpers.py). The preset's numbers come from the logic file's "native"
section; the C++ port is checked against VARIA's own results (m3_native_vectors.json) and this
one against the same vectors (tools/apworld/test_quadm.py)."""

from __future__ import annotations

import math
from typing import Callable, Dict, List, Optional, Tuple

ITEM_KEYS = ("Missile", "Super", "PowerBomb", "ETank", "Reserve", "Charge", "Ice", "Wave", "Spazer",
             "Plasma", "Varia", "Gravity", "Morph", "ScrewAttack", "Grapple", "XRayScope", "SpeedBooster")

# VARIA's SMBool: (possible, difficulty)
SMB = Tuple[bool, float]
NO: SMB = (False, 0.0)


def _wand(*args: SMB) -> SMB:
    d = 0.0
    for ok, diff in args:
        if not ok:
            return NO
        d += diff
    return (True, d)


def _wandmax(*args: SMB) -> SMB:
    d = 0.0
    for ok, diff in args:
        if not ok:
            return NO
        d = max(d, diff)
    return (True, d)


def _wor(*args: SMB) -> SMB:   # min(args): possible before not, then the easiest
    best: Optional[SMB] = None
    for a in args:
        if a[0] and (best is None or a[1] < best[1]):
            best = a
    return best if best is not None else NO


class Bosses:
    """The native section of one Super Metroid logic file."""

    def __init__(self, native: dict):
        if native.get("engine") != "varia_bosses":
            raise ValueError("logic file has no varia_bosses native section")
        self.items: Dict[str, Optional[str]] = {k: native["items"].get(k) for k in ITEM_KEYS}
        self.algo: Dict[str, float] = dict(native["algo"])
        self.bosses: Dict[str, Tuple[Optional[float], List[Tuple[float, float]]]] = {
            name: (b.get("rate"), [(e[0], e[1]) for e in b.get("energy", [])])
            for name, b in native["bosses"].items()}
        self.knows: Dict[str, SMB] = {n: (k["known"], k["difficulty"]) for n, k in native["knows"].items()}
        self.patches: Dict[str, bool] = dict(native["patches"])
        self.easy: float = native["easy"]
        self.medium: float = native["medium"]

    def run(self, name: str, count: Callable[[str], int]) -> Optional[float]:
        """VARIA helper `name` for the inventory `count` describes (item name in the logic file ->
        how many): its difficulty, or None when the fight fails."""
        ok, diff = _Ctx(self, count).call(name)
        return diff if ok else None


class _Ctx:
    def __init__(self, b: Bosses, count: Callable[[str], int]):
        self.b = b
        self._count = count
        self._cache: Dict[str, int] = {}

    def count(self, key: str) -> int:
        if key not in self._cache:
            name = self.b.items.get(key)
            self._cache[key] = self._count(name) if name else 0
        return self._cache[key]

    def have(self, key: str) -> SMB:
        return (self.count(key) > 0, 0.0)

    def algo(self, key: str) -> float:
        if key not in self.b.algo:
            raise KeyError("VARIA setting missing: " + key)
        return self.b.algo[key]

    def knows(self, name: str) -> SMB:
        if name not in self.b.knows:
            raise KeyError("VARIA technique missing: " + name)
        return self.b.knows[name]

    def patch(self, name: str) -> bool:
        return bool(self.b.patches.get(name, False))

    def call(self, name: str) -> SMB:
        fn = {
            "enoughStuffSporeSpawn": self.enoughStuffSporeSpawn, "enoughStuffCroc": self.enoughStuffCroc,
            "enoughStuffBotwoon": self.enoughStuffBotwoon, "enoughStuffGT": self.enoughStuffGT,
            "enoughStuffsRidley": self.enoughStuffsRidley, "enoughStuffsKraid": self.enoughStuffsKraid,
            "enoughStuffsDraygon": self.enoughStuffsDraygon, "enoughStuffsPhantoon": self.enoughStuffsPhantoon,
            "enoughStuffsMotherbrain": self.enoughStuffsMotherbrain,
        }.get(name)
        if fn is None:
            raise KeyError("unknown VARIA native rule " + name)
        return fn()

    # --- helpers.py

    def energyReserveCount(self) -> int:   # 20
        return self.count("ETank") + self.count("Reserve")

    def energyReserveCountOk(self, n: float, diff: float = 0.0) -> SMB:
        return (self.energyReserveCount() >= n, diff)

    def itemCountOk(self, key: str, n: int) -> SMB:
        return (self.count(key) >= n, 0.0)

    def canFireChargedShots(self) -> SMB:   # 108
        return _wor(self.have("Charge"), (self.patch("NerfedCharge"), 0.0))

    def haveMissileOrSuper(self) -> SMB:   # 192
        return _wor(self.have("Missile"), self.have("Super"))

    def getDmgReduction(self, envDmg: bool) -> float:   # 47
        ret = 1.0
        varia, grav = self.count("Varia") > 0, self.count("Gravity") > 0
        if self.patch("NoGravityEnvProtection"):
            if varia:
                ret = 4.0 if envDmg else 2.0
            if grav and not envDmg:
                ret = 4.0
            return ret
        if self.patch("ProgressiveSuits"):
            if varia:
                ret *= 2
            if grav:
                ret *= 2
            return ret
        if varia:
            ret = 2.0
        if grav:
            ret = 4.0
        return ret

    def getBeamDamage(self) -> float:   # 325
        ice, wave = self.count("Ice") > 0, self.count("Wave") > 0
        plasma, spazer = self.count("Plasma") > 0, self.count("Spazer") > 0
        if ice and wave and plasma:
            return 300
        if wave and plasma:
            return 250
        if ice and plasma:
            return 200
        if plasma:
            return 150
        if ice and wave and spazer:
            return 100
        if wave and spazer:
            return 70
        if ice and spazer:
            return 60
        if ice and wave:
            return 60
        if wave:
            return 50
        if spazer:
            return 40
        if ice:
            return 30
        return 20

    def canInflictEnoughDamages(self, bossEnergy: float, doubleSuper: bool = False, charge: bool = True,
                                power: bool = False, givesDrops: bool = True, ignoreMissiles: bool = False,
                                ignoreSupers: bool = False, missilesOffset: int = 0, supersOffset: int = 0,
                                powerBombsOffset: int = 0) -> Tuple[float, float]:   # 375
        standardDamage = 0.0
        if self.canFireChargedShots()[0] and charge:
            standardDamage = self.getBeamDamage()
        chargeDamage = standardDamage
        if self.count("Charge") > 0:
            chargeDamage *= 3.0

        missilesAmount = max(0, self.count("Missile") - missilesOffset) * 5
        missilesDamage = 0.0 if ignoreMissiles else float(missilesAmount * 100)
        supersAmount = max(0, self.count("Super") - supersOffset) * 5
        oneSuper = 0.0 if ignoreSupers else 300.0
        if doubleSuper:
            oneSuper *= 2
        supersDamage = supersAmount * oneSuper
        powerDamage = 0.0
        powerAmount = 0
        if power and self.count("PowerBomb") > 0:
            powerAmount = max(0, self.count("PowerBomb") - powerBombsOffset) * 5
            powerDamage = float(powerAmount * 200)
        canBeatBoss = chargeDamage > 0 or givesDrops or (missilesDamage + supersDamage + powerDamage) >= bossEnergy
        if not canBeatBoss:
            return (0.0, 0.0)

        ammoMargin = (missilesDamage + supersDamage + powerDamage) / bossEnergy
        if chargeDamage > 0:
            ammoMargin += 2

        missilesDPS = self.algo("missilesPerSecond") * 100.0
        supersDPS = self.algo("supersPerSecond") * 300.0
        if doubleSuper:
            supersDPS *= 2
        powerDPS = self.algo("powerBombsPerSecond") * 200.0 if powerDamage > 0 else 0.0
        chargeDPS = chargeDamage * self.algo("chargedShotsPerSecond")

        # a dict literal: a later entry with the same DPS replaces the earlier one
        dps = {missilesDPS: (float(missilesAmount), 100.0), supersDPS: (float(supersAmount), oneSuper),
               powerDPS: (float(powerAmount), 200.0), chargeDPS: (10000.0, chargeDamage)}
        secs = 0.0
        for rate in sorted(dps, reverse=True):
            amount, one = dps[rate]
            if rate == 0 or one == 0 or amount == 0:
                continue
            fire = min(bossEnergy / one, amount)
            secs += fire * (one / rate)
            bossEnergy -= fire * one
            if bossEnergy <= 0:
                break
        if bossEnergy > 0:
            secs += bossEnergy * self.algo("missileDropsPerMinute") * 100 / 60
        return (ammoMargin, secs)

    def computeBossDifficulty(self, ammoMargin: float, secs: float, boss: str, energyDiff: float = 0.0) -> float:
        """459; -1 when the energy is below the table."""
        if boss not in self.b.bosses:
            raise KeyError("VARIA boss table missing: " + boss)
        rate, table = self.b.bosses[boss]
        duration = secs / rate if rate else 120.0
        suitsCoeff = self.getDmgReduction(False) / 2.0
        energy = suitsCoeff * (1 + self.energyReserveCount() + energyDiff)
        difficulty = self.b.medium
        if table:
            current = table[0][0]
            if energy < current:
                return -1
            sup = None
            sup_diff = 0.0
            difficulty = table[0][1]
            for k, d in table:
                if k > energy:
                    sup, sup_diff = k, d
                    break
                current, difficulty = k, d
            if energy > current and sup is not None:
                difficulty += (sup_diff - difficulty) / (sup - current) * (energy - current)
        difficulty *= duration / 120
        diffAdjust = 1 - (ammoMargin - self.algo("ammoMarginIfNoCharge"))
        if diffAdjust > 1:
            difficulty *= diffAdjust
        return round(difficulty, 2)

    def adjustHealthDropDiff(self, difficulty: float) -> float:   # 601
        dmgRed = self.getDmgReduction(False)
        if dmgRed < 2:
            difficulty *= self.algo("dmgReductionDifficultyFactor")
        elif dmgRed > 2:
            difficulty /= self.algo("dmgReductionDifficultyFactor")
        return difficulty

    def enoughStuffSporeSpawn(self) -> SMB:   # 517
        return _wor(self.have("Missile"), self.have("Super"), self.have("Charge"))

    def enoughStuffCroc(self) -> SMB:   # 522
        margin, _ = self.canInflictEnoughDamages(5000, False, True, False, False)
        if margin == 0:
            return _wand(self.knows("LowAmmoCroc"),
                         _wor(self.itemCountOk("Missile", 2), _wand(self.have("Missile"), self.have("Super"))))
        return (True, self.b.easy)

    def _lowStuffFight(self, energy: float, fullHp: float, lowHp: float, knowsName: str, ignoreMissiles: bool,
                       fullDrops: bool, lowDrops: bool) -> SMB:   # Botwoon 535, GT 550
        lowStuff = self.knows(knowsName)
        margin, _ = self.canInflictEnoughDamages(fullHp, False, True, False, fullDrops, ignoreMissiles)
        diff: SMB = (True, self.b.easy)
        if margin == 0 and lowStuff[0]:
            margin, _ = self.canInflictEnoughDamages(lowHp, False, True, False, lowDrops, ignoreMissiles)
            diff = lowStuff
        if margin == 0:
            return NO
        fight = _wor(self.energyReserveCountOk(math.ceil(energy / self.getDmgReduction(False))), lowStuff)
        return _wandmax(fight, diff)

    def enoughStuffBotwoon(self) -> SMB:
        return self._lowStuffFight(4, 6000, 3500, "LowStuffBotwoon", False, False, False)

    def enoughStuffGT(self) -> SMB:
        hasBeams = _wand(self.have("Charge"), self.have("Plasma"))[0]
        return self._lowStuffFight(8, 9000, 3000, "LowStuffGT", True, hasBeams, True)

    def _bigBoss(self, damage: Tuple[float, float], name: str, energyDiff: float = 0.0) -> SMB:
        margin, secs = damage
        if margin == 0:
            return NO
        diff = self.computeBossDifficulty(margin, secs, name, energyDiff)
        return NO if diff < 0 else (True, diff)

    def enoughStuffsRidley(self) -> SMB:   # 566
        if not self.have("Morph")[0] and not self.have("ScrewAttack")[0]:
            return NO
        return self._bigBoss(self.canInflictEnoughDamages(18000, True, True, True, False), "Ridley")

    def enoughStuffsKraid(self) -> SMB:   # 585
        return self._bigBoss(self.canInflictEnoughDamages(1000), "Kraid")

    def enoughStuffsDraygon(self) -> SMB:   # 611
        if not self.have("Morph")[0] and not self.have("Gravity")[0]:
            return NO
        if not self.haveMissileOrSuper()[0]:
            return NO
        margin, secs = self.canInflictEnoughDamages(6000, False, True, False, True, False, False, 2, 2)
        fight: SMB = NO
        if margin > 0:
            diff = self.computeBossDifficulty(margin, secs, "Draygon")
            ok = diff >= 0
            d = diff if ok else 0.0
            if not self.have("Gravity")[0]:
                d *= self.algo("draygonNoGravityMalus")
            if not self.have("Morph")[0]:
                d *= self.algo("draygonNoMorphMalus")
            if self.have("Gravity")[0] and self.have("ScrewAttack")[0]:
                d /= self.algo("draygonScrewBonus")
            d = self.adjustHealthDropDiff(d)
            fight = (ok, d)
        nTanksGrapple = (240 / self.getDmgReduction(True) + 320 / self.getDmgReduction(False)) / 100
        return _wor(fight,
                    _wand(self.knows("DraygonGrappleKill"), self.have("Grapple"), self.energyReserveCountOk(nTanksGrapple)),
                    _wand(self.knows("MicrowaveDraygon"), self.have("Plasma"), self.canFireChargedShots(),
                          self.have("XRayScope")),
                    _wand(self.have("Gravity"), self.energyReserveCountOk(3), self.knows("DraygonSparkKill"),
                          self.have("SpeedBooster")))

    def enoughStuffsPhantoon(self) -> SMB:   # 659
        margin, secs = self.canInflictEnoughDamages(2500, True)
        if margin == 0:
            return NO
        difficulty = self.computeBossDifficulty(margin, secs, "Phantoon")
        if difficulty < 0:
            return NO
        hasCharge = self.canFireChargedShots()
        if self.have("ScrewAttack")[0]:
            difficulty /= self.algo("phantoonFlamesAvoidBonusScrew")
        elif hasCharge[0]:
            difficulty /= self.algo("phantoonFlamesAvoidBonusCharge")
        elif self.count("Missile") <= 2:
            difficulty *= self.algo("phantoonLowMissileMalus")
        difficulty = self.adjustHealthDropDiff(difficulty)
        return _wor((True, difficulty),
                    _wand(self.knows("MicrowavePhantoon"), self.have("Plasma"), self.canFireChargedShots(),
                          self.have("XRayScope")))

    def _mbEtankCheck(self) -> Tuple[bool, float]:   # 691
        if self.patch("NerfedRainbowBeam") or self.patch("TourianSpeedup"):
            return True, (2.8 if self.count("Varia") > 0 else 2.6)
        nTanks = self.energyReserveCount()
        if self.count("Varia") == 0:
            if nTanks < 6:
                return False, 0.0
            return True, -3.0
        return nTanks >= 3, 0.0

    def enoughStuffsMotherbrain(self) -> SMB:   # 708
        if self.canInflictEnoughDamages(3000, False, False, False, False)[0] == 0:
            return NO
        if self.count("Missile") <= 1 or self.count("Super") <= 1:
            return NO
        damage = self.canInflictEnoughDamages(21000, False, True, False, False)
        if damage[0] == 0:
            return NO
        ok, energyDiff = self._mbEtankCheck()
        if not ok:
            return NO
        return self._bigBoss(damage, "MotherBrain", energyDiff)
