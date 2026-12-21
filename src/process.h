// SPDX-License-Identifier: GPL-3.0-or-later
// Starts and stops a child program in a given working directory (AM2R needs its own folder as
// the working directory to find its data file), and can park it: muted, hidden and frozen.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace quadm {

class ChildProcess {
public:
    ChildProcess() = default;
    ChildProcess(const ChildProcess &) = delete;
    ChildProcess &operator=(const ChildProcess &) = delete;
    ~ChildProcess();

    // The child is tied to this process: if the hub dies (crash, kill), the OS ends the child too
    // (Windows: a job object that kills on close; Linux: PR_SET_PDEATHSIG = SIGKILL).
    bool start(const std::string &exe, const std::vector<std::string> &args, const std::string &working_dir,
               std::string &error);
    bool running();     // false once it has exited (or was never started)
    // Asks it to close (WM_CLOSE to its windows on Windows, SIGTERM elsewhere), waits up to
    // `grace_ms`, then ends it. A parked child is unmuted, shown and resumed first, so it can close
    // itself and no mute is left behind in the system mixer. Callers only do this right after a save.
    void terminate(int grace_ms = 2000);
    void release();     // forget the process without ending it

    // Moves the program's main window so its client area is centred on the given screen
    // rectangle, keeping its size. Returns false if no visible window is found yet (Windows, and
    // X11 on Linux).
    bool center_window(int x, int y, int w, int h);
    // The program's main window's client area, in screen pixels: false if it has none visible.
    bool window_rect(int &x, int &y, int &w, int &h);
    bool has_focus() const;  // for the play clock; assume active if the platform can't report focus

    // --- parking ---------------------------------------------------------------------------
    // Freeze (Windows: NtSuspendProcess; Linux: SIGSTOP) and thaw (NtResumeProcess / SIGCONT).
    bool suspend();
    bool resume();
    bool suspended() const { return suspended_; }
    // Hides the program's visible top-level windows (remembering them) / shows them again and
    // gives the main one focus. Windows: ShowWindowAsync, waiting until it has taken effect, so
    // hide before suspend() and show after resume(). Linux: X11 unmap / map (needs no help from
    // the program).
    bool hide_windows();
    bool show_windows();
    // Mutes or unmutes the program's audio streams in the system mixer: Windows, its WASAPI
    // sessions (ISimpleAudioVolume); Linux, its PulseAudio / PipeWire streams (via pactl). The
    // mixer may remember a stream's mute for the next run, so always unmute before closing.
    // Returns false if no stream of the program was found.
    bool set_muted(bool muted);
    bool muted() const { return muted_; }

private:
#if defined(_WIN32)
    void *process_ = nullptr;   // HANDLE
    void *job_ = nullptr;       // HANDLE (kill-on-close job)
#else
    int pid_ = -1;
#endif
    bool suspended_ = false;
    bool muted_ = false;
    std::vector<uintptr_t> hidden_;   // windows hide_windows() hid (HWND / X11 Window)
    bool requested_ = false;          // X11 centring: the last position asked of the window manager
    int req_x_ = 0, req_y_ = 0;
};

// Brings one of our own windows to the foreground with keyboard/controller focus, even while
// another program (AM2R) has it. Windows normally refuses that to a background process; this
// makes the hub the source of the latest input (a zero-distance mouse move), briefly makes the
// window topmost, and attaches to the foreground thread's input. `native_window` is an HWND.
// Linux (X11): `native_window` is the X11 Window number; asks the window manager to activate it
// as a pager would (programs focusing themselves are often refused).
void force_foreground(void *native_window);

}  // namespace quadm
