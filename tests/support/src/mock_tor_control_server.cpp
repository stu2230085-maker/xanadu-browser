#include <xanadu/test_support/mock_tor_control_server.hpp>

#include <xanadu/foundation/crypto_sha256.hpp>

#include <array>
#include <cstring>
#include <fstream>
#include <random>
#include <string_view>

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

constexpr std::string_view kServerHashKey =
    "Tor safe cookie authentication server-to-controller hash";
constexpr std::string_view kClientHashKey =
    "Tor safe cookie authentication controller-to-server hash";

void close_sock(std::intptr_t s) noexcept {
    if (s < 0) return;
#if defined(_WIN32)
    ::closesocket(static_cast<SOCKET>(s));
#else
    ::close(static_cast<int>(s));
#endif
}

bool send_str(std::intptr_t s, std::string_view data) {
    std::size_t off = 0;
    while (off < data.size()) {
#if defined(_WIN32)
        const int n = ::send(
            static_cast<SOCKET>(s), data.data() + off, static_cast<int>(data.size() - off), 0);
#else
        const ssize_t n = ::send(static_cast<int>(s), data.data() + off, data.size() - off, 0);
#endif
        if (n <= 0) return false;
        off += static_cast<std::size_t>(n);
    }
    return true;
}

bool recv_line(std::intptr_t s, std::string& buf, std::string& out_line) {
    while (true) {
        const auto pos = buf.find('\n');
        if (pos != std::string::npos) {
            out_line = buf.substr(0, pos);
            buf.erase(0, pos + 1);
            if (!out_line.empty() && out_line.back() == '\r') out_line.pop_back();
            return true;
        }
        std::array<char, 1024> tmp{};
#if defined(_WIN32)
        const int n = ::recv(static_cast<SOCKET>(s), tmp.data(), static_cast<int>(tmp.size()), 0);
#else
        const ssize_t n = ::recv(static_cast<int>(s), tmp.data(), tmp.size(), 0);
#endif
        if (n <= 0) return false;
        buf.append(tmp.data(), static_cast<std::size_t>(n));
    }
}

} // namespace

