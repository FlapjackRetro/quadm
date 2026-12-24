// SPDX-License-Identifier: GPL-3.0-or-later
// Running AM2R as a child program (process.h): start it tied to the hub's lifetime, park it
// (hide its windows, mute it, suspend it) while another game plays, and bring it back.
// Windows uses a kill-on-close job, NtSuspendProcess and the audio session API; Linux uses
// fork/exec, SIGSTOP/SIGCONT, pactl and X11.
#include "process.h"
#include "terminal.h"

#include <chrono>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// After windows.h: the audio session interfaces for muting a parked program.
#include <audioclient.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>

#include <vector>
#else
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <set>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#if __has_include(<X11/Xlib.h>)
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#define QUADM_HAVE_X11 1
#endif
#endif

namespace quadm {

ChildProcess::~ChildProcess() {
    if (running()) terminate();
    release();
}

#if defined(_WIN32)

static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static std::wstring widen(const std::string &s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), w.data(), n);
    return w;
}

// (process.h) Start `exe` with `args` in a kill-on-close job; false with `error` when it
// can't run.
bool ChildProcess::start(const std::string &exe, const std::vector<std::string> &args,
                         const std::string &working_dir, std::string &error) {
    if (running()) terminate();
    release();
    std::wstring cmd = L"\"" + widen(exe) + L"\"";
    for (const auto &a : args) cmd += L" \"" + widen(a) + L"\"";   // QuadM's args have no quotes
    std::vector<wchar_t> cmdline(cmd.begin(), cmd.end());
    cmdline.push_back(L'\0');
    const std::wstring dir = widen(working_dir);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    // The child inherits this variable: Windows' HighDpiAware compatibility layer (the same as
    // "Override high DPI scaling: Application" in a program's properties). AM2R isn't DPI-aware,
    // so on a scaled display Windows would stretch its window by the display scale and blur it;
    // with this it draws at the exact pixel size QuadM asks for (DECISIONS.md #46).
    wchar_t old_layer[512] = {};
    const DWORD had_layer = GetEnvironmentVariableW(L"__COMPAT_LAYER", old_layer, 512);
    std::wstring layer = L"HighDpiAware";
    if (had_layer > 0 && had_layer < 512) layer = std::wstring(old_layer) + L" " + layer;
    SetEnvironmentVariableW(L"__COMPAT_LAYER", layer.c_str());
    // Suspended until it is in the job, so it can't start a child of its own outside it first.
    const BOOL created = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr,
                                        dir.empty() ? nullptr : dir.c_str(), &si, &pi);
    const DWORD create_error = GetLastError();
    SetEnvironmentVariableW(L"__COMPAT_LAYER", had_layer > 0 && had_layer < 512 ? old_layer : nullptr);
    if (!created) {
        error = "cannot start " + exe + " (error " + std::to_string(create_error) + ")";
        return false;
    }
    // Kill-on-close job: the hub holds the only handle, so if the hub dies, Windows ends the game.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li) ||
            !AssignProcessToJobObject(job, pi.hProcess)) {
            CloseHandle(job);   // not fatal: the game just won't follow the hub if it crashes
            job = nullptr;
        }
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    job_ = job;
    return true;
}

// (process.h) Still running (a suspended program counts); reaps it once it has exited.
bool ChildProcess::running() {
    if (!process_) return false;
    if (WaitForSingleObject(static_cast<HANDLE>(process_), 0) == WAIT_TIMEOUT) return true;
    release();
    return false;
}

namespace {
BOOL CALLBACK close_windows_of(HWND h, LPARAM lp) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == DWORD(lp)) PostMessageW(h, WM_CLOSE, 0, 0);
    return TRUE;
}
}  // namespace

