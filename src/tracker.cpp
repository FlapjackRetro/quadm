// SPDX-License-Identifier: GPL-3.0-or-later
// The PopTracker pack and its variables (tracker.h, DECISIONS.md #59).
#include "tracker.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#ifdef QUADM_HAVE_MINIZ
#include "miniz.h"
#endif

namespace fs = std::filesystem;

namespace quadm::tracker {

namespace {

const char *const kTags[] = {"m1", "m2", "m3", "m4"};

// Lower case, letters and digits kept, every other run of characters one '_'.
std::string slug(const std::string &s) {
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c)) out += char(std::tolower(c));
        else if (!out.empty() && out.back() != '_') out += '_';
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out;
}

bool read_text(const fs::path &p, std::string &out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

bool write_text(const fs::path &p, const std::string &text, std::string &error) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f.write(text.data(), std::streamsize(text.size()))) {
        error = "cannot write " + p.string();
        return false;
    }
    return true;
}

Json rows_json(const std::vector<std::vector<std::string>> &rows) {
    Json out = Json::array();
    for (const auto &r : rows) {
        if (r.empty()) continue;
        Json row = Json::array();
        for (const auto &c : r) row.push_back(c);
        out.push_back(row);
    }
    return out;
}

// A titled grid of item codes.
Json group_json(const std::string &header, const std::vector<std::vector<std::string>> &rows) {
    Json grid = Json::object();
    grid.set("type", "itemgrid");
    grid.set("item_margin", "2,2");
    grid.set("rows", rows_json(rows));
    Json g = Json::object();
    g.set("type", "group");
    g.set("header", header);
    g.set("content", grid);
    return g;
}

Json root_json(Json content) {
    Json root = Json::object();
    root.set("type", "container");
    root.set("content", std::move(content));
    Json doc = Json::object();
    doc.set("tracker_default", root);
    return doc;
}

// The non-empty subsets of the four games, each in tag order.
std::vector<std::vector<std::string>> game_sets() {
    std::vector<std::vector<std::string>> out;
    for (int mask = 1; mask < 16; ++mask) {
        std::vector<std::string> s;
        for (int i = 0; i < 4; ++i)
            if (mask & (1 << i)) s.push_back(kTags[i]);
        out.push_back(s);
    }
    return out;
}

// Frame 0 of a bank sprite, doubled to 32x32 (PopTracker's default item size) pixel for pixel.
bool write_picture(const sprites::Bank &bank, const std::string &tag, const std::string &item, const fs::path &path) {
    if (!bank.has(tag, item)) return false;
    sprites::Sprite s;
    std::string err;
    if (!bank.get(tag, item, s, err) || s.frames < 1) return false;
    std::vector<uint32_t> px(32 * 32);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) px[size_t(y) * 32 + size_t(x)] = s.at(0, x / 2, y / 2);
    return sprites::save_png_rgba(path.string(), 32, 32, px, err);
}

const char kMarker[] = "quadm-pack.txt";

#ifdef QUADM_HAVE_MINIZ
// Whether the zip at `path` is one of QuadM's packs (holds the marker file).
bool our_zip(const fs::path &path) {
    std::string bytes;
    if (!read_text(path, bytes)) return false;
    mz_zip_archive z{};
    if (!mz_zip_reader_init_mem(&z, bytes.data(), bytes.size(), 0)) return false;
    const bool ours = mz_zip_reader_locate_file(&z, kMarker, nullptr, 0) >= 0;
    mz_zip_reader_end(&z);
    return ours;
}

// Every file under `dir` into a zip at `path`, named by their paths inside `dir` ('/' between
// folders). Built in memory and written through a .tmp file: miniz's own file calls take narrow
// paths, which Windows reads in the ANSI code page.
bool zip_dir(const fs::path &dir, const fs::path &path, std::string &error) {
    mz_zip_archive z{};
    if (!mz_zip_writer_init_heap(&z, 0, 64 * 1024)) {
        error = "zip: cannot start";
        return false;
    }
    std::vector<fs::path> files;
    for (const auto &e : fs::recursive_directory_iterator(dir))
        if (e.is_regular_file()) files.push_back(e.path());
    std::sort(files.begin(), files.end());   // the same pack gives the same zip
    bool ok = true;
    for (const auto &f : files) {
        std::string bytes;
        const std::string name = fs::relative(f, dir).generic_string();
        if (!read_text(f, bytes) ||
            !mz_zip_writer_add_mem(&z, name.c_str(), bytes.data(), bytes.size(), MZ_DEFAULT_COMPRESSION)) {
            error = "zip: cannot add " + f.string();
            ok = false;
            break;
        }
    }
    void *buf = nullptr;
    size_t size = 0;
    if (ok && !mz_zip_writer_finalize_heap_archive(&z, &buf, &size)) {
        error = "zip: cannot finish";
        ok = false;
    }
    if (ok) {
        const fs::path tmp = path.string() + ".tmp";
        ok = write_text(tmp, std::string(static_cast<const char *>(buf), size), error);
        std::error_code ec;
        if (ok) fs::rename(tmp, path, ec);
        if (ok && ec) {   // on Windows, the old zip still open (PopTracker loaded it from here)
            error = "cannot replace " + path.string() + ": " + ec.message();
            fs::remove(tmp, ec);
            ok = false;
        }
    }
    mz_zip_writer_end(&z);
    return ok;
}
#endif

}  // namespace

