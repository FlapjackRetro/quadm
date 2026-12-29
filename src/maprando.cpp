// SPDX-License-Identifier: GPL-3.0-or-later
#include "maprando.h"
#include "sm_patch.h"
#include "terminal.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <spawn.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <cerrno>
extern char **environ;
#endif

namespace quadm::maprando {
namespace fs = std::filesystem;
namespace {
// Each invocation owns its exchange directory, including when two slots generate concurrently.
struct Work {
    fs::path path;
    Work() {
        std::random_device rnd;
        do { path = fs::temp_directory_path() / ("quadm-maprando-" + std::to_string(rnd()) + "-" + std::to_string(rnd())); }
        while (!fs::create_directory(path));
    }
    ~Work() { std::error_code ec; fs::remove_all(path, ec); }
};

bool run(const randomize::Dirs &dirs, const Work &work, const char *mode, const std::string &seed,
         const std::string &skill, const std::string &progression, std::string &error) {
    const fs::path root = fs::canonical(dirs.logic).parent_path().parent_path();
    // The release is self-contained. A development build uses the sibling checkout.
    const bool packaged = fs::is_directory(root / "MapRandomizer");
    const fs::path runtime = (packaged ? root : root.parent_path()) / "MapRandomizer" / "rust";
    fs::path exe = (packaged ? root : root / "build") / "quadm-maprando";
#ifdef _WIN32
    exe += ".exe";
#endif
    if (!fs::is_regular_file(exe) || !fs::is_directory(runtime)) {
        error = packaged ? "Incomplete MapRandomizer installation. Extract the full QuadM release."
                         : "Missing MapRandomizer backend. Run scripts/build-maprando.ps1.";
        return false;
    }
    std::vector<fs::path> args = {exe, runtime, work.path,
        root / "data" / "patch" / "maprando-locations.json", mode, seed, skill, progression};
    const fs::path logfile = work.path / "backend.log";
#ifdef _WIN32
    std::wstring cmd;
    for (const auto &p : args) cmd += (cmd.empty() ? L"\"" : L" \"") + p.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE output = CreateFileW(logfile.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &attrs, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) { error = "Cannot create MapRandomizer log"; return false; }
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = startup.hStdError = output;
    PROCESS_INFORMATION child{};
    bool ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child);
    CloseHandle(output);
    if (ok) {
        DWORD code;
        ok = WaitForSingleObject(child.hProcess, INFINITE) == WAIT_OBJECT_0 && GetExitCodeProcess(child.hProcess, &code) && code == 0;
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    }
#else
    std::vector<char *> argv;
    for (const auto &p : args) argv.push_back(const_cast<char *>(p.c_str()));
    argv.push_back(nullptr);
    pid_t pid;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions)) { error = "Cannot prepare MapRandomizer process"; return false; }
    bool ok = posix_spawn_file_actions_addopen(&actions, 1, logfile.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600) == 0 &&
              posix_spawn_file_actions_adddup2(&actions, 1, 2) == 0 &&
              posix_spawn(&pid, exe.c_str(), &actions, nullptr, argv.data(), environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    if (ok) {
        int status;
        pid_t waited;
        do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
        ok = waited == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
#endif
    if (!ok || terminal::verbose) {
        std::ifstream log(logfile);
        std::string line, last;
        while (std::getline(log, line)) {
            if (!line.empty()) last = line;
            std::fprintf(stderr, "%s\n", line.c_str());
        }
        if (!ok) error = "MapRandomizer " + std::string(mode) + " failed" + (last.empty() ? "." : ": " + last);
    }
    return ok;
}
}

bool generate(const randomize::Dirs &dirs, const std::string &seed, const std::string &skill,
              const std::string &progression, const randomize::LogicChoice::MapOptions &options,
              Json &result, std::string &error) try {
    Work work;
    Json choices = Json::object();
    choices.set("layout", options.layout);
    choices.set("source", options.source);
    choices.set("pool_dir", fs::absolute(dirs.map_pools).string());
    choices.set("quality", options.quality);
    choices.set("objectives", options.objectives);
    choices.set("doors", options.doors);
    choices.set("start", options.start);
    choices.set("animals", options.animals);
    if (!write_json_file((work.path / "options.json").string(), choices, error)) return false;
    return run(dirs, work, "generate", seed, skill, progression, error) && read_json_file((work.path / "result.json").string(), result, error);
} catch (const std::exception &e) { error = e.what(); return false; }

bool patch(const randomize::Dirs &dirs, const Json &seed, const std::vector<uint8_t> &input,
           std::vector<uint8_t> &output, std::string &error) try {
    Work work;
    std::ofstream f(work.path / "input.sfc", std::ios::binary);
    f.write(reinterpret_cast<const char *>(input.data()), input.size());
    f.close();
    if (!f) { error = "Cannot stage the Super Metroid ROM"; return false; }
    Json request = seed["games"]["m3"];
    if (seed["mode"].as_string() != "single_world_pool") {
        Json credits = Json::object();
        for (size_t i = 0; i < seed["spheres"].size(); ++i) {
            for (const Json &entry : seed["spheres"][i].items()) {
                const std::string &ref = entry.as_string();
                const size_t colon = ref.find(':');
                if (colon == std::string::npos) continue;
                const std::string tag = ref.substr(0, colon), loc = ref.substr(colon + 1);
                const auto &p = seed["games"][tag]["placements"][loc];
                const auto &name = p["game"].as_string() == "m3" ? p["item"] : seed["shared_majors"][p["shared"].as_string()]["m3"];
                if (!name.is_string() || credits.contains(name.as_string())) continue;
                Json row = Json::object();
                if (tag == "m3") {
                    row.set("area", request["maprando"]["logic"]["locations"][loc]["region"]);
                    row.set("step", int(i + 1));
                } else {
                    // The ROM's stats page accepts native area codes only. Its credits
                    // can display any alphabetic label, including for off-world items.
                    row.set("area", tag == "m1" ? "Zero Mission" : tag == "m4" ? "Fusion" : "SR Three Eight Eight");
                }
                credits.set(name.as_string(), row);
            }
        }
        request.set("credits", credits);
    }
    if (!write_json_file((work.path / "game.json").string(), request, error) || !run(dirs, work, "patch", "0", "saved", "saved", error)) return false;
    std::ifstream rom(work.path / "output.sfc", std::ios::binary);
    std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(rom), {});
    if (bytes.size() != 0x400000 || rom.bad()) { error = "Incomplete MapRandomizer ROM"; return false; }
    Json tilesets;
    if (!read_json_file((work.path / "tilesets.json").string(), tilesets, error)) return false;
    if (tilesets.size()) sm::write_maprando_sprites(bytes, request, tilesets, dirs.sprites.empty() ? "userdata/sprites" : dirs.sprites);
    output.swap(bytes);
    return true;
} catch (const std::exception &e) { error = e.what(); return false; }
}
