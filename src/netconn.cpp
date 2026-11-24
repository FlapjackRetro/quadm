// SPDX-License-Identifier: GPL-3.0-or-later
// TCP and TLS connections (netconn.h).
#include "netconn.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <wincrypt.h>
using socket_t = SOCKET;
static const socket_t kBadSocket = INVALID_SOCKET;
static void close_socket(socket_t s) { closesocket(s); }
static int last_error() { return WSAGetLastError(); }
static bool in_progress(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
static bool set_blocking(socket_t s, bool on) {
    u_long v = on ? 0 : 1;
    return ioctlsocket(s, FIONBIO, &v) == 0;
}
static const int kSendFlags = 0;
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static const socket_t kBadSocket = -1;
static void close_socket(socket_t s) { ::close(s); }
static int last_error() { return errno; }
static bool in_progress(int e) { return e == EINPROGRESS || e == EWOULDBLOCK; }
static bool set_blocking(socket_t s, bool on) {
    const int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, on ? flags & ~O_NONBLOCK : flags | O_NONBLOCK) == 0;
}
static const int kSendFlags = MSG_NOSIGNAL;
#endif

#ifdef QUADM_HAVE_MBEDTLS
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>
#endif

namespace quadm::net {

namespace {

// Wait until `s` is readable (or writable): 1 ready, 0 timed out, -1 failed.
int wait_socket(socket_t s, bool for_write, int timeout_ms) {
#ifdef _WIN32
    fd_set set, err;
    FD_ZERO(&set);
    FD_ZERO(&err);
    FD_SET(s, &set);
    FD_SET(s, &err);
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    const int r = select(0, for_write ? nullptr : &set, for_write ? &set : nullptr, &err, &tv);
    if (r < 0) return -1;
    if (r == 0) return 0;
    return FD_ISSET(s, &err) && !FD_ISSET(s, &set) ? -1 : 1;
#else
    pollfd p{s, short(for_write ? POLLOUT : POLLIN), 0};
    const int r = ::poll(&p, 1, timeout_ms);
    if (r < 0) return errno == EINTR ? 0 : -1;
    return r == 0 ? 0 : 1;
#endif
}

#ifdef QUADM_HAVE_MBEDTLS
std::string tls_error(int code) {
    char buf[160];
    mbedtls_strerror(code, buf, sizeof buf);
    return buf;
}

// The system's trusted root certificates into `ca`; the number loaded.
int load_system_roots(mbedtls_x509_crt *ca) {
    int loaded = 0;
#ifdef _WIN32
    for (const wchar_t *store_name : {L"ROOT", L"CA"}) {
        HCERTSTORE store = CertOpenSystemStoreW(0, store_name);
        if (!store) continue;
        for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr); c;
             c = CertEnumCertificatesInStore(store, c))
            if (c->dwCertEncodingType == X509_ASN_ENCODING &&
                mbedtls_x509_crt_parse_der(ca, c->pbCertEncoded, c->cbCertEncoded) == 0)
                ++loaded;
        CertCloseStore(store, 0);
    }
#else
    // Debian/Ubuntu/Arch, Fedora/RHEL, openSUSE, Alpine and others: the first bundle that parses
    for (const char *path : {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                             "/etc/ssl/ca-bundle.pem", "/etc/ssl/cert.pem", "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem"}) {
        const int r = mbedtls_x509_crt_parse_file(ca, path);
        if (r >= 0) {   // >0: some certificates in the bundle didn't parse, the rest did
            for (const mbedtls_x509_crt *c = ca; c && c->raw.len; c = c->next) ++loaded;
            if (loaded) break;
        }
    }
    if (!loaded && mbedtls_x509_crt_parse_path(ca, "/etc/ssl/certs") >= 0)
        for (const mbedtls_x509_crt *c = ca; c && c->raw.len; c = c->next) ++loaded;
#endif
    return loaded;
}
#endif

std::string g_extra_roots;   // set_extra_roots()

}  // namespace

void set_extra_roots(const std::string &pem_file) { g_extra_roots = pem_file; }

struct Connection::Impl {
    socket_t s = kBadSocket;   // non-blocking from connect on: every wait is wait_socket's
    bool tls = false;
    bool wsa = false;          // this connection's WSAStartup, undone by close() (Windows counts them)
    int read_timeout_ms = 0;   // for the TLS read callback, which has no timeout argument
#ifdef QUADM_HAVE_MBEDTLS
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt ca;
    bool tls_ready = false;