// (tracker.h)
bool Items::can_zip() {
#ifdef QUADM_HAVE_MINIZ
    return true;
#else
    return false;
#endif
}

// (tracker.h)
std::string item_code(const std::string &tag, const std::string &item) { return tag + "_" + slug(item); }
std::string shared_code(const std::string &group) { return "shared_" + slug(group); }

// (tracker.h) Every item named in items.json must be a game's item or a shared-majors group, so a
// typo fails here rather than showing an empty square.
bool Items::load(const std::string &tracker_dir, const std::string &logic_dir, std::string &error) {
    Json doc, table;
    try {
        std::string text;
        if (!read_text(fs::path(tracker_dir) / "items.json", text)) {
            error = "cannot read " + (fs::path(tracker_dir) / "items.json").string();
            return false;
        }
        doc = Json::parse(text);
        if (!read_text(fs::path(logic_dir) / "shared_majors.json", text)) {
            error = "cannot read " + (fs::path(logic_dir) / "shared_majors.json").string();
            return false;
        }
        table = Json::parse(text);
    } catch (const std::exception &e) {
        error = std::string("tracker items: ") + e.what();
        return false;
    }
    games_.clear();
    shared_rows_.clear();
    groups_.clear();
    image_order_.clear();
    all_.clear();
    for (const auto &[name, members] : table["groups"].members()) groups_.push_back({name, members});
    for (const Json &t : doc["image_order"].items()) image_order_.push_back(t.as_string());
    for (const char *tag : kTags) {
        const Json &g = doc["games"][tag];
        if (!g.is_object()) {
            error = std::string("tracker items: no ") + tag;
            return false;
        }
        Game game;
        game.tag = tag;
        for (const Json &r : g["rows"].items()) {
            std::vector<std::string> row;
            for (const Json &i : r.items()) row.push_back(i.as_string());
            game.rows.push_back(row);
        }
        for (const Json &c : g["counts"].items()) game.counts.push_back(c.as_string());
        for (const auto &row : game.rows)
            for (const auto &name : row) {
                const bool counts = std::find(game.counts.begin(), game.counts.end(), name) != game.counts.end();
                all_.push_back({tag, name, item_code(tag, name), counts});
            }
        games_.push_back(std::move(game));
    }
    for (const Json &r : doc["shared_rows"].items()) {
        std::vector<std::string> row;
        for (const Json &i : r.items()) {
            if (!group(i.as_string())) {
                error = "tracker items: " + i.as_string() + " is not a shared-majors group";
                return false;
            }
            row.push_back(i.as_string());
            all_.push_back({"shared", i.as_string(), shared_code(i.as_string()), false});
        }
        shared_rows_.push_back(row);
    }
    return true;
}

const Items::Game *Items::game(const std::string &tag) const {
    for (const auto &g : games_)
        if (g.tag == tag) return &g;
    return nullptr;
}

const Json *Items::group(const std::string &name) const {
    for (const auto &[n, members] : groups_)
        if (n == name) return &members;
    return nullptr;
}

bool Items::in_group(const std::string &tag, const std::string &item) const {
    for (const auto &[n, members] : groups_)
        if (members[tag].is_string() && members[tag].as_string() == item) return true;
    return false;
}

// (tracker.h)
std::string Items::layout_name(bool shared, const std::vector<std::string> &games) {
    if (games.empty()) return "none";
    std::string n = shared ? "shared_" : "per_game_";
    for (const auto &t : games) n += t;
    return n;
}

