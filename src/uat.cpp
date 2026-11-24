// SPDX-License-Identifier: GPL-3.0-or-later
// The UAT server (uat.h): WebSocket (RFC 6455) server side, just as much as trackers need, and
// the protocol's Info, Sync, Var and ErrorReply commands.
#include "uat.h"

#include "rom_verify.h"

#include <cctype>
#include <cstring>
#include <map>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static const socket_t kBadSocket = INVALID_SOCKET;
static void close_socket(socket_t s) { closesocket(s); }
static bool would_block() { return WSAGetLastError() == WSAEWOULDBLOCK; }
static bool set_nonblocking(socket_t s) {
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
}
static const int kSendFlags = 0;
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static const socket_t kBadSocket = -1;
static void close_socket(socket_t s) { ::close(s); }
static bool would_block() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
static bool set_nonblocking(socket_t s) {
    const int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
static const int kSendFlags = MSG_NOSIGNAL;   // a closed tracker must not raise SIGPIPE
#endif

namespace quadm::uat {

namespace {

constexpr size_t kMaxClients = 8;
constexpr size_t kMaxRequest = 8192;             // the HTTP upgrade request
constexpr size_t kMaxMessage = 1u << 20;         // a client's message (trackers send tiny ones)
constexpr size_t kMaxBacklog = 8u << 20;         // unsent bytes before a client is dropped

std::string lower(std::string s) {
    for (char &c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

std::string packet(const Json &command) {
    Json p = Json::array();
    p.push_back(command);
    return p.dump();
}

Json var_command(const std::string &name, const Json &value) {
    Json c = Json::object();
    c.set("cmd", "Var");
    c.set("name", name);
    c.set("value", value);
    return c;
}

Json error_reply(const std::string &name, const std::string &reason, const std::string &argument = "") {
    Json c = Json::object();
    c.set("cmd", "ErrorReply");
    c.set("name", name);
    if (!argument.empty()) c.set("argument", argument);
    c.set("reason", reason);
    return c;
}

}  // namespace

// (uat.h)
std::string base64(const uint8_t *data, size_t size) {
    static const char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < size; i += 3) {
        const uint32_t n = uint32_t(data[i]) << 16 | (i + 1 < size ? uint32_t(data[i + 1]) << 8 : 0) |
                           (i + 2 < size ? uint32_t(data[i + 2]) : 0);
        out += kChars[(n >> 18) & 63];
        out += kChars[(n >> 12) & 63];
        out += i + 1 < size ? kChars[(n >> 6) & 63] : '=';
        out += i + 2 < size ? kChars[n & 63] : '=';
    }
    return out;
}

// (uat.h) base64(SHA-1(key + the RFC's fixed GUID)).
std::string accept_key(const std::string &client_key) {
    const std::string s = client_key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    const std::string hex = sha1_hex(reinterpret_cast<const uint8_t *>(s.data()), s.size());
    uint8_t digest[20];
    for (size_t i = 0; i < 20; ++i) digest[i] = uint8_t(std::stoul(hex.substr(i * 2, 2), nullptr, 16));
    return base64(digest, sizeof digest);
}

// (uat.h) RFC 6455 5.2: FIN, three reserved bits (no extensions, so 0), opcode; mask bit and a
// 7-bit length, or 126 + 16-bit or 127 + 64-bit length; the 4-byte mask key; the payload.
long parse_frame(const uint8_t *p, size_t n, Frame &f, size_t limit, bool require_mask) {
    if (n < 2) return 0;
    if (p[0] & 0x70) return -1;
    f.fin = (p[0] & 0x80) != 0;
    f.opcode = p[0] & 0x0F;
    const bool control = f.opcode >= 8;
    if (!(f.opcode <= 2 || (f.opcode >= 8 && f.opcode <= 10))) return -1;
    const bool masked = (p[1] & 0x80) != 0;
    if (require_mask && !masked) return -1;
    uint64_t len = p[1] & 0x7F;
    size_t at = 2;
    if (len == 126) {
        if (n < 4) return 0;
        len = uint64_t(p[2]) << 8 | p[3];
        at = 4;
    } else if (len == 127) {
        if (n < 10) return 0;
        len = 0;
        for (int i = 0; i < 8; ++i) len = len << 8 | p[2 + i];
        at = 10;
    }
    if (control && (len > 125 || !f.fin)) return -1;
    if (len > limit) return -1;
    uint8_t key[4] = {0, 0, 0, 0};
    if (masked) {
        if (n < at + 4) return 0;
        std::memcpy(key, p + at, 4);
        at += 4;
    }
    if (n < at + len) return 0;
    f.payload.assign(reinterpret_cast<const char *>(p + at), size_t(len));
    if (masked)
        for (size_t i = 0; i < f.payload.size(); ++i) f.payload[i] = char(uint8_t(f.payload[i]) ^ key[i % 4]);
    return long(at + len);
}

// (uat.h)
std::string make_frame(int opcode, const std::string &payload) {
    std::string out;
    out += char(0x80 | (opcode & 0x0F));
    const uint64_t len = payload.size();
    if (len < 126) {
        out += char(len);
    } else if (len < 65536) {
        out += char(126);
        out += char(len >> 8);
        out += char(len & 0xFF);
    } else {
        out += char(127);
        for (int i = 7; i >= 0; --i) out += char((len >> (8 * i)) & 0xFF);
    }
    return out + payload;
}

struct Server::Impl {
    struct Client {
        socket_t s = kBadSocket;
        bool open = false;      // handshake done
        bool closing = false;   // drop once `out` is sent
        std::string in, out;
        std::string message;    // a fragmented message so far
        bool in_message = false;
    };

    socket_t listener = kBadSocket;    // 127.0.0.1
    socket_t listener6 = kBadSocket;   // [::1], when the system has it: "localhost" may be either
    int port = 0;
    bool wsa = false;
    std::string name, version;
    std::vector<Client> clients;
    std::vector<std::pair<std::string, Json>> vars;   // in the order first set
    std::map<std::string, size_t> index;
    std::map<std::string, std::string> dumped;        // name -> value as last sent

    bool listen_on(int p) {
        socket_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == kBadSocket) return false;
#ifdef _WIN32
        int one = 1;   // a second QuadM gets an error, not a share of the port
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&one), sizeof one);
#else
        int one = 1;   // restart without waiting out TIME_WAIT
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#endif
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(uint16_t(p));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // this machine only
        if (bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || ::listen(s, 4) != 0 || !set_nonblocking(s)) {
            close_socket(s);
            return false;
        }
        listener = s;
        port = p;
        listener6 = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);   // best effort
        if (listener6 != kBadSocket) {
            int v6only = 1;
            setsockopt(listener6, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char *>(&v6only), sizeof v6only);
#ifdef _WIN32
            setsockopt(listener6, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&one), sizeof one);
#else
            setsockopt(listener6, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#endif
            sockaddr_in6 a6{};
            a6.sin6_family = AF_INET6;
            a6.sin6_port = htons(uint16_t(p));
            a6.sin6_addr = in6addr_loopback;
            if (bind(listener6, reinterpret_cast<sockaddr *>(&a6), sizeof a6) != 0 || ::listen(listener6, 4) != 0 ||
                !set_nonblocking(listener6)) {
                close_socket(listener6);
                listener6 = kBadSocket;
            }
        }
        return true;
    }

    void queue(Client &c, const std::string &text) {
        if (c.open && !c.closing) c.out += make_frame(1, text);
    }

    Json info() const {
        Json c = Json::object();
        c.set("cmd", "Info");
        c.set("protocol", 0);
        c.set("name", name);
        c.set("version", version);
        c.set("features", Json::array());
        c.set("slots", Json::array());
        return c;
    }

    void sync(Client &c) {
        Json p = Json::array();
        for (const auto &[n, v] : vars) p.push_back(var_command(n, v));
        queue(c, p.dump());
    }

    // One text message: a JSON array of commands. Invalid JSON closes the connection (PROTOCOL.md).
    void handle(Client &c, const std::string &text) {
        Json packet_json;
        try {
            packet_json = Json::parse(text);
        } catch (const std::exception &) {
            c.closing = true;
            return;
        }
        if (!packet_json.is_array()) {
            c.closing = true;
            return;
        }
        Json replies = Json::array();
        for (const Json &cmd : packet_json.items()) {
            if (!cmd.is_object() || !cmd["cmd"].is_string()) {
                replies.push_back(error_reply("", "missing argument", "cmd"));
            } else if (cmd["cmd"].as_string() == "Sync") {
                const Json &slot = cmd["slot"];
                if (!slot.is_null() && !(slot.is_string() && slot.as_string().empty()))
                    replies.push_back(error_reply("Sync", "bad value", "slot"));   // QuadM has no slots
                else
                    sync(c);
            } else {
                replies.push_back(error_reply(cmd["cmd"].as_string(), "unknown cmd"));
            }
        }
        if (replies.size()) queue(c, replies.dump());
    }

    // The HTTP upgrade request; anything else gets 400 and is dropped.
    void handshake(Client &c) {
        const size_t end = c.in.find("\r\n\r\n");
        if (end == std::string::npos) {
            if (c.in.size() > kMaxRequest) c.closing = true;
            return;
        }
        const std::string request = c.in.substr(0, end);
        c.in.erase(0, end + 4);
        std::string key;
        bool upgrade = false;
        size_t at = request.find("\r\n");
        const bool get = request.rfind("GET ", 0) == 0;
        while (at != std::string::npos && at < request.size()) {
            const size_t next = request.find("\r\n", at + 2);
            const std::string line = request.substr(at + 2, next == std::string::npos ? std::string::npos : next - at - 2);
            const size_t colon = line.find(':');
            if (colon != std::string::npos) {
                const std::string h = lower(trim(line.substr(0, colon))), v = trim(line.substr(colon + 1));
                if (h == "sec-websocket-key") key = v;
                if (h == "upgrade" && lower(v).find("websocket") != std::string::npos) upgrade = true;
            }
            at = next;
        }
        if (!get || !upgrade || key.empty()) {
            c.out += "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            c.closing = true;
            return;
        }
        c.out += "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Accept: " + accept_key(key) + "\r\n\r\n";
        c.open = true;
        queue(c, packet(info()));
    }

    void frames(Client &c) {
        while (!c.closing && !c.in.empty()) {
            Frame f;
            const long used = parse_frame(reinterpret_cast<const uint8_t *>(c.in.data()), c.in.size(), f, kMaxMessage);
            if (used == 0) return;
            if (used < 0) {
                c.closing = true;   // a broken frame: 1002 protocol error, then drop
                c.out += make_frame(8, std::string("\x03\xEA", 2));
                return;
            }
            c.in.erase(0, size_t(used));
            switch (f.opcode) {
            case 8:   // close: answer with the same status and drop
                c.out += make_frame(8, f.payload.substr(0, 2));
                c.closing = true;
                return;
            case 9: c.out += make_frame(10, f.payload); break;
            case 10: break;
            default:
                if (f.opcode == 0 && !c.in_message) {
                    c.closing = true;
                    return;
                }
                if (f.opcode != 0) c.message.clear();
                c.in_message = !f.fin;
                c.message += f.payload;
                if (c.message.size() > kMaxMessage) {
                    c.closing = true;
                    return;
                }
                if (f.fin) {
                    handle(c, c.message);
                    c.message.clear();
                }
            }
        }
    }

    // Read what has arrived, act on it and send what's queued; false when the client is done.
    bool service(Client &c) {
        char buf[4096];
        for (;;) {
            const auto n = recv(c.s, buf, sizeof buf, 0);
            if (n > 0) {
                c.in.append(buf, size_t(n));
                if (c.in.size() > kMaxMessage + kMaxRequest) return false;
                continue;
            }
            if (n == 0) return false;   // closed by the tracker
            if (would_block()) break;
            return false;
        }
        if (!c.open && !c.closing) handshake(c);
        if (c.open) frames(c);
        while (!c.out.empty()) {
            const auto n = send(c.s, c.out.data(), int(c.out.size()), kSendFlags);
            if (n > 0) {
                c.out.erase(0, size_t(n));
                continue;
            }
            if (n < 0 && would_block()) break;
            return false;
        }
        if (c.out.size() > kMaxBacklog) return false;   // not reading: give up on it
        return !(c.closing && c.out.empty());
    }
};