    static int send_cb(void *ctx, const unsigned char *buf, size_t len) {
        Impl *self = static_cast<Impl *>(ctx);
        const auto n = ::send(self->s, reinterpret_cast<const char *>(buf), int(len), kSendFlags);
        if (n >= 0) return int(n);
        return in_progress(last_error()) ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_SEND_FAILED_COMPAT;
    }
    static int recv_cb(void *ctx, unsigned char *buf, size_t len) {
        Impl *self = static_cast<Impl *>(ctx);
        const int w = wait_socket(self->s, false, self->read_timeout_ms);
        if (w == 0) return MBEDTLS_ERR_SSL_TIMEOUT;
        if (w < 0) return MBEDTLS_ERR_NET_RECV_FAILED_COMPAT;
        const auto n = ::recv(self->s, reinterpret_cast<char *>(buf), int(len), 0);
        if (n > 0) return int(n);
        if (n == 0) return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
        return in_progress(last_error()) ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_RECV_FAILED_COMPAT;
    }
    // Mbed TLS's own net module isn't built; these stand for its error codes.
    static constexpr int MBEDTLS_ERR_NET_SEND_FAILED_COMPAT = -0x004E;
    static constexpr int MBEDTLS_ERR_NET_RECV_FAILED_COMPAT = -0x004C;
#endif
};

Connection::Connection() : impl_(new Impl) {}
Connection::~Connection() { close(); }

bool tls_available() {
#ifdef QUADM_HAVE_MBEDTLS
    return true;
#else
    return false;
#endif
}

bool Connection::is_open() const { return impl_->s != kBadSocket; }

// (netconn.h) Each address the name resolves to is tried in turn, with a non-blocking connect
// so the timeout holds.
bool Connection::open(const std::string &host, int port, bool tls, int timeout_ms, std::string &error) {
    close();
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        error = "WSAStartup failed";
        return false;
    }
    impl_->wsa = true;
#endif
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    const std::string port_text = std::to_string(port);
    if (getaddrinfo(host.c_str(), port_text.c_str(), &hints, &res) != 0 || !res) {
        error = "can't find " + host;
        close();
        return false;
    }
    error = "can't reach " + host + ":" + port_text;
    for (addrinfo *a = res; a && impl_->s == kBadSocket; a = a->ai_next) {
        socket_t s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == kBadSocket) continue;
        set_blocking(s, false);
        if (::connect(s, a->ai_addr, int(a->ai_addrlen)) != 0 && !in_progress(last_error())) {
            close_socket(s);
            continue;
        }
        if (wait_socket(s, true, timeout_ms) != 1) {
            close_socket(s);
            error = "timed out reaching " + host + ":" + port_text;
            continue;
        }
        int so_error = 0;
        socklen_t len = sizeof so_error;
        getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&so_error), &len);
        if (so_error != 0) {
            close_socket(s);
            error = "connection refused by " + host + ":" + port_text;
            continue;
        }
        int one = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&one), sizeof one);
        impl_->s = s;
    }
    freeaddrinfo(res);
    if (impl_->s == kBadSocket) {
        close();
        return false;
    }
    error.clear();
    impl_->tls = tls;
    if (!tls) return true;
#ifndef QUADM_HAVE_MBEDTLS
    error = "this build has no TLS (Mbed TLS not found at build time)";
    close();
    return false;
#else
    Impl &m = *impl_;
    // Mbed TLS 4's crypto (TF-PSA-Crypto) needs this once per process; later calls do nothing.
    // It seeds its random generator from the system's, so there is no DRBG to set up here.
    if (psa_crypto_init() != PSA_SUCCESS) {
        error = "TLS: crypto init failed";
        close();
        return false;
    }
    mbedtls_ssl_init(&m.ssl);
    mbedtls_ssl_config_init(&m.conf);
    mbedtls_x509_crt_init(&m.ca);
    m.tls_ready = true;
    int roots = load_system_roots(&m.ca);
    if (!g_extra_roots.empty() && mbedtls_x509_crt_parse_file(&m.ca, g_extra_roots.c_str()) >= 0) ++roots;
    if (roots == 0) {
        error = "TLS: no trusted root certificates found on this system";
        close();
        return false;
    }
    int r = mbedtls_ssl_config_defaults(&m.conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                        MBEDTLS_SSL_PRESET_DEFAULT);
    if (r == 0) {
        mbedtls_ssl_conf_authmode(&m.conf, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&m.conf, &m.ca, nullptr);
        r = mbedtls_ssl_setup(&m.ssl, &m.conf);
    }
    if (r == 0) r = mbedtls_ssl_set_hostname(&m.ssl, host.c_str());
    if (r != 0) {
        error = "TLS setup: " + tls_error(r);
        close();
        return false;
    }
    mbedtls_ssl_set_bio(&m.ssl, &m, Impl::send_cb, Impl::recv_cb, nullptr);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    m.read_timeout_ms = timeout_ms;
    while ((r = mbedtls_ssl_handshake(&m.ssl)) != 0) {
        if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) break;
        if (std::chrono::steady_clock::now() > deadline) {
            r = MBEDTLS_ERR_SSL_TIMEOUT;
            break;
        }
        wait_socket(m.s, r == MBEDTLS_ERR_SSL_WANT_WRITE, 100);   // short: the deadline is checked above
    }
    if (r != 0) {
        // a certificate that didn't verify says why; -1 means verification never ran (the
        // handshake failed before it), so the handshake's own error is the reason
        const uint32_t flags = mbedtls_ssl_get_verify_result(&m.ssl);
        if (flags != 0 && flags != uint32_t(-1)) {
            char why[256];
            mbedtls_x509_crt_verify_info(why, sizeof why, "", flags);
            std::string w = why;
            while (!w.empty() && (w.back() == '\n' || w.back() == ' ')) w.pop_back();
            error = "TLS: " + host + "'s certificate isn't trusted (" + w + ")";
        } else {
            error = "TLS handshake with " + host + " failed: " + tls_error(r);
        }
        close();
        return false;
    }
    return true;