// (tracker.h) Per game: each game's rows. Shared majors: the groups any of these games has a
// member of, then per game the rows without those members.
Json Items::layout(bool shared, const std::vector<std::string> &games) const {
    if (games.empty()) {
        Json text = Json::object();
        text.set("type", "text");
        text.set("text", "Start a randomized seed in QuadM");
        return root_json(text);
    }
    Json list = Json::array();
    if (shared) {
        std::vector<std::vector<std::string>> rows;
        for (const auto &r : shared_rows_) {
            std::vector<std::string> row;
            for (const auto &name : r) {
                const Json *m = group(name);
                bool any = false;
                for (const auto &t : games) any = any || (*m)[t].is_string();
                if (any) row.push_back(shared_code(name));
            }
            rows.push_back(row);
        }
        list.push_back(group_json("Shared majors", rows));
    }
    for (const auto &t : games) {
        const Game *g = game(t);
        std::vector<std::vector<std::string>> rows;
        if (!shared) {
            for (const auto &r : g->rows) {
                std::vector<std::string> row;
                for (const auto &name : r) row.push_back(item_code(t, name));
                rows.push_back(row);
            }
        } else {   // what's left, run together five to a row, then what counts on a row of its own
            std::vector<std::string> left, counted;
            for (const auto &r : g->rows)
                for (const auto &name : r) {
                    if (in_group(t, name)) continue;
                    const bool counts = std::find(g->counts.begin(), g->counts.end(), name) != g->counts.end();
                    (counts ? counted : left).push_back(item_code(t, name));
                }
            for (size_t i = 0; i < left.size(); i += 5)
                rows.push_back(std::vector<std::string>(left.begin() + long(i), left.begin() + long(std::min(left.size(), i + 5))));
            rows.push_back(counted);
        }
        list.push_back(group_json(delivery::game_title(t), rows));
    }
    auto array = [](const char *orientation, Json content) {
        Json a = Json::object();
        a.set("type", "array");
        a.set("orientation", orientation);
        a.set("content", std::move(content));
        return a;
    };
    // Columns (the user, 2026-11-21): shared majors first when there are any, then Zero Mission and
    // Super Metroid, then AM2R and Fusion; a column with none of the seed's games is left out
    Json columns = Json::array(), middle = Json::array(), right = Json::array();
    const size_t first = shared ? 1 : 0;
    if (shared) {
        Json left = Json::array();
        left.push_back(list[0]);
        columns.push_back(array("vertical", left));
    }
    for (size_t i = 0; i < games.size(); ++i)
        (games[i] == "m1" || games[i] == "m3" ? middle : right).push_back(list[i + first]);
    if (middle.size()) columns.push_back(array("vertical", middle));
    if (right.size()) columns.push_back(array("vertical", right));
    Json row = array("horizontal", columns);
    row.set("v_alignment", "top");
    return root_json(row);
}

// (tracker.h) The games a seed randomizes (the only ones with placements to count).
std::vector<std::pair<std::string, Json>> Items::variables(const Json *seed, const delivery::Ledger *ledger) const {
    std::vector<std::string> played;
    if (seed && ledger)
        for (const char *t : kTags)
            if ((*seed)["games"][t]["randomized"].is_bool() && (*seed)["games"][t]["randomized"].as_bool() &&
                (*seed)["games"][t]["placements"].is_object())
                played.push_back(t);
    const bool shared = seed && (*seed)["mode"].as_string() == "shared_majors";

    std::map<std::string, int> have;   // code -> count
    for (const auto &t : played)
        for (const delivery::Owed &o : delivery::owed(*seed, *ledger, t)) ++have[item_code(t, o.item)];

    std::vector<std::pair<std::string, Json>> out;
    out.push_back({"layout", layout_name(shared, played)});
    for (const Item &i : all_) {
        int n = 0;
        if (i.tag == "shared") {
            if (shared)
                for (const auto &t : played) {
                    const Json &m = (*group(i.name))[t];
                    if (m.is_string() && have.count(item_code(t, m.as_string()))) n = 1;
                }
        } else {
            auto it = have.find(i.code);
            if (it != have.end()) n = i.counts ? it->second : 1;
        }
        out.push_back({i.code, Json(n)});
    }
    return out;
}