// (process.h) Undo parking, ask its windows to close, and end it after grace_ms if it
// hasn't.
void ChildProcess::terminate(int grace_ms) {
    if (!process_) return;
    HANDLE h = static_cast<HANDLE>(process_);
    // A parked game can't handle WM_CLOSE, and the mixer would remember its mute: undo both.
    if (suspended_) resume();
    if (!hidden_.empty()) show_windows();
    if (muted_) set_muted(false);
    // A normal close first, so the game shuts its network server and files down itself.
    EnumWindows(close_windows_of, LPARAM(GetProcessId(h)));
    if (WaitForSingleObject(h, DWORD(grace_ms)) == WAIT_TIMEOUT) {
        TerminateProcess(h, 0);
        WaitForSingleObject(h, 5000);
    }
    release();
}

namespace {
struct WindowSearch {
    DWORD pid;
    HWND hwnd;
};
BOOL CALLBACK find_main_window(HWND h, LPARAM lp) {
    auto *f = reinterpret_cast<WindowSearch *>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == f->pid && IsWindowVisible(h) && GetWindow(h, GW_OWNER) == nullptr) {
        f->hwnd = h;
        return FALSE;
    }
    return TRUE;
}

struct WindowList {
    DWORD pid;
    std::vector<HWND> out;
};
BOOL CALLBACK list_visible_windows(HWND h, LPARAM lp) {
    auto *f = reinterpret_cast<WindowList *>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == f->pid && IsWindowVisible(h) && GetWindow(h, GW_OWNER) == nullptr) f->out.push_back(h);
    return TRUE;
}

using NtProcessFn = LONG(NTAPI *)(HANDLE);
NtProcessFn ntdll_fn(const char *name) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    FARPROC p = ntdll ? GetProcAddress(ntdll, name) : nullptr;
    return reinterpret_cast<NtProcessFn>(reinterpret_cast<void *>(p));
}

// GUIDs written out so no extra import library is needed.
const GUID kClsidMMDeviceEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
const GUID kIidIMMDeviceEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
const GUID kIidIAudioSessionManager2 = {0x77AA99A0, 0x1BD6, 0x484F, {0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F}};
const GUID kIidIAudioSessionControl2 = {0xBFB7FF88, 0x7239, 0x4FC9, {0x8F, 0xA2, 0x07, 0xC9, 0x50, 0xBE, 0x9C, 0x6D}};
const GUID kIidISimpleAudioVolume = {0x87CE5498, 0x68D6, 0x44E5, {0x92, 0x15, 0x6D, 0xA4, 0x7E, 0xF8, 0x83, 0xD8}};

// Mutes every audio session of `pid` on every active playback device (Volume Mixer's per-app mute).
bool mute_audio_sessions(DWORD pid, bool mute) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool found = false;
    IMMDeviceEnumerator *devices = nullptr;
    if (SUCCEEDED(CoCreateInstance(kClsidMMDeviceEnumerator, nullptr, CLSCTX_ALL, kIidIMMDeviceEnumerator,
                                   reinterpret_cast<void **>(&devices)))) {
        IMMDeviceCollection *list = nullptr;
        if (SUCCEEDED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list))) {
            UINT n = 0;
            list->GetCount(&n);
            for (UINT i = 0; i < n; ++i) {
                IMMDevice *dev = nullptr;
                if (FAILED(list->Item(i, &dev))) continue;
                IAudioSessionManager2 *mgr = nullptr;
                if (SUCCEEDED(dev->Activate(kIidIAudioSessionManager2, CLSCTX_ALL, nullptr,
                                            reinterpret_cast<void **>(&mgr)))) {
                    IAudioSessionEnumerator *sessions = nullptr;
                    if (SUCCEEDED(mgr->GetSessionEnumerator(&sessions))) {
                        int count = 0;
                        sessions->GetCount(&count);
                        for (int s = 0; s < count; ++s) {
                            IAudioSessionControl *ctl = nullptr;
                            if (FAILED(sessions->GetSession(s, &ctl))) continue;
                            IAudioSessionControl2 *ctl2 = nullptr;
                            if (SUCCEEDED(ctl->QueryInterface(kIidIAudioSessionControl2,
                                                              reinterpret_cast<void **>(&ctl2)))) {
                                DWORD session_pid = 0;
                                if (ctl2->GetProcessId(&session_pid) == S_OK && session_pid == pid) {
                                    ISimpleAudioVolume *vol = nullptr;
                                    if (SUCCEEDED(ctl2->QueryInterface(kIidISimpleAudioVolume,
                                                                       reinterpret_cast<void **>(&vol)))) {
                                        found |= SUCCEEDED(vol->SetMute(mute ? TRUE : FALSE, nullptr));
                                        vol->Release();
                                    }
                                }
                                ctl2->Release();
                            }
                            ctl->Release();
                        }
                        sessions->Release();
                    }
                    mgr->Release();
                }
                dev->Release();
            }
            list->Release();
        }
        devices->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();   // RPC_E_CHANGED_MODE: COM was already set up here
    return found;
}
}  // namespace

