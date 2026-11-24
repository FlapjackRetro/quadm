// SPDX-License-Identifier: GPL-3.0-or-later
// The WebSocket client (wsclient.h).
#include "wsclient.h"

#include "uat.h"

#include <cctype>
#include <chrono>
#include <random>

namespace quadm::ws {

namespace {

std::string lower(std::string s) {
    for (char &c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Random bytes for the handshake key and the frame masks. Not secrets (RFC 6455 only asks that
// they be unpredictable to scripts on the same page), so std::random_device is enough.
uint32_t random32() {
    static std::random_device rd;
    return rd();
}

}  // namespace

// (wsclient.h) A bracketed IPv6 host ([::1]:38281) keeps its colons.
bool parse_url(const std::string &url, Url &out) {
    std::string rest;
    if (url.rfind("wss://", 0) == 0) {
        out.tls = true;
        rest = url.substr(6);
    } else if (url.rfind("ws://", 0) == 0) {
        out.tls = false;
        rest = url.substr(5);
    } else {
        return false;
    }
    const size_t slash = rest.find('/');
    out.path = slash == std::string::npos ? "/" : rest.substr(slash);
    std::string hostport = rest.substr(0, slash);
    out.port = out.tls ? 443 : 80;
    if (!hostport.empty() && hostport[0] == '[') {
        const size_t close = hostport.find(']');
        if (close == std::string::npos) return false;
        out.host = hostport.substr(1, close - 1);
        hostport = hostport.substr(close + 1);
        if (!hostport.empty()) {
            if (hostport[0] != ':') return false;
            hostport = hostport.substr(1);
        } else {
            return !out.host.empty();
        }
        try {
            out.port = std::stoi(hostport);
        } catch (...) {
            return false;
        }
        return out.port > 0 && out.port < 65536;
    }
    const size_t colon = hostport.rfind(':');
    out.host = hostport.substr(0, colon);
    if (colon != std::string::npos) {
        try {
            size_t used = 0;
            out.port = std::stoi(hostport.substr(colon + 1), &used);
            if (used != hostport.size() - colon - 1) return false;
        } catch (...) {
            return false;
        }
    }
    return !out.host.empty() && out.port > 0 && out.port < 65536;
}

// (wsclient.h) The opening handshake: GET with a random key; the reply must be 101 with the
// matching Sec-WebSocket-Accept.
bool Client::open(const Url &url, int timeout_ms, std::string &error) {
    close();
    if (!conn_.open(url.host, url.port, url.tls, timeout_ms, error)) return false;
    uint8_t raw[16];
    for (int i = 0; i < 16; i += 4) {
        const uint32_t r = random32();
        for (int k = 0; k < 4; ++k) raw[i + k] = uint8_t(r >> (8 * k));
    }
    const std::string key = uat::base64(raw, sizeof raw);
    const bool default_port = url.port == (url.tls ? 443 : 80);
    const std::string host = (url.host.find(':') != std::string::npos ? "[" + url.host + "]" : url.host) +
                             (default_port ? "" : ":" + std::to_string(url.port));
    const std::string request = "GET " + url.path + " HTTP/1.1\r\nHost: " + host +
                                "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key +
                                "\r\nSec-WebSocket-Version: 13\r\nUser-Agent: QuadM\r\n\r\n";
    if (!conn_.write(request.data(), request.size(), error)) return false;

    std::string reply;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    size_t end;
    while ((end = reply.find("\r\n\r\n")) == std::string::npos) {
        if (reply.size() > 16384 || std::chrono::steady_clock::now() > deadline) {
            error = "no WebSocket handshake from " + url.host;
            close();
            return false;
        }
        char buf[2048];
        const long n = conn_.read(buf, sizeof buf, 200, error);
        if (n < 0) {
            close();
            return false;
        }
        reply.append(buf, size_t(n));
    }
    in_ = reply.substr(end + 4);   // the server may follow with frames at once
    const std::string head = reply.substr(0, end);
    const size_t eol = head.find("\r\n");
    const std::string status = head.substr(0, eol);
    if (status.find(" 101") == std::string::npos) {
        error = "not a WebSocket server (" + status + ")";
        close();
        return false;
    }
    std::string accept;
    for (size_t at = eol; at != std::string::npos && at < head.size();) {
        const size_t next = head.find("\r\n", at + 2);
        const std::string line = head.substr(at + 2, next == std::string::npos ? std::string::npos : next - at - 2);
        const size_t colon = line.find(':');
        if (colon != std::string::npos && lower(line.substr(0, colon)) == "sec-websocket-accept") {
            accept = line.substr(colon + 1);
            while (!accept.empty() && accept.front() == ' ') accept.erase(0, 1);
            while (!accept.empty() && (accept.back() == ' ' || accept.back() == '\r')) accept.pop_back();
        }
        at = next;
    }
    if (accept != uat::accept_key(key)) {
        error = "the server's WebSocket handshake doesn't match";
        close();
        return false;
    }
    message_.clear();
    return true;
}

void Client::close() {
    if (conn_.is_open()) {
        std::string ignored;
        send_frame(8, std::string("\x03\xE8", 2), ignored);   // 1000: normal closure
    }
    conn_.close();
    in_.clear();
    message_.clear();
}

// Client frames are masked (RFC 6455 5.3).
bool Client::send_frame(int opcode, const std::string &payload, std::string &error) {
    std::string f;
    f += char(0x80 | (opcode & 0x0F));
    const uint64_t len = payload.size();
    if (len < 126) {
        f += char(0x80 | len);
    } else if (len < 65536) {
        f += char(0x80 | 126);
        f += char(len >> 8);
        f += char(len & 0xFF);
    } else {
        f += char(0x80 | 127);
        for (int i = 7; i >= 0; --i) f += char((len >> (8 * i)) & 0xFF);
    }
    const uint32_t r = random32();
    const uint8_t mask[4] = {uint8_t(r), uint8_t(r >> 8), uint8_t(r >> 16), uint8_t(r >> 24)};
    f.append(reinterpret_cast<const char *>(mask), 4);
    for (size_t i = 0; i < payload.size(); ++i) f += char(uint8_t(payload[i]) ^ mask[i % 4]);
    return conn_.write(f.data(), f.size(), error);
}

bool Client::send_text(const std::string &text, std::string &error) { return send_frame(1, text, error); }

// (wsclient.h)
bool Client::receive(std::string &text, int timeout_ms, std::string &error) {
    error.clear();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        uat::Frame f;
        // 64 MB: a room's data package can run to several megabytes; servers don't mask (RFC 6455)
        const long used = uat::parse_frame(reinterpret_cast<const uint8_t *>(in_.data()), in_.size(), f,
                                           64u << 20, /*require_mask*/ false);
        if (used < 0) {
            error = "broken WebSocket frame from the server";
            conn_.close();
            return false;
        }
        if (used > 0) {
            in_.erase(0, size_t(used));
            switch (f.opcode) {
            case 8:   // close: not echoed; the connection is dropped instead
                error = "the server closed the connection";
                conn_.close();
                return false;
            case 9:
                if (!send_frame(10, f.payload, error)) return false;
                continue;
            case 10:
                continue;
            default:   // text (binary too: Archipelago only sends text); 0 continues a message
                if (f.opcode != 0) message_.clear();
                message_ += f.payload;
                if (!f.fin) continue;
                text.swap(message_);
                message_.clear();
                return true;
            }
        }
        const int left = int(std::chrono::duration_cast<std::chrono::milliseconds>(
                                 deadline - std::chrono::steady_clock::now()).count());
        if (left <= 0) return false;
        char buf[16384];
        const long n = conn_.read(buf, sizeof buf, left, error);
        if (n < 0) return false;
        in_.append(buf, size_t(n));
    }
}

}  // namespace quadm::ws