Server::Server() : impl_(new Impl) {}
Server::~Server() { stop(); }

// (uat.h)
bool Server::start(const std::string &name, const std::string &version, std::string &error, int port, int fallback) {
    stop();
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        error = "WSAStartup failed";
        return false;
    }
    impl_->wsa = true;
#endif
    impl_->name = name;
    impl_->version = version;
    if (impl_->listen_on(port) || (fallback && impl_->listen_on(fallback))) return true;
    error = "cannot listen on localhost:" + std::to_string(port) +
            (fallback ? " or :" + std::to_string(fallback) : std::string()) + " (another program using it?)";
    stop();
    return false;
}

void Server::stop() {
    for (auto &c : impl_->clients) close_socket(c.s);
    impl_->clients.clear();
    for (socket_t *l : {&impl_->listener, &impl_->listener6}) {
        if (*l != kBadSocket) close_socket(*l);
        *l = kBadSocket;
    }
    impl_->port = 0;
#ifdef _WIN32
    if (impl_->wsa) WSACleanup();
#endif
    impl_->wsa = false;
}

bool Server::listening() const { return impl_->listener != kBadSocket; }
int Server::port() const { return impl_->port; }

size_t Server::clients() const {
    size_t n = 0;
    for (const auto &c : impl_->clients) n += c.open ? 1 : 0;
    return n;
}