bool ChildProcess::center_window(int x, int y, int w, int h) {
    if (!process_) return false;
    WindowSearch f{GetProcessId(static_cast<HANDLE>(process_)), nullptr};
    EnumWindows(find_main_window, reinterpret_cast<LPARAM>(&f));
    if (!f.hwnd) return false;
    // Measure the client area in real screen pixels. AM2R isn't DPI-aware, so Windows enlarges
    // it by the display scale; GetClientRect would report its own (smaller) units, while
    // ClientToScreen from this DPI-aware process returns screen pixels.
    RECT client{};
    GetClientRect(f.hwnd, &client);
    POINT tl{0, 0}, br{client.right, client.bottom};
    ClientToScreen(f.hwnd, &tl);
    ClientToScreen(f.hwnd, &br);
    const int cw = br.x - tl.x, ch = br.y - tl.y;
    const int want_x = x + (w - cw) / 2, want_y = y + (h - ch) / 2;
    if (want_x != tl.x || want_y != tl.y) {
        RECT outer{};
        GetWindowRect(f.hwnd, &outer);
        SetWindowPos(f.hwnd, nullptr, outer.left + (want_x - tl.x), outer.top + (want_y - tl.y), 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    return true;
}

bool ChildProcess::has_focus() const {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return process_ && pid && pid == GetProcessId(static_cast<HANDLE>(process_));
}

bool ChildProcess::window_rect(int &x, int &y, int &w, int &h) {
    if (!process_ || suspended_) return false;
    WindowSearch f{GetProcessId(static_cast<HANDLE>(process_)), nullptr};
    EnumWindows(find_main_window, reinterpret_cast<LPARAM>(&f));
    if (!f.hwnd) return false;
    RECT client{};
    GetClientRect(f.hwnd, &client);
    POINT tl{0, 0}, br{client.right, client.bottom};
    ClientToScreen(f.hwnd, &tl);
    ClientToScreen(f.hwnd, &br);
    x = tl.x;
    y = tl.y;
    w = br.x - tl.x;
    h = br.y - tl.y;
    return w > 0 && h > 0;
}

// (process.h) Freeze every thread of the program (Task Manager's "suspended").
bool ChildProcess::suspend() {
    if (!process_ || suspended_) return suspended_;
    static const NtProcessFn nt_suspend = ntdll_fn("NtSuspendProcess");
    if (!nt_suspend || nt_suspend(static_cast<HANDLE>(process_)) < 0) return false;
    suspended_ = true;
    return true;
}

bool ChildProcess::resume() {
    if (!process_ || !suspended_) return !suspended_;
    static const NtProcessFn nt_resume = ntdll_fn("NtResumeProcess");
    if (!nt_resume || nt_resume(static_cast<HANDLE>(process_)) < 0) return false;
    suspended_ = false;
    return true;
}

// (process.h) Hide its visible windows, remembering them for show_windows().
bool ChildProcess::hide_windows() {
    if (!process_) return false;
    WindowList list{GetProcessId(static_cast<HANDLE>(process_)), {}};
    EnumWindows(list_visible_windows, reinterpret_cast<LPARAM>(&list));
    // Async: a plain ShowWindow on another program's window waits for that program. Its thread
    // does the hiding, so wait for it before the caller suspends the program.
    for (HWND h : list.out) {
        ShowWindowAsync(h, SW_HIDE);
        hidden_.push_back(reinterpret_cast<uintptr_t>(h));
    }
    for (int waited = 0; waited < 1000; waited += 10) {
        bool any = false;
        for (HWND h : list.out) any |= IsWindowVisible(h) != FALSE;
        if (!any) break;
        sleep_ms(10);
    }
    return !list.out.empty();
}

bool ChildProcess::show_windows() {
    HWND first = nullptr;
    for (uintptr_t v : hidden_) {
        HWND h = reinterpret_cast<HWND>(v);
        if (!IsWindow(h)) continue;
        ShowWindowAsync(h, SW_SHOW);
        if (!first) first = h;
    }
    hidden_.clear();
    if (first) {
        for (int waited = 0; waited < 1000 && !IsWindowVisible(first); waited += 10) sleep_ms(10);
        force_foreground(first);
    }
    return first != nullptr;
}

bool ChildProcess::set_muted(bool muted) {
    if (!process_) return false;
    const bool ok = mute_audio_sessions(GetProcessId(static_cast<HANDLE>(process_)), muted);
    if (ok || !muted) muted_ = muted && ok;
    return ok;
}

void force_foreground(void *native_window) {
    HWND hwnd = static_cast<HWND>(native_window);
    if (!hwnd) return;
    // 1. Windows lets the process that sent the latest input take the foreground.
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;   // dx = dy = 0: nothing moves
    SendInput(1, &in, sizeof in);
    // 2. Share the foreground thread's input state while switching.
    HWND fg = GetForegroundWindow();
    const DWORD fg_thread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD me = GetCurrentThreadId();
    const bool attached = fg_thread && fg_thread != me && AttachThreadInput(fg_thread, me, TRUE);
    // 3. Above everything for a moment, so it is at least visible even if focus is refused.
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    SetFocus(hwnd);
    if (attached) AttachThreadInput(fg_thread, me, FALSE);
}

void ChildProcess::release() {
    // Closing the job ends a process still in it (kill on close): release() is only reached
    // once the program has exited, from the destructor after terminate(), or from start().
    if (process_) CloseHandle(static_cast<HANDLE>(process_));
    if (job_) CloseHandle(static_cast<HANDLE>(job_));
    process_ = nullptr;
    job_ = nullptr;
    suspended_ = muted_ = false;
    hidden_.clear();
}

#else   // ---------------------------------------------------------------------------- Linux

// (process.h) fork and exec, the child dying with the hub; an exec failure comes back
// through the pipe as the child's errno.
bool ChildProcess::start(const std::string &exe, const std::vector<std::string> &args,
                         const std::string &working_dir, std::string &error) {
    if (running()) terminate();
    release();
    std::vector<char *> argv;
    argv.push_back(const_cast<char *>(exe.c_str()));
    for (const auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);
    // A close-on-exec pipe reports a failed exec (its errno) to the parent; a successful exec just
    // closes it.
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) {
        error = "pipe failed";
        return false;
    }
    const pid_t parent = getpid();
    const pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        error = "fork failed";
        return false;
    }
    if (pid == 0) {
        close(fds[0]);
        // Die with the hub (it is the forking thread's exit that counts: the hub's main thread).
        // SIGKILL also ends a stopped (parked) game. Covers a hub that died before this line.
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent) _exit(127);
        // What the AM2R Linux patcher's mesa-wrapper.sh sets before running the game: avoids a race
        // in radeonsi's multithreaded shader compilation (mesa MR 4181); other drivers ignore it.
        setenv("radeonsi_sync_compile", "true", 0);
        int err = 0;
        if (!working_dir.empty() && chdir(working_dir.c_str()) != 0) err = errno;
        else {
            execv(exe.c_str(), argv.data());
            err = errno;
        }
        if (write(fds[1], &err, sizeof err) < 0) {}
        _exit(127);
    }
    close(fds[1]);
    int err = 0;
    ssize_t n;
    do n = read(fds[0], &err, sizeof err); while (n < 0 && errno == EINTR);
    close(fds[0]);
    if (n == ssize_t(sizeof err)) {
        waitpid(pid, nullptr, 0);
        error = "cannot start " + exe + ": " + std::strerror(err);
        // The kernel says ENOENT for an existing file whose program loader is missing.
        if (err == ENOENT && access(exe.c_str(), F_OK) == 0)
            error += " (its loader is missing: a 32-bit program needs the system's 32-bit libraries;"
                     " Debian/Ubuntu: scripts/setup.sh --install-packages)";
        return false;
    }
    pid_ = pid;
    return true;
}