MockTorControlServer::MockTorControlServer(bool tamper_server_hash)
    : tamper_server_hash_(tamper_server_hash) {
#if defined(_WIN32)
    WSADATA data{};
    (void)WSAStartup(MAKEWORD(2, 2), &data);
#endif

    // Generate deterministic-size 32-byte random cookie and write to temp file.
    std::array<std::uint8_t, 32> cookie{};
    (void)foundation::crypto::secure_random_bytes(cookie);
    cookie_bytes_.assign(reinterpret_cast<const char*>(cookie.data()), cookie.size());

    std::random_device rd;
    cookie_path_ = std::filesystem::temp_directory_path() /
                   ("xanadu_mock_tor_cookie_" + std::to_string(rd()) + ".authcookie");
    {
        std::ofstream ofs(cookie_path_, std::ios::binary | std::ios::trunc);
        ofs.write(cookie_bytes_.data(), static_cast<std::streamsize>(cookie_bytes_.size()));
    }

#if defined(_WIN32)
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
    addr.sin_port = 0; // Ephemeral OS-assigned port

#if defined(_WIN32)
    if (::bind(static_cast<SOCKET>(listen_sock_), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(static_cast<SOCKET>(listen_sock_), 8) != 0) {
        close_sock(listen_sock_);
        listen_sock_ = -1;
        return;
    }
    int addr_len = sizeof(addr);
    ::getsockname(static_cast<SOCKET>(listen_sock_), reinterpret_cast<sockaddr*>(&addr), &addr_len);
#else
    if (::bind(static_cast<int>(listen_sock_), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(static_cast<int>(listen_sock_), 8) != 0) {
        close_sock(listen_sock_);
        listen_sock_ = -1;
        return;
    }
    socklen_t addr_len = sizeof(addr);
    ::getsockname(static_cast<int>(listen_sock_), reinterpret_cast<sockaddr*>(&addr), &addr_len);
#endif
    port_ = ntohs(addr.sin_port);

    running_.store(true);
    server_thread_ = std::thread(&MockTorControlServer::run_loop, this);
}

MockTorControlServer::~MockTorControlServer() {
    stop();
    std::error_code ec;
    if (!cookie_path_.empty()) {
        std::filesystem::remove(cookie_path_, ec);
    }
}

void MockTorControlServer::stop() {
    if (!running_.exchange(false)) return;
    close_sock(listen_sock_);
    listen_sock_ = -1;
    if (server_thread_.joinable()) {
        server_thread_.join();
    }
}

void MockTorControlServer::run_loop() {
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

void MockTorControlServer::handle_client(std::intptr_t client_sock) {
    std::string buf;
    std::string line;
    bool authed = false;
    std::array<std::uint8_t, 32> expected_client_hash{};
    bool has_challenge = false;

    while (recv_line(client_sock, buf, line)) {
        if (line.rfind("PROTOCOLINFO", 0) == 0) {
            std::string escaped_path;
            for (char ch : cookie_path_.string()) {
                if (ch == '\\' || ch == '"') escaped_path.push_back('\\');
                escaped_path.push_back(ch);
            }
            const std::string resp =
                "250-PROTOCOLINFO 1\r\n"
                "250-AUTH METHODS=SAFECOOKIE COOKIEFILE=\"" + escaped_path + "\"\r\n"
                "250-VERSION Tor=\"0.4.8.12-mock\"\r\n"
                "250 OK\r\n";
            if (!send_str(client_sock, resp)) break;
        } else if (line.rfind("AUTHCHALLENGE SAFECOOKIE ", 0) == 0) {
            const std::string_view hex = std::string_view(line).substr(25);
            const auto client_nonce = foundation::crypto::from_hex(hex);
            if (!client_nonce || client_nonce->size() != 32) {
                (void)send_str(client_sock, "513 Syntax error in client nonce\r\n");
                continue;
            }
            std::array<std::uint8_t, 32> server_nonce{};
            (void)foundation::crypto::secure_random_bytes(server_nonce);

            std::array<std::uint8_t, 96> transcript{};
            std::memcpy(transcript.data(), cookie_bytes_.data(), 32);
            std::memcpy(transcript.data() + 32, client_nonce->data(), 32);
            std::memcpy(transcript.data() + 64, server_nonce.data(), 32);

            auto server_hash = foundation::crypto::hmac_sha256(kServerHashKey, transcript);
            if (tamper_server_hash_) {
                server_hash[0] ^= 0xFFU; // Simulate MITM / wrong server hash
            }
            expected_client_hash = foundation::crypto::hmac_sha256(kClientHashKey, transcript);
            has_challenge = true;

            const std::string resp =
                "250 AUTHCHALLENGE SERVERHASH=" + foundation::crypto::to_hex_upper(server_hash) +
                " SERVERNONCE=" + foundation::crypto::to_hex_upper(server_nonce) + "\r\n";
            if (!send_str(client_sock, resp)) break;
        } else if (line.rfind("AUTHENTICATE ", 0) == 0) {
            auth_attempts_.fetch_add(1);
            const auto provided = foundation::crypto::from_hex(std::string_view(line).substr(13));
            if (has_challenge && provided && provided->size() == 32 &&
                foundation::crypto::constant_time_equal(expected_client_hash, *provided)) {
                authed = true;
                auth_successes_.fetch_add(1);
                (void)send_str(client_sock, "250 OK\r\n");
            } else {
                (void)send_str(client_sock, "515 Authentication failed\r\n");
            }
        } else if (line == "SIGNAL NEWNYM") {
            if (!authed) {
                (void)send_str(client_sock, "514 Authentication required\r\n");
            } else {
                newnym_count_.fetch_add(1);
                (void)send_str(client_sock, "250 OK\r\n");
            }
        } else if (line == "GETINFO status/bootstrap-phase") {
            if (!authed) {
                (void)send_str(client_sock, "514 Authentication required\r\n");
            } else {
                (void)send_str(
                    client_sock,
                    "250-status/bootstrap-phase=NOTICE BOOTSTRAP PROGRESS=100 TAG=done "
                    "SUMMARY=\"Done\"\r\n"
                    "250 OK\r\n");
            }
        } else if (line == "GETINFO circuit-status") {
            if (!authed) {
                (void)send_str(client_sock, "514 Authentication required\r\n");
            } else {
                (void)send_str(
                    client_sock,
                    "250+circuit-status=\r\n"
                    "1 BUILT $AAAA~Guard1,$BBBB~Middle1,$CCCC~Exit1 PURPOSE=GENERAL\r\n"
                    "2 BUILT $DDDD~Guard2,$EEEE~Middle2,$FFFF~Exit2 PURPOSE=HS_CLIENT_REND\r\n"
                    ".\r\n"
                    "250 OK\r\n");
            }
        } else if (line == "QUIT") {
            (void)send_str(client_sock, "250 closing connection\r\n");
            break;
        } else {
            (void)send_str(client_sock, "510 Unrecognized command\r\n");
        }
    }

    close_sock(client_sock);
}

} // namespace xanadu::test_support
