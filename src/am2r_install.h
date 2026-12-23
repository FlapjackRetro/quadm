// SPDX-License-Identifier: GPL-3.0-or-later
// Installs AM2R for QuadM from the player's own AM2R 1.1 zip, without MSYS2 or any other tool
// (DECISIONS.md #43): the same steps as scripts/install-am2r.sh, which this replaces on Windows.
//
//   <data>/am2r             AM2R Community Updates   vanilla QuadM
//   <data>/am2r-multiworld  Multisquared             randomized QuadM
//
// For each variant: check the zip (SHA-1), get the variant's pinned patch data (deps.lock; fetched,
// never bundled), extract AM2R 1.1, apply the variant's xdelta patches (xdelta3, built in), copy its
// extra files, then run QuadM's own patch (patches/am2r/quadm.csx) with the pinned UndertaleModTool
// CLI. Downloads use curl (part of Windows 10 and 11) and are checked against deps.lock's SHA-256.
// Community Updates comes from its repository's archive at the pinned commit, each file checked
// against data/am2r/am2r-cu.sha256 (GitHub's archives aren't byte-stable; the files are).
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace quadm::am2r_install {

struct Options {
    std::string root = ".";        // QuadM's folder: deps.lock, patches/, data/, deps/
    std::string data = "userdata";
    std::string zip;               // the player's AM2R 1.1 zip
    std::string only;              // "", "vanilla" or "multiworld"
    bool force = false;            // reinstall even if the stamp matches
    bool windows_layout = true;    // AM2R.exe + data.win (the only layout so far; Linux keeps the script)
    std::function<void(const std::string &)> log;   // progress lines (may be empty)
    std::function<void(const std::string &)> progress;   // live transfer updates; defaults to log
};

bool install(const Options &opt, std::string &error);

// ---- pieces, exposed for tests ----
struct LockEntry {
    std::string kind, platform, url, ref, pin;
};
// Entries for `platform` ("windows" / "linux") and "all"; the others are skipped.
bool read_lock(const std::string &path, const std::string &platform, std::map<std::string, LockEntry> &out,
               std::string &error);
// "<sha256>  <path>" lines (sha256sum's format); path relative to the repository's root.
bool read_manifest(const std::string &path, std::vector<std::pair<std::string, std::string>> &out,
                   std::string &error);
// Extracts every file of `zip` whose name starts with `prefix` into `dest`, without the prefix.
// Names that would leave `dest` ("..", absolute) are refused.
bool extract_zip(const std::string &zip, const std::string &dest, const std::string &prefix, std::string &error);
// The stamp an install writes to .quadm-installed: an install with another stamp is redone.
std::string stamp(const std::string &version, const std::string &quadm_csx, const std::string &utmt_ref);

}  // namespace quadm::am2r_install