bool ChildProcess::running() {
    if (pid_ <= 0) return false;
    int status = 0;
    // WUNTRACED/WCONTINUED unset: a stopped (parked) child is still running.
    if (waitpid(pid_, &status, WNOHANG) == 0) return true;
    release();
    return false;
}

void ChildProcess::terminate(int grace_ms) {
    if (pid_ <= 0) return;
    // SIGTERM stays pending while the game is stopped, and the mixer would remember its mute.
    if (muted_) set_muted(false);
    if (!hidden_.empty()) show_windows();
    if (suspended_) resume();
    kill(pid_, SIGTERM);
    int status = 0;
    for (int waited = 0; waited < grace_ms; waited += 50) {
        if (waitpid(pid_, &status, WNOHANG) != 0) {
            release();
            return;
        }
        usleep(50000);
    }
    kill(pid_, SIGKILL);
    waitpid(pid_, &status, 0);
    release();
}

void ChildProcess::release() {
    pid_ = -1;
    suspended_ = muted_ = false;
    hidden_.clear();
    requested_ = false;
}

bool ChildProcess::suspend() {
    if (pid_ <= 0 || suspended_) return suspended_;
    if (kill(pid_, SIGSTOP) != 0) return false;
    suspended_ = true;
    return true;
}

bool ChildProcess::resume() {
    if (pid_ <= 0 || !suspended_) return !suspended_;
    if (kill(pid_, SIGCONT) != 0) return false;
    suspended_ = false;
    return true;
}

