// SPDX-License-Identifier: GPL-3.0-or-later
// A UAT server (DECISIONS.md #59; the protocol: github.com/black-sliver/UAT, PROTOCOL.md): a
// WebSocket server on localhost that trackers such as PopTracker connect to for the game's
// variables. On connect the server sends Info; a client's Sync gets every variable; a variable
// that changes is sent to every client. One packet is a JSON array of commands.
//
// Single-threaded: poll() from the main loop does all the work on non-blocking sockets, so the
// hub's state is only ever read on its own thread.
#pragma once

#include "json.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace quadm::uat {

constexpr int kPort = 65399;           // PROTOCOL.md's default
constexpr int kFallbackPort = 44444;   // and the port trackers try next

// The handshake's Sec-WebSocket-Accept for a client's Sec-WebSocket-Key (RFC 6455 4.2.2).
std::string accept_key(const std::string &client_key);
std::string base64(const uint8_t *data, size_t size);

// One WebSocket frame. parse_frame returns the bytes it used, 0 when `n` bytes are not a whole
// frame yet, or -1 for a frame that breaks the protocol (a client frame must be masked, control
// frames must be short and whole) or is bigger than `limit`.
struct Frame {
    bool fin = true;
    int opcode = 0;   // 0 continuation, 1 text, 2 binary, 8 close, 9 ping, 10 pong
    std::string payload;
};
long parse_frame(const uint8_t *p, size_t n, Frame &f, size_t limit, bool require_mask = true);
std::string make_frame(int opcode, const std::string &payload);   // server frames are unmasked

class Server {
public:
    Server();
    ~Server();
    Server(const Server &) = delete;
    Server &operator=(const Server &) = delete;

    // Listen on 127.0.0.1 at `port`, or `fallback` when that's taken (0: no fallback). False with
    // `error` when neither can be used.
    bool start(const std::string &name, const std::string &version, std::string &error, int port = kPort,
               int fallback = kFallbackPort);
    void stop();
    bool listening() const;
    int port() const;
    size_t clients() const;

    // Accept, read and answer; call often (every frame is fine).
    void poll();

    // Set a variable; when it differs from what clients have, they are sent it. New variables are
    // kept in the order first set, which is the order Sync sends them in.
    void set(const std::string &name, const Json &value);
    void set_all(const std::vector<std::pair<std::string, Json>> &vars);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace quadm::uat