// (tracker.h) Built in `path`.new, then zipped to `path` or moved over it once complete. What's
// at `path` is only replaced when it holds QuadM's marker file, so a wrong path can't delete
// anything else.
bool Items::write_pack(const std::string &tracker_dir, const sprites::Bank &bank, const std::string &path,
                       const std::string &version, std::string &error) const {
    const fs::path out(path), tmp(path + ".new"), src(tracker_dir);
    const bool zip = out.extension() == ".zip";
    std::error_code ec;
#ifdef QUADM_HAVE_MINIZ
    const bool ours = zip ? (fs::is_regular_file(out) && our_zip(out)) : fs::is_regular_file(out / kMarker);
#else
    if (zip) {
        error = "this build can't write zips (no miniz: run scripts/setup)";
        return false;
    }
    const bool ours = fs::is_regular_file(out / kMarker);
#endif
    if (fs::exists(out) && !ours) {
        error = out.string() + " exists and isn't QuadM's pack";
        return false;
    }
    fs::remove_all(tmp, ec);

    for (const char *f : {"scripts/init.lua", "scripts/autotracking.lua"}) {
        std::string text;
        if (!read_text(src / f, text)) {
            error = "cannot read " + (src / f).string();
            return false;
        }
        if (!write_text(tmp / f, text, error)) return false;
    }

    Json variant = Json::object();
    variant.set("display_name", "QuadM");
    Json flags = Json::array();
    flags.push_back("uat");
    variant.set("flags", flags);
    Json variants = Json::object();
    variants.set("standard", variant);
    Json manifest = Json::object();
    manifest.set("name", "QuadM");
    manifest.set("game_name", "QuadM");
    manifest.set("package_uid", "quadm");
    manifest.set("package_version", version);
    manifest.set("platform", "pc");
    manifest.set("author", "QuadM (generated by the hub)");
    manifest.set("variants", variants);
    if (!write_text(tmp / "manifest.json", manifest.dump(2) + "\n", error)) return false;

    // items, with their pictures
    Json items = Json::array();
    for (const Item &i : all_) {
        std::string tag = i.tag, member = i.name;
        if (i.tag == "shared") {   // the group's picture: its member from the first game listed
            const Json *m = group(i.name);
            tag.clear();
            for (const auto &t : image_order_)
                if ((*m)[t].is_string() && bank.has(t, (*m)[t].as_string())) {
                    tag = t;
                    member = (*m)[t].as_string();
                    break;
                }
        }
        Json it = Json::object();
        it.set("name", i.tag == "shared" ? i.name + " (shared)" : i.name + " (" + delivery::game_title(i.tag) + ")");
        it.set("type", i.counts ? "consumable" : "toggle");
        const std::string img = "images/" + i.code + ".png";
        if (!tag.empty() && write_picture(bank, tag, member, tmp / img)) it.set("img", img);
        it.set("codes", i.code);
        if (i.counts) it.set("min_quantity", 0);
        items.push_back(it);
    }
    if (!write_text(tmp / "items" / "items.json", items.dump(2) + "\n", error)) return false;

    // every layout the hub can ask for, and the list the scripts check its choice against
    std::string codes = "-- Written by QuadM; regenerated whenever the hub's pack changes.\nQUADM_VARIABLES = {\"layout\"";
    for (const Item &i : all_) codes += ", \"" + i.code + "\"";
    codes += "}\nQUADM_LAYOUTS = {[\"none\"] = true";
    if (!write_text(tmp / "layouts" / "none.json", layout(false, {}).dump(2) + "\n", error)) return false;
    for (const auto &set : game_sets())
        for (bool shared : {false, true}) {
            const std::string name = layout_name(shared, set);
            if (!write_text(tmp / "layouts" / (name + ".json"), layout(shared, set).dump(2) + "\n", error)) return false;
            codes += ", [\"" + name + "\"] = true";
        }
    codes += "}\n";
    if (!write_text(tmp / "scripts" / "codes.lua", codes, error)) return false;
    if (!write_text(tmp / kMarker,
                    "QuadM's PopTracker pack, version " + version +
                        ". Written by the hub from data/tracker and the sprite bank; edits here are replaced.\n",
                    error))
        return false;

#ifdef QUADM_HAVE_MINIZ
    if (zip) {
        const bool done = zip_dir(tmp, out, error);
        fs::remove_all(tmp, ec);
        return done;
    }
#endif
    fs::remove_all(out, ec);
    if (ec) {   // on Windows, a file of the old pack still open somewhere
        error = "cannot replace " + out.string() + ": " + ec.message();
        fs::remove_all(tmp, ec);
        return false;
    }
    fs::rename(tmp, out, ec);
    if (ec) {
        error = "cannot move the pack into " + out.string() + ": " + ec.message();
        return false;
    }
    return true;
}

}  // namespace quadm::tracker