// --- audio: PulseAudio / PipeWire (pipewire-pulse) through pactl -----------------------------

bool ChildProcess::set_muted(bool muted) {
    if (pid_ <= 0) return false;
    // "Sink Input #12" ... application.process.id = "4321"; LC_ALL=C keeps the labels English.
    FILE *p = popen("LC_ALL=C pactl list sink-inputs 2>/dev/null", "r");
    if (!p) return false;
    std::set<long> inputs;
    long current = -1;
    const std::string want = "application.process.id = \"" + std::to_string(pid_) + "\"";
    char line[1024];
    while (std::fgets(line, sizeof line, p)) {
        long n = 0;
        if (std::sscanf(line, "Sink Input #%ld", &n) == 1) current = n;
        else if (current >= 0 && std::strstr(line, want.c_str())) inputs.insert(current);
    }
    pclose(p);
    bool ok = !inputs.empty();
    for (long n : inputs) {
        const std::string cmd = "pactl set-sink-input-mute " + std::to_string(n) + (muted ? " 1" : " 0") +
                                " >/dev/null 2>&1";
        ok &= std::system(cmd.c_str()) == 0;
    }
    if (ok || !muted) muted_ = muted && ok;
    return ok;
}

// --- windows: X11 (the GameMaker runner is an X11 program; on Wayland it runs on XWayland) ----