#endif
}

void Connection::close() {
#ifdef QUADM_HAVE_MBEDTLS
    Impl &m = *impl_;
    if (m.tls_ready) {
        // tell the server the session ends (best effort: a dead connection just fails this)
        if (m.s != kBadSocket) mbedtls_ssl_close_notify(&m.ssl);
        mbedtls_ssl_free(&m.ssl);
        mbedtls_ssl_config_free(&m.conf);
        mbedtls_x509_crt_free(&m.ca);
        m.tls_ready = false;
    }
#endif
    if (impl_->s != kBadSocket) close_socket(impl_->s);
    impl_->s = kBadSocket;
#ifdef _WIN32
    if (impl_->wsa) WSACleanup();
#endif
    impl_->wsa = false;
}

// (netconn.h)
bool Connection::write(const void *data, size_t size, std::string &error) {
    const auto *p = static_cast<const unsigned char *>(data);
    size_t done = 0;
    while (done < size) {
        if (impl_->s == kBadSocket) {
            error = "not connected";
            return false;
        }
#ifdef QUADM_HAVE_MBEDTLS
        if (impl_->tls) {
            const int r = mbedtls_ssl_write(&impl_->ssl, p + done, size - done);
            if (r > 0) {
                done += size_t(r);
                continue;
            }
            if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
                wait_socket(impl_->s, r == MBEDTLS_ERR_SSL_WANT_WRITE, 100);
                continue;
            }
            error = "TLS write: " + tls_error(r);
            return false;
        }
#endif
        const auto n = ::send(impl_->s, reinterpret_cast<const char *>(p + done), int(size - done), kSendFlags);
        if (n > 0) {
            done += size_t(n);
            continue;
        }
        if (n < 0 && in_progress(last_error())) {
            wait_socket(impl_->s, true, 100);
            continue;
        }
        error = "connection lost (send)";
        return false;
    }
    return true;
}

// (netconn.h)
long Connection::read(void *data, size_t size, int timeout_ms, std::string &error) {
    if (impl_->s == kBadSocket) {
        error = "not connected";
        return -1;
    }
#ifdef QUADM_HAVE_MBEDTLS
    if (impl_->tls) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        for (;;) {
            impl_->read_timeout_ms = std::max<int>(0, int(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                              deadline - std::chrono::steady_clock::now()).count()));
            const int r = mbedtls_ssl_read(&impl_->ssl, static_cast<unsigned char *>(data), size);
            if (r > 0) return r;
            if (r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
                error = "the server closed the connection";
                return -1;
            }
            if (r == MBEDTLS_ERR_SSL_TIMEOUT) return 0;
            // TLS 1.3 servers send session tickets after the handshake: not data, read on
            if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE ||
                r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
                if (std::chrono::steady_clock::now() > deadline) return 0;
                continue;
            }
            error = "TLS read: " + tls_error(r);
            return -1;
        }
    }
#endif
    const int w = wait_socket(impl_->s, false, timeout_ms);
    if (w == 0) return 0;
    if (w < 0) {
        error = "connection lost";
        return -1;
    }
    const auto n = ::recv(impl_->s, static_cast<char *>(data), int(size), 0);
    if (n > 0) return long(n);
    if (n < 0 && in_progress(last_error())) return 0;
    error = n == 0 ? "the server closed the connection" : "connection lost";
    return -1;
}

}  // namespace quadm::net
