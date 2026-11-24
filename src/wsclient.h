// SPDX-License-Identifier: GPL-3.0-or-later
// A WebSocket client (RFC 6455) over net::Connection, for the Archipelago client (DECISIONS.md
// #61): ws:// and wss:// URLs, text messages, fragmented messages joined, pings answered. The
// frame format is uat.h's, which the hub's own WebSocket server uses.
#pragma once

#include "netconn.h"

#include <string>

namespace quadm::ws {

struct Url {
    bool tls = false;
    std::string host;
    int port = 0;
    std::string path = "/";
};
// "ws://host:port/path" or "wss://...". False for anything else.
bool parse_url(const std::string &url, Url &out);

class Client {
public:
    // Connect and upgrade; false with `error`.
    bool open(const Url &url, int timeout_ms, std::string &error);
    void close();
    bool is_open() const { return conn_.is_open(); }

    bool send_text(const std::string &text, std::string &error);
    // The next text message: true with it in `text`; false with `error` empty when `timeout_ms`
    // passed first, or with `error` set when the connection closed or broke.
    bool receive(std::string &text, int timeout_ms, std::string &error);

private:
    bool send_frame(int opcode, const std::string &payload, std::string &error);
    net::Connection conn_;
    std::string in_;        // bytes read but not yet a whole frame
    std::string message_;   // a fragmented message so far
};

}  // namespace quadm::ws