#if defined(QUADM_HAVE_X11)
namespace {

// libX11 (and libXRes) loaded at run time, so the hub needs neither to start.
struct XResClientIdSpec_ {
    XID client;
    unsigned int mask;
};
struct XResClientIdValue_ {
    XResClientIdSpec_ spec;
    long length;
    void *value;
};
constexpr unsigned kXResClientIdPidMask = 1u << 1;

struct X11 {
    Display *dpy = nullptr;
    Display *(*OpenDisplay)(const char *) = nullptr;
    Atom (*InternAtom)(Display *, const char *, Bool) = nullptr;
    int (*GetWindowProperty)(Display *, Window, Atom, long, long, Bool, Atom, Atom *, int *, unsigned long *,
                             unsigned long *, unsigned char **) = nullptr;
    int (*Free)(void *) = nullptr;
    Status (*QueryTree)(Display *, Window, Window *, Window *, Window **, unsigned int *) = nullptr;
    Status (*GetWindowAttributes)(Display *, Window, XWindowAttributes *) = nullptr;
    Bool (*TranslateCoordinates)(Display *, Window, Window, int, int, int *, int *, Window *) = nullptr;
    int (*MoveWindow)(Display *, Window, int, int) = nullptr;
    int (*MapRaised)(Display *, Window) = nullptr;
    int (*UnmapWindow)(Display *, Window) = nullptr;
    int (*Sync)(Display *, Bool) = nullptr;
    Status (*SendEvent)(Display *, Window, Bool, long, XEvent *) = nullptr;
    XErrorHandler (*SetErrorHandler)(XErrorHandler) = nullptr;
    // libXRes: which process owns a window, for windows without _NET_WM_PID.
    Status (*ResQueryClientIds)(Display *, long, XResClientIdSpec_ *, long *, XResClientIdValue_ **) = nullptr;
    pid_t (*ResGetClientPid)(XResClientIdValue_ *) = nullptr;
    void (*ResClientIdsDestroy)(long, XResClientIdValue_ *) = nullptr;
    Atom net_wm_pid = 0, net_active_window = 0;
    Window root = 0;

    static X11 *get() {
        static X11 x;
        static bool tried = false;
        if (!tried) {
            tried = true;
            if (!x.load()) x.dpy = nullptr;
        }
        return x.dpy ? &x : nullptr;
    }

    template <class F> static bool sym(void *lib, const char *name, F &out) {
        out = reinterpret_cast<F>(dlsym(lib, name));
        return out != nullptr;
    }

    bool load() {
        void *lib = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return false;
        bool ok = sym(lib, "XOpenDisplay", OpenDisplay) && sym(lib, "XInternAtom", InternAtom) &&
                  sym(lib, "XGetWindowProperty", GetWindowProperty) && sym(lib, "XFree", Free) &&
                  sym(lib, "XQueryTree", QueryTree) && sym(lib, "XGetWindowAttributes", GetWindowAttributes) &&
                  sym(lib, "XTranslateCoordinates", TranslateCoordinates) && sym(lib, "XMoveWindow", MoveWindow) &&
                  sym(lib, "XMapRaised", MapRaised) && sym(lib, "XUnmapWindow", UnmapWindow) &&
                  sym(lib, "XSync", Sync) && sym(lib, "XSendEvent", SendEvent) &&
                  sym(lib, "XSetErrorHandler", SetErrorHandler);
        if (!ok) return false;
        dpy = OpenDisplay(nullptr);
        if (!dpy) return false;
        Window (*default_root)(Display *) = nullptr;
        if (!sym(lib, "XDefaultRootWindow", default_root)) return false;
        root = default_root(dpy);
        net_wm_pid = InternAtom(dpy, "_NET_WM_PID", False);
        net_active_window = InternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
        if (void *xres = dlopen("libXRes.so.1", RTLD_NOW | RTLD_LOCAL)) {
            if (!(sym(xres, "XResQueryClientIds", ResQueryClientIds) &&
                  sym(xres, "XResGetClientPid", ResGetClientPid) &&
                  sym(xres, "XResClientIdsDestroy", ResClientIdsDestroy)))
                ResQueryClientIds = nullptr;
        }
        return true;
    }

    long pid_of(Window w) {
        Atom type = 0;
        int format = 0;
        unsigned long n = 0, after = 0;
        unsigned char *data = nullptr;
        long pid = -1;
        if (GetWindowProperty(dpy, w, net_wm_pid, 0, 1, False, XA_CARDINAL, &type, &format, &n, &after, &data) ==
                Success && data) {
            if (type == XA_CARDINAL && format == 32 && n == 1) pid = long(*reinterpret_cast<unsigned long *>(data));
            Free(data);
        }
        if (pid > 0 || !ResQueryClientIds) return pid;
        XResClientIdSpec_ spec{w, kXResClientIdPidMask};
        long count = 0;
        XResClientIdValue_ *ids = nullptr;
        if (ResQueryClientIds(dpy, 1, &spec, &count, &ids) == Success) {
            for (long i = 0; i < count && pid <= 0; ++i)
                if (ids[i].spec.mask & kXResClientIdPidMask) pid = long(ResGetClientPid(&ids[i]));
            ResClientIdsDestroy(count, ids);
        }
        return pid;
    }

