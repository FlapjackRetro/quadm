// SPDX-License-Identifier: GPL-3.0-or-later
// The AM2R installer (am2r_install.h, quadm-install-am2r): from the user's official AM2R 1.1
// zip, builds the Community Updates install (vanilla AM2R) and the Multisquared install
// (randomized AM2R), each with QuadM's own patch applied by UndertaleModTool. Everything
// fetched is pinned in deps.lock and checked by hash.
#include "am2r_install.h"

#include "rom_verify.h"   // sha1_hex
#include "sha256.h"
#include "xdelta_apply.h"

#include "miniz.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace fs = std::filesystem;

namespace quadm::am2r_install {

namespace {

constexpr const char *kAm2r11Sha1 = "b6b722a2b4fb366e6e94dfda869d369f4ad93cbc";   // docs/SOURCES.md

bool read_file(const fs::path &p, std::vector<uint8_t> &out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

bool write_file(const fs::path &p, const uint8_t *data, size_t size) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char *>(data), std::streamsize(size));
    return bool(f);
}

std::string quote(const std::string &s) { return "\"" + s + "\""; }

// Runs a command line, its output to the console; true if it exited with 0.
bool run(std::string cmd) {
#if defined(_WIN32)
    cmd = "\"" + cmd + "\"";   // cmd.exe strips one outer pair of quotes
#endif
    return std::system(cmd.c_str()) == 0;
}

// Windows' own curl.exe when present, else curl on PATH.
std::string curl_path() {
#if defined(_WIN32)
    if (const char *root = std::getenv("SystemRoot")) {   // ships with Windows 10 1803 and later
        const fs::path p = fs::path(root) / "System32" / "curl.exe";
        if (fs::is_regular_file(p)) return p.string();
    }
#endif
    return "curl";
}

// Curl's meter starts with total %, total bytes, received %, received bytes,
// and ends with current bytes/sec. The intervening time fields can be blank.
std::string transfer_progress(const std::string &line) {
    std::istringstream fields(line);
    std::string pct, total, received_pct, received, speed;
    if (!(fields >> pct >> total >> received_pct >> received) ||
        pct.find_first_not_of("0123456789") != std::string::npos ||
        received_pct.find_first_not_of("0123456789") != std::string::npos)
        return {};
    std::string field;
    while (fields >> field) speed = field;
    if (speed.empty()) return {};
    auto bytes = [](const std::string &amount) {
        const size_t unit = amount.find_first_of("kMGTPE");
        if (unit == std::string::npos) return amount + " B";
        const char prefix = amount[unit] == 'k' ? 'K' : amount[unit];
        return amount.substr(0, unit) + " " + prefix + "iB";
    };
    std::string status = bytes(received);
    // For unknown lengths curl can put the received size in the total column,
    // with 100% total but 0% received. Only show a percentage with a known size.
    if (received_pct != "0" || (total != "0" && total != received))
        status += " / " + bytes(total) + " (" + received_pct + "%)";
    else
        status += " received";
    return status + " at " + bytes(speed) + "/s";
}

// One install run; `error` is set by whatever step fails.
class Installer {
public:
    Installer(const Options &o, std::string &e) : opt(o), error(e), root(o.root) {}

