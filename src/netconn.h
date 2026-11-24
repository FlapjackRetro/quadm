// SPDX-License-Identifier: GPL-3.0-or-later
// An outgoing TCP connection, optionally over TLS (Mbed TLS, DECISIONS.md #61): the transport the
// Archipelago client's WebSocket runs on. Each call blocks at most its timeout (the socket itself
// is non-blocking, so a dead server can't hang a call); one connection per object.
// TLS checks the server's certificate against the system's trusted roots (the Windows certificate
// store, or the Linux CA bundle) and its host name.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace quadm::net {

class Connection {
public:
    Connection();
    ~Connection();
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;

    // Connect to host:port (a name or an IPv4/IPv6 address), then the TLS handshake when `tls`.
    // False with `error` (no route, refused, timed out, certificate not trusted...).
    bool open(const std::string &host, int port, bool tls, int timeout_ms, std::string &error);
    void close();
    bool is_open() const;

    // Everything in `data`, or false with `error`.
    bool write(const void *data, size_t size, std::string &error);
    // Up to `size` bytes as soon as some arrive: the count, 0 when `timeout_ms` passes first, or -1
    // when the connection closed or failed (`error` says which).
    long read(void *data, size_t size, int timeout_ms, std::string &error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Whether this build has TLS (Mbed TLS found at build time).
bool tls_available();

// Root certificates (a PEM file) trusted next to the system's, for connections opened after
// this: tests use it for a CA of their own. Empty: the system's only. Set it before any
// connection is opened (it isn't guarded against threads).
void set_extra_roots(const std::string &pem_file);

}  // namespace quadm::net
