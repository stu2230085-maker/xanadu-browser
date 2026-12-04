#include <xanadu/test_support/mock_socks5_server.hpp>

#include <array>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace xanadu::test_support {

namespace {

void close_sock(std::intptr_t s) noexcept {
    if (s < 0) return;
#if defined(_WIN32)
    ::closesocket(static_cast<SOCKET>(s));
#else
    ::close(static_cast<int>(s));
#endif
}

bool recv_exact(std::intptr_t s, void* dst, std::size_t len) {
    auto* p = static_cast<std::uint8_t*>(dst);
    std::size_t got = 0;
    while (got < len) {
#if defined(_WIN32)
        const int n = ::recv(
            static_cast<SOCKET>(s),
            reinterpret_cast<char*>(p + got),
            static_cast<int>(len - got),
            0);
#else
        const ssize_t n = ::recv(static_cast<int>(s), p + got, len - got, 0);
#endif
        if (n <= 0) return false;
        got += static_cast<std::size_t>(n);
    }
    return true;
}

bool send_all_bytes(std::intptr_t s, const void* src, std::size_t len) {
    const auto* p = static_cast<const std::uint8_t*>(src);
    std::size_t sent = 0;
    while (sent < len) {
#if defined(_WIN32)
        const int n = ::send(
            static_cast<SOCKET>(s),
            reinterpret_cast<const char*>(p + sent),
            static_cast<int>(len - sent),
            0);
#else
        const ssize_t n = ::send(static_cast<int>(s), p + sent, len - sent, 0);
#endif
        if (n <= 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

} // namespace

MockSocks5Server::MockSocks5Server() {
#if defined(_WIN32)
    WSADATA data{};
    (void)WSAStartup(MAKEWORD(2, 2), &data);
    const SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    listen_sock_ = (s == INVALID_SOCKET) ? -1 : static_cast<std::intptr_t>(s);
#else
    listen_sock_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
    if (listen_sock_ < 0) return;

    int opt = 1;
#if defined(_WIN32)
    ::setsockopt(static_cast<SOCKET>(listen_sock_), SOL_SOCKET, SO_REUSEADDR,
                 reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
    ::setsockopt(static_cast<int>(listen_sock_), SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;

#if defined(_WIN32)
    if (::bind(static_cast<SOCKET>(listen_sock_), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(static_cast<SOCKET>(listen_sock_), 16) != 0) {
        close_sock(listen_sock_);
        listen_sock_ = -1;
        return;
    }
    int addr_len = sizeof(addr);
    ::getsockname(static_cast<SOCKET>(listen_sock_), reinterpret_cast<sockaddr*>(&addr), &addr_len);
#else
    if (::bind(static_cast<int>(listen_sock_), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(static_cast<int>(listen_sock_), 16) != 0) {
        close_sock(listen_sock_);
        listen_sock_ = -1;
        return;
    }
    socklen_t addr_len = sizeof(addr);
    ::getsockname(static_cast<int>(listen_sock_), reinterpret_cast<sockaddr*>(&addr), &addr_len);
#endif
    port_ = ntohs(addr.sin_port);
    running_.store(true);
    server_thread_ = std::thread(&MockSocks5Server::run_loop, this);
}

MockSocks5Server::~MockSocks5Server() {
    stop();
}

void MockSocks5Server::set_response_for_host(std::string host, std::string raw_http_response) {
    std::lock_guard lock(mutex_);
    host_responses_[std::move(host)] = std::move(raw_http_response);
}

std::vector<RecordedSocks5Request> MockSocks5Server::recorded_requests() const {
    std::lock_guard lock(mutex_);
    return recorded_;
}

void MockSocks5Server::clear_recorded_requests() {
    std::lock_guard lock(mutex_);
    recorded_.clear();
}

void MockSocks5Server::stop() {
    if (!running_.exchange(false)) return;
    close_sock(listen_sock_);
    listen_sock_ = -1;
    if (server_thread_.joinable()) {
        server_thread_.join();
    }
}

void MockSocks5Server::run_loop() {
    while (running_.load()) {
#if defined(_WIN32)
        WSAPOLLFD pfd{};
        pfd.fd = static_cast<SOCKET>(listen_sock_);
        pfd.events = POLLIN;
        if (::WSAPoll(&pfd, 1, 50) <= 0) continue;
        SOCKET cs = ::accept(static_cast<SOCKET>(listen_sock_), nullptr, nullptr);
        if (cs == INVALID_SOCKET) continue;
        handle_client(static_cast<std::intptr_t>(cs));
#else
        struct pollfd pfd{};
        pfd.fd = static_cast<int>(listen_sock_);
        pfd.events = POLLIN;
        if (::poll(&pfd, 1, 50) <= 0) continue;
        const int cs = ::accept(static_cast<int>(listen_sock_), nullptr, nullptr);
        if (cs < 0) continue;
        handle_client(cs);
#endif
    }
}

void MockSocks5Server::handle_client(std::intptr_t client_sock) {
    RecordedSocks5Request rec;

    // 1. SOCKS5 Greeting: [VER=0x05, NMETHODS, METHODS...]
    std::uint8_t greet[2]{};
    if (!recv_exact(client_sock, greet, 2) || greet[0] != 0x05) {
        close_sock(client_sock);
        return;
    }
    std::vector<std::uint8_t> methods(greet[1]);
    if (!methods.empty() && !recv_exact(client_sock, methods.data(), methods.size())) {
        close_sock(client_sock);
        return;
    }

    bool supports_userpass = false;
    for (std::uint8_t m : methods) {
        if (m == 0x02) supports_userpass = true;
    }

    const std::uint8_t chosen_method = supports_userpass ? 0x02 : 0x00;
    const std::uint8_t method_reply[2] = {0x05, chosen_method};
    if (!send_all_bytes(client_sock, method_reply, 2)) {
        close_sock(client_sock);
        return;
    }

    // 2. RFC 1929 Username/Password sub-negotiation
    if (chosen_method == 0x02) {
        std::uint8_t auth_hdr[2]{};
        if (!recv_exact(client_sock, auth_hdr, 2) || auth_hdr[0] != 0x01) {
            close_sock(client_sock);
            return;
        }
        rec.username.resize(auth_hdr[1]);
        if (auth_hdr[1] > 0 && !recv_exact(client_sock, rec.username.data(), auth_hdr[1])) {
            close_sock(client_sock);
            return;
        }
        std::uint8_t plen = 0;
        if (!recv_exact(client_sock, &plen, 1)) {
            close_sock(client_sock);
            return;
        }
        rec.password.resize(plen);
        if (plen > 0 && !recv_exact(client_sock, rec.password.data(), plen)) {
            close_sock(client_sock);
            return;
        }
        const std::uint8_t auth_ok[2] = {0x01, 0x00};
        if (!send_all_bytes(client_sock, auth_ok, 2)) {
            close_sock(client_sock);
            return;
        }
    }

    // 3. SOCKS5 CONNECT request: [VER=0x05, CMD=0x01, RSV=0x00, ATYP, DST.ADDR, DST.PORT]
    std::uint8_t req_hdr[4]{};
    if (!recv_exact(client_sock, req_hdr, 4) || req_hdr[0] != 0x05) {
        close_sock(client_sock);
        return;
    }
    rec.atyp = req_hdr[3];

    if (rec.atyp == 0x03) {
        std::uint8_t dlen = 0;
        if (!recv_exact(client_sock, &dlen, 1)) {
            close_sock(client_sock);
            return;
        }
        rec.target_host.resize(dlen);
        if (dlen > 0 && !recv_exact(client_sock, rec.target_host.data(), dlen)) {
            close_sock(client_sock);
            return;
        }
    } else if (rec.atyp == 0x01) {
        std::uint8_t ip4[4]{};
        if (!recv_exact(client_sock, ip4, 4)) {
            close_sock(client_sock);
            return;
        }
        rec.target_host = std::to_string(ip4[0]) + "." + std::to_string(ip4[1]) + "." +
                          std::to_string(ip4[2]) + "." + std::to_string(ip4[3]);
    } else if (rec.atyp == 0x04) {
        std::uint8_t ip6[16]{};
        if (!recv_exact(client_sock, ip6, 16)) {
            close_sock(client_sock);
            return;
        }
        rec.target_host = "::1";
    } else {
        close_sock(client_sock);
        return;
    }

    std::uint8_t port_bytes[2]{};
    if (!recv_exact(client_sock, port_bytes, 2)) {
        close_sock(client_sock);
        return;
    }
    rec.target_port = static_cast<std::uint16_t>((static_cast<std::uint16_t>(port_bytes[0]) << 8) | port_bytes[1]);

    // Reply: succeeded
    const std::uint8_t connect_ok[10] = {0x05, 0x00, 0x00, 0x01, 127, 0, 0, 1, 0, 0};
    if (!send_all_bytes(client_sock, connect_ok, sizeof(connect_ok))) {
        close_sock(client_sock);
        return;
    }

    // 4. Read HTTP request headers up to \r\n\r\n
    std::string http_req;
    std::array<char, 2048> chunk{};
    while (http_req.find("\r\n\r\n") == std::string::npos && http_req.size() < 16384) {
#if defined(_WIN32)
        const int n = ::recv(static_cast<SOCKET>(client_sock), chunk.data(), static_cast<int>(chunk.size()), 0);
#else
        const ssize_t n = ::recv(static_cast<int>(client_sock), chunk.data(), chunk.size(), 0);
#endif
        if (n <= 0) break;
        http_req.append(chunk.data(), static_cast<std::size_t>(n));
    }
    rec.raw_http_request = http_req;

    std::string response =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Connection: close\r\n"
        "Content-Length: 42\r\n\r\n"
        "<html><body><h1>Mock Tor</h1></body></html>";

    {
        std::lock_guard lock(mutex_);
        if (auto it = host_responses_.find(rec.target_host); it != host_responses_.end()) {
            response = it->second;
        }
        recorded_.push_back(std::move(rec));
    }

    (void)send_all_bytes(client_sock, response.data(), response.size());
    close_sock(client_sock);
}

} // namespace xanadu::test_support