// (uat.h)
void Server::poll() {
    if (impl_->listener == kBadSocket) return;
    for (socket_t l : {impl_->listener, impl_->listener6})
        while (l != kBadSocket) {
            socket_t s = accept(l, nullptr, nullptr);
            if (s == kBadSocket) break;
            if (impl_->clients.size() >= kMaxClients || !set_nonblocking(s)) {
                close_socket(s);
                continue;
            }
            Impl::Client c;
            c.s = s;
            impl_->clients.push_back(std::move(c));
        }
    for (size_t i = 0; i < impl_->clients.size();) {
        if (impl_->service(impl_->clients[i])) {
            ++i;
        } else {
            close_socket(impl_->clients[i].s);
            impl_->clients.erase(impl_->clients.begin() + long(i));
        }
    }
}

// (uat.h)
void Server::set(const std::string &name, const Json &value) { set_all({{name, value}}); }

// (uat.h) The changed ones go out together, as one packet.
void Server::set_all(const std::vector<std::pair<std::string, Json>> &vars) {
    Json changed = Json::array();
    for (const auto &[n, v] : vars) {
        const std::string d = v.dump();
        auto it = impl_->index.find(n);
        if (it == impl_->index.end()) {
            impl_->index[n] = impl_->vars.size();
            impl_->vars.push_back({n, v});
        } else if (impl_->dumped[n] == d) {
            continue;
        } else {
            impl_->vars[it->second].second = v;
        }
        impl_->dumped[n] = d;
        changed.push_back(var_command(n, v));
    }
    if (changed.size())
        for (auto &c : impl_->clients) impl_->queue(c, changed.dump());
}

}  // namespace quadm::uat