    // Windows of `pid` that are mapped (or, with `any`, also unmapped ones), down to the clients
    // inside window manager frames.
    void find(Window w, long pid, bool viewable_only, int depth, std::vector<Window> &out) {
        Window root_ret = 0, parent = 0, *kids = nullptr;
        unsigned int n = 0;
        if (!QueryTree(dpy, w, &root_ret, &parent, &kids, &n)) return;
        for (unsigned int i = 0; i < n; ++i) {
            XWindowAttributes a{};
            if (!GetWindowAttributes(dpy, kids[i], &a) || a.c_class != InputOutput) continue;
            if (viewable_only && a.map_state != IsViewable) continue;
            if (pid_of(kids[i]) == pid && a.width > 1 && a.height > 1) out.push_back(kids[i]);
            else if (depth < 3) find(kids[i], pid, viewable_only, depth + 1, out);
        }
        if (kids) Free(kids);
    }

    // The window manager's frame around `w` (the ancestor whose parent is the root), or `w`.
    Window frame_of(Window w) {
        for (int i = 0; i < 8; ++i) {
            Window root_ret = 0, parent = 0, *kids = nullptr;
            unsigned int n = 0;
            if (!QueryTree(dpy, w, &root_ret, &parent, &kids, &n)) break;
            if (kids) Free(kids);
            if (parent == root || parent == 0) break;
            w = parent;
        }
        return w;
    }

    void activate(Window w) {
        XEvent e{};
        e.xclient.type = ClientMessage;
        e.xclient.window = w;
        e.xclient.message_type = net_active_window;
        e.xclient.format = 32;
        e.xclient.data.l[0] = 2;   // source: pager (a deliberate user switch), so it isn't refused
        e.xclient.data.l[1] = CurrentTime;
        SendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    }
};

int ignore_x_errors(Display *, XErrorEvent *) { return 0; }   // windows may vanish mid-call

// Runs `fn` with X errors ignored (a window closing mid-call is normal), synced, then restores
// whoever's handler was installed (SDL's).
template <class F> bool with_x11(F fn) {
    X11 *x = X11::get();
    if (!x) return false;
    XErrorHandler old = x->SetErrorHandler(ignore_x_errors);
    const bool r = fn(*x);
    x->Sync(x->dpy, False);
    x->SetErrorHandler(old);
    return r;
}

Window largest(X11 &x, const std::vector<Window> &ws) {
    Window best = 0;
    long best_area = -1;
    for (Window w : ws) {
        XWindowAttributes a{};
        if (!x.GetWindowAttributes(x.dpy, w, &a)) continue;
        if (long(a.width) * a.height > best_area) best = w, best_area = long(a.width) * a.height;
    }
    return best;
}

}  // namespace