    // Check the zip, then each variant asked for (--only), then remove what was fetched.
    bool run_all() {
        if (!opt.windows_layout) {
            error = "this AM2R installer only does the Windows layout so far; on Linux use scripts/install-am2r.sh";
            return false;
        }
        if (!(opt.only.empty() || opt.only == "vanilla" || opt.only == "multiworld")) {
            error = "--only takes vanilla or multiworld";
            return false;
        }
        if (!read_lock((root / "deps.lock").string(), "windows", lock, error)) return false;
        say("verifying the AM2R 1.1 zip");
        std::vector<uint8_t> zip;
        if (!read_file(opt.zip, zip)) return fail("can't read " + opt.zip);
        const std::string sum = sha1_hex(zip.data(), zip.size());
        if (sum != kAm2r11Sha1)
            return fail("not the official AM2R 1.1 zip (SHA-1 " + sum + ", expected " + kAm2r11Sha1 + ")");
        if (opt.only.empty() || opt.only == "vanilla") {
            fs::path cu;
            if (!community_updates(cu)) return false;
            std::string version = "Community Updates";
            {
                std::ifstream f(cu / "profile.xml");
                const std::string xml((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                const size_t v = xml.find(" Version=\"");
                if (v != std::string::npos)
                    version += " " + xml.substr(v + 10, xml.find('"', v + 10) - (v + 10));
            }
            if (!variant("Community Updates", cu / "data", cu / "profile.xml", fs::path(opt.data) / "am2r", version))
                return false;
        }
        if (opt.only.empty() || opt.only == "multiworld") {
            fs::path ms_zip;
            if (!download("multisquared", ms_zip)) return false;
            const fs::path ms = root / "deps" / "build" / "am2r-ms";
            std::error_code ec;
            fs::remove_all(ms, ec);
            if (!extract_zip(ms_zip.string(), ms.string(), "", error)) return false;
            if (!fs::is_regular_file(ms / "profile.xml")) return fail("Multisquared zip has no profile.xml");
            if (!variant("Multisquared", ms, ms / "profile.xml", fs::path(opt.data) / "am2r-multiworld",
                         "Multisquared " + lock["multisquared"].ref))
                return false;
            fs::remove_all(ms, ec);
        }
        // What this run downloaded is only needed to install again: gone, as are the work folders.
        // deps/src (the apworlds) and deps/tools/utmt (quadm-sprites) stay (DECISIONS.md #45).
        std::error_code ec;
        for (const auto &p : fetched_) fs::remove_all(p, ec);
        for (const char *d : {"build", "downloads"}) fs::remove(root / "deps" / d, ec);   // only if empty
        return true;
    }

private:
    const Options &opt;
    std::string &error;
    fs::path root;
    std::map<std::string, LockEntry> lock;
    std::vector<fs::path> fetched_;   // downloaded or unpacked by this run: removed after a good install

    void say(const std::string &s) {
        if (opt.log) opt.log(s);
    }
    bool fail(const std::string &s) {
        error = s;
        return false;
    }

    bool fetch(const std::string &label, const std::string &url, const fs::path &dest) {
        std::string cmd = quote(curl_path()) + " -L --fail --retry 2 --no-silent --no-progress-bar -o " + quote(dest.string()) + " " +
                          quote(url) + " 2>&1";
#if defined(_WIN32)
        cmd = "\"" + cmd + "\"";
        FILE *pipe = _popen(cmd.c_str(), "rb");
#else
        FILE *pipe = popen(cmd.c_str(), "r");
#endif
        if (!pipe) return false;
        std::string line, last_progress;
        auto report = [&] {
            const auto start = line.find_first_not_of(" \t");
            if (start == std::string::npos) return;
            const std::string progress = transfer_progress(line);
            if (!progress.empty()) {
                if (progress == last_progress) return;
                last_progress = progress;
                const auto &notify = opt.progress ? opt.progress : opt.log;
                if (notify) notify(label + ": " + progress);
            } else if (line.compare(start, 7, "% Total") != 0 && line.compare(start, 5, "Dload") != 0) {
                last_progress.clear();
                say(line);   // keep curl's errors and retry notices
            }
        };
        // Curl redraws its progress meter with carriage returns. Waiting for a newline
        // would hide the speed until the download ends.
        for (int ch; (ch = std::fgetc(pipe)) != EOF;) {
            if (ch == '\r' || ch == '\n') {
                report();
                line.clear();
            } else {
                line += static_cast<char>(ch);
            }
        }
        report();
#if defined(_WIN32)
        return _pclose(pipe) == 0;
#else
        return pclose(pipe) == 0;
#endif
    }

    // deps.lock file entry `name` -> deps/downloads/<name>.zip, checked against its SHA-256.
    bool download(const std::string &name, fs::path &out) {
        auto it = lock.find(name);
        if (it == lock.end() || it->second.kind != "file") return fail(name + " missing from deps.lock");
        const LockEntry &e = it->second;
        if (e.pin.size() != 64) return fail(name + " has no SHA-256 pin in deps.lock");
        out = root / "deps" / "downloads" / (name + ".zip");
        if (fs::is_regular_file(out) && sha256_file(out.string()) == e.pin) return true;
        std::error_code ec;
        fs::create_directories(out.parent_path(), ec);
        const fs::path part = out.string() + ".part";
        say("downloading " + name + " " + e.ref);
        if (!fetch(name == "utmt" ? "UndertaleModTool" : "Multisquared", e.url, part))
            return fail("downloading " + name + " failed (" + e.url + ")");
        const std::string got = sha256_file(part.string());
        if (got != e.pin) {
            fs::remove(part, ec);
            return fail(name + " does not match deps.lock (SHA-256 " + got + ", expected " + e.pin + ")");
        }
        fs::rename(part, out, ec);
        if (ec) return fail("can't move " + part.string() + ": " + ec.message());
        fetched_.push_back(out);
        return true;
    }

    // The UndertaleModTool CLI, unpacked once into deps/tools/utmt (where quadm-sprites looks).
    bool utmt(fs::path &cli) {
        const fs::path dir = root / "deps" / "tools" / "utmt";
        cli = dir / "UndertaleModCli.exe";
        if (fs::is_regular_file(cli)) return true;
        fs::path zip;
        if (!download("utmt", zip)) return false;
        std::error_code ec;
        fs::remove_all(dir, ec);
        if (!extract_zip(zip.string(), dir.string(), "", error)) return false;
        if (fs::is_regular_file(cli)) return true;
        for (const auto &f : fs::recursive_directory_iterator(dir))   // some releases nest a folder
            if (f.path().filename() == "UndertaleModCli.exe") {
                cli = f.path();
                return true;
            }
        return fail("the UndertaleModTool zip has no UndertaleModCli.exe");
    }

    // Community Updates' patch data: every file in data/am2r/am2r-cu.sha256, matching it. From a
    // checkout setup made (deps/src/am2r-cu), else from the repository's archive at the pinned commit.
    bool community_updates(fs::path &dir) {
        std::vector<std::pair<std::string, std::string>> files;
        if (!read_manifest((root / "data" / "am2r" / "am2r-cu.sha256").string(), files, error)) return false;
        auto complete = [&](const fs::path &d) {
            for (const auto &[sha, path] : files)
                if (sha256_file((d / path).string()) != sha) return false;
            return true;
        };
        dir = root / "deps" / "src" / "am2r-cu";
        if (fs::is_directory(dir) && complete(dir)) return true;
        dir = root / "deps" / "am2r-cu";
        if (fs::is_directory(dir) && complete(dir)) return true;

        auto it = lock.find("am2r-cu");
        if (it == lock.end() || it->second.pin.size() != 40) return fail("am2r-cu has no commit pin in deps.lock");
        std::string repo = it->second.url;
        if (repo.size() > 4 && repo.compare(repo.size() - 4, 4, ".git") == 0) repo.resize(repo.size() - 4);
        const std::string name = repo.substr(repo.rfind('/') + 1);
        const fs::path zip = root / "deps" / "downloads" / "am2r-cu.zip";
        std::error_code ec;
        fs::create_directories(zip.parent_path(), ec);
        say("downloading Community Updates' patch data (" + name + " @ " + it->second.pin.substr(0, 12) + ")");
        if (!fetch("Community Updates", repo + "/archive/" + it->second.pin + ".zip", zip))
            return fail("downloading Community Updates' patch data failed");
        const fs::path tmp = root / "deps" / "build" / "am2r-cu";
        fs::remove_all(tmp, ec);
        if (!extract_zip(zip.string(), tmp.string(), name + "-" + it->second.pin + "/", error)) return false;
        for (const auto &[sha, path] : files)
            if (sha256_file((tmp / path).string()) != sha)
                return fail("Community Updates' " + path + " does not match data/am2r/am2r-cu.sha256");
        fs::remove_all(dir, ec);
        fs::create_directories(dir.parent_path(), ec);
        fs::rename(tmp, dir, ec);
        if (ec) return fail("can't move Community Updates' patch data: " + ec.message());
        fs::remove(zip, ec);
        fetched_.push_back(dir);
        return true;
    }

    // Apply an xdelta patch to a file in place.
    bool xpatch(const fs::path &file, const fs::path &patch) {
        std::vector<uint8_t> src, delta;
        if (!read_file(file, src)) return fail("can't read " + file.string());
        if (!read_file(patch, delta)) return fail("the patch data has no " + patch.filename().string());
        uint8_t *out = nullptr;
        size_t n = 0;
        char msg[256];
        if (quadm_xdelta_apply(src.data(), src.size(), delta.data(), delta.size(), &out, &n, msg, sizeof msg) != 0)
            return fail("patching " + file.filename().string() + ": " + msg);
        const bool ok = write_file(file, out, n);
        std::free(out);
        return ok || fail("can't write " + file.string());
    }

    // One variant into `dest`: skipped if its .quadm-installed stamp already matches
    // (unless forced); otherwise built in dest.new (AM2R 1.1, the variant's xdelta patches,
    // its extra files and profile, QuadM's patch) and moved over dest only once complete.
    bool variant(const std::string &label, const fs::path &patches, const fs::path &profile, const fs::path &dest,
                 const std::string &version) {
        const fs::path csx = root / "patches" / "am2r" / "quadm.csx";
        const std::string want = stamp(version, csx.string(), lock["utmt"].ref);
        std::error_code ec;
        {
            std::ifstream f(dest / ".quadm-installed");
            std::string have;
            std::getline(f, have);
            if (!have.empty() && have.back() == '\r') have.pop_back();
            if (fs::is_regular_file(dest / "AM2R.exe") && !opt.force) {
                if (have == want) {
                    say(label + " already installed (" + want + ")");
                    return true;
                }
                if (!have.empty()) say(label + ": installed with another QuadM patch (" + have + "); reinstalling");
            }
        }
        const fs::path work = dest.string() + ".new";
        fs::remove_all(work, ec);
        say(label + ": extracting AM2R 1.1");
        if (!extract_zip(opt.zip, work.string(), "", error)) return false;
        if (!fs::is_regular_file(work / "AM2R.exe") || !fs::is_regular_file(work / "data.win"))
            return fail("the AM2R 1.1 zip lacks AM2R.exe or data.win");
        say(label + ": applying its patches");
        if (!xpatch(work / "AM2R.exe", patches / "AM2R.xdelta")) return false;
        if (!xpatch(work / "data.win", patches / "data.xdelta")) return false;
        if (fs::is_directory(patches / "files_to_copy")) {
            fs::copy(patches / "files_to_copy", work,
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            if (ec) return fail("copying " + label + "'s files: " + ec.message());
        }
        fs::copy_file(profile, work / "profile.xml", fs::copy_options::overwrite_existing, ec);
        if (ec) return fail("copying " + label + "'s profile.xml: " + ec.message());

        fs::path cli;
        if (!utmt(cli)) return false;
        say(label + ": applying QuadM's patch");
#if defined(_WIN32)
        _putenv_s("DOTNET_SYSTEM_GLOBALIZATION_INVARIANT", "1");
        const char *null_dev = "NUL";
#else
        setenv("DOTNET_SYSTEM_GLOBALIZATION_INVARIANT", "1", 1);
        const char *null_dev = "/dev/null";
#endif
        const fs::path data = work / "data.win", out = work / "data.win.quadm";
        if (!run(quote(cli.string()) + " load " + quote(data.string()) + " -s " + quote(csx.string()) + " -o " +
                 quote(out.string()) + " -f < " + null_dev) ||
            !fs::is_regular_file(out) || fs::file_size(out) == 0)
            return fail("QuadM's AM2R patch (UndertaleModTool) failed for " + label);
        fs::rename(out, data, ec);
        if (ec) return fail("can't replace data.win: " + ec.message());

        std::ofstream(work / ".quadm-installed") << want << '\n';
        fs::remove_all(dest, ec);
        fs::rename(work, dest, ec);
        if (ec) return fail("can't move the install into " + dest.string() + ": " + ec.message());
        say("installed " + version + " into " + dest.string());
        return true;
    }
};

}  // namespace

// (am2r_install.h) deps.lock: tab-separated name, kind, platform, ref, url, pin; only
// lines for `platform` or "all".
bool read_lock(const std::string &path, const std::string &platform, std::map<std::string, LockEntry> &out,
               std::string &error) {
    std::ifstream f(path);
    if (!f) {
        error = "can't read " + path;
        return false;
    }
    for (std::string line; std::getline(f, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> v;
        std::stringstream ss(line);
        for (std::string field; std::getline(ss, field, '\t');) v.push_back(field);
        if (v.size() < 6 || (v[2] != "all" && v[2] != platform)) continue;
        out[v[0]] = {v[1], v[2], v[3], v[4], v[5]};
    }
    return true;
}

// (am2r_install.h) A sha256sum listing: 64 hex digits, then "  " or " *", then a path.
bool read_manifest(const std::string &path, std::vector<std::pair<std::string, std::string>> &out,
                   std::string &error) {
    std::ifstream f(path);
    if (!f) {
        error = "can't read " + path;
        return false;
    }
    for (std::string line; std::getline(f, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t sp = line.find(' ');
        if (sp != 64) {
            error = path + ": bad line: " + line;
            return false;
        }
        size_t p = sp;
        while (p < line.size() && (line[p] == ' ' || line[p] == '*')) ++p;   // "  " or " *" (binary)
        out.emplace_back(line.substr(0, 64), line.substr(p));
    }
    if (out.empty()) {
        error = path + " lists no files";
        return false;
    }
    return true;
}

// (am2r_install.h) Entries under `prefix`, with it removed, into `dest`; a path that would
// leave `dest` fails the whole extract.
bool extract_zip(const std::string &zip, const std::string &dest, const std::string &prefix, std::string &error) {
    mz_zip_archive z{};
    if (!mz_zip_reader_init_file(&z, zip.c_str(), 0)) {
        error = "can't open " + zip + " as a zip";
        return false;
    }
    bool ok = true;
    const mz_uint n = mz_zip_reader_get_num_files(&z);
    for (mz_uint i = 0; i < n && ok; ++i) {
        char name[1024];
        mz_zip_reader_get_filename(&z, i, name, sizeof name);
        std::string rel = name;
        if (rel.compare(0, prefix.size(), prefix) != 0) continue;
        rel = rel.substr(prefix.size());
        if (rel.empty()) continue;
        const fs::path p = fs::path(rel).lexically_normal();
        if (p.is_absolute() || p.has_root_name() || (!p.empty() && *p.begin() == "..")) {
            error = zip + ": refusing " + name;
            ok = false;
            break;
        }
        const fs::path out = fs::path(dest) / p;
        std::error_code ec;
        if (mz_zip_reader_is_file_a_directory(&z, i)) {
            fs::create_directories(out, ec);
            continue;
        }
        fs::create_directories(out.parent_path(), ec);
        if (!mz_zip_reader_extract_to_file(&z, i, out.string().c_str(), 0)) {
            error = zip + ": can't extract " + name;
            ok = false;
        }
    }
    mz_zip_reader_end(&z);
    return ok;
}

// (am2r_install.h) What .quadm-installed records: the variant's version, a hash of QuadM's
// patch script and the UndertaleModTool version, so any change to them reinstalls.
std::string stamp(const std::string &version, const std::string &quadm_csx, const std::string &utmt_ref) {
    std::vector<uint8_t> csx;
    read_file(quadm_csx, csx);
    return version + " + QuadM patch " + sha1_hex(csx.data(), csx.size()).substr(0, 12) + " (UTMT " + utmt_ref + ")";
}

bool install(const Options &opt, std::string &error) {
    Installer in(opt, error);
    return in.run_all();
}

}  // namespace quadm::am2r_install