bool ChildProcess::center_window(int x, int y, int w, int h) {
    if (pid_ <= 0) return false;
    const long pid = pid_;
    return with_x11([&](X11 &xl) {
        std::vector<Window> ws;
        xl.find(xl.root, pid, true, 0, ws);
        const Window win = largest(xl, ws);
        if (!win) return false;
        XWindowAttributes a{};
        if (!xl.GetWindowAttributes(xl.dpy, win, &a)) return false;
        int cx = 0, cy = 0;
        Window child = 0;
        xl.TranslateCoordinates(xl.dpy, win, xl.root, 0, 0, &cx, &cy, &child);
        const int want_x = x + (w - a.width) / 2, want_y = y + (h - a.height) / 2;
        static int logged_w = -1, logged_h = -1;
        if (a.width != logged_w || a.height != logged_h) {
            terminal::detail("AM2R window: %dx%d at %d,%d (hub area %dx%d at %d,%d)\n", a.width, a.height, cx, cy,
                         w, h, x, y);
            logged_w = a.width;
            logged_h = a.height;
        }
        if (want_x != cx || want_y != cy) {
            // Window managers differ in what a requested position means (the frame's corner, the
            // visible frame without its shadow, the client area...), but it is a fixed offset. Start
            // from the frame's corner and correct the last request by the error measured each time.
            if (!requested_) {
                XWindowAttributes fa{};
                const Window frame = xl.frame_of(win);
                if (!xl.GetWindowAttributes(xl.dpy, frame, &fa)) return false;
                req_x_ = fa.x;
                req_y_ = fa.y;
                requested_ = true;
            }
            req_x_ += want_x - cx;
            req_y_ += want_y - cy;
            xl.MoveWindow(xl.dpy, win, req_x_, req_y_);
        }
        return true;
    });
}

bool ChildProcess::has_focus() const {
    bool focused = true;
    with_x11([&](X11 &x) {
        Atom type = 0;
        int format = 0;
        unsigned long n = 0, after = 0;
        unsigned char *data = nullptr;
        if (x.GetWindowProperty(x.dpy, x.root, x.net_active_window, 0, 1, False, XA_WINDOW,
                                &type, &format, &n, &after, &data) == Success &&
            data && type == XA_WINDOW && format == 32 && n == 1) {
            const Window active = *reinterpret_cast<Window *>(data);
            focused = active && x.pid_of(active) == pid_;
        }
        if (data) x.Free(data);
        return true;
    });
    return focused;
}

bool ChildProcess::window_rect(int &x, int &y, int &w, int &h) {
    if (pid_ <= 0 || suspended_) return false;
    const long pid = pid_;
    return with_x11([&](X11 &xl) {
        std::vector<Window> ws;
        xl.find(xl.root, pid, true, 0, ws);
        const Window win = largest(xl, ws);
        if (!win) return false;
        XWindowAttributes a{};
        if (!xl.GetWindowAttributes(xl.dpy, win, &a)) return false;
        Window child = 0;
        xl.TranslateCoordinates(xl.dpy, win, xl.root, 0, 0, &x, &y, &child);
        w = a.width;
        h = a.height;
        return w > 0 && h > 0;
    });
}

bool ChildProcess::hide_windows() {
    if (pid_ <= 0) return false;
    const long pid = pid_;
    std::vector<Window> ws;
    with_x11([&](X11 &x) {
        x.find(x.root, pid, true, 0, ws);
        for (Window w : ws) x.UnmapWindow(x.dpy, w);   // done by the X server: no help needed from the game
        return true;
    });
    for (Window w : ws) hidden_.push_back(w);
    return !ws.empty();
}

bool ChildProcess::show_windows() {
    if (hidden_.empty()) return false;
    std::vector<uintptr_t> ws;
    ws.swap(hidden_);
    return with_x11([&](X11 &x) {
        for (uintptr_t w : ws) x.MapRaised(x.dpy, Window(w));
        x.Sync(x.dpy, False);
        x.activate(Window(ws.front()));
        return true;
    });
}

void force_foreground(void *native_window) {
    const Window w = Window(reinterpret_cast<uintptr_t>(native_window));
    if (!w) return;
    // The window manager may refuse a program focusing itself (focus-stealing prevention), but
    // honours an activation request from a pager/taskbar (source 2).
    with_x11([&](X11 &x) {
        x.MapRaised(x.dpy, w);
        x.activate(w);
        return true;
    });
}

#else   // no X11 headers at build time

bool ChildProcess::has_focus() const { return true; }
bool ChildProcess::center_window(int, int, int, int) { return false; }
bool ChildProcess::window_rect(int &, int &, int &, int &) { return false; }
bool ChildProcess::hide_windows() { return false; }
bool ChildProcess::show_windows() {
    hidden_.clear();
    return false;
}
void force_foreground(void *) {}

#endif

#endif

}  // namespace quadm
