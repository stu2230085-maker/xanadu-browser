#include <xanadu/privacy/tor_control_client.hpp>

#include <xanadu/foundation/crypto_sha256.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace xanadu::privacy {

namespace {

constexpr std::intptr_t kInvalidSocket = -1;

constexpr std::string_view kServerHashKey =
    "Tor safe cookie authentication server-to-controller hash";
constexpr std::string_view kClientHashKey =
    "Tor safe cookie authentication controller-to-server hash";

#if defined(_WIN32)
struct WsaGuard {
    WsaGuard() {
        WSADATA data{};
        (void)WSAStartup(MAKEWORD(2, 2), &data);
    }
};
void ensure_wsa() {
    static WsaGuard guard;
}
using NativeSocket = SOCKET;

void close_native_socket(std::intptr_t s) noexcept {
    if (s != kInvalidSocket) {
        ::closesocket(static_cast<NativeSocket>(s));
    }
}

bool set_nonblocking(std::intptr_t s, bool nb) noexcept {
    u_long mode = nb ? 1UL : 0UL;
    return ::ioctlsocket(static_cast<NativeSocket>(s), FIONBIO, &mode) == 0;
}

int poll_socket(std::intptr_t s, bool want_write, int timeout_ms) noexcept {
    WSAPOLLFD pfd{};
    pfd.fd = static_cast<NativeSocket>(s);
    pfd.events = want_write ? POLLOUT : POLLIN;
    return ::WSAPoll(&pfd, 1, timeout_ms);
}

// On Windows, WSAPoll does not report failed non-blocking connect() promptly (waits full timeout).
// Use select() with both writefds and exceptfds so WSAECONNREFUSED returns immediately.
int poll_connect_socket(std::intptr_t s, int timeout_ms) noexcept {
    fd_set write_fds;
    fd_set except_fds;
    FD_ZERO(&write_fds);
    FD_ZERO(&except_fds);
    const NativeSocket ns = static_cast<NativeSocket>(s);
    FD_SET(ns, &write_fds);
    FD_SET(ns, &except_fds);
    const int clamped_ms = timeout_ms > 0 ? timeout_ms : 0;
    timeval tv{};
    tv.tv_sec = clamped_ms / 1000;
    tv.tv_usec = (clamped_ms % 1000) * 1000;
    return ::select(0, nullptr, &write_fds, &except_fds, &tv);
}

bool last_error_in_progress() noexcept {
    const int err = ::WSAGetLastError();
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
}
#else
void ensure_wsa() {}

void close_native_socket(std::intptr_t s) noexcept {
    if (s != kInvalidSocket) {
        ::close(static_cast<int>(s));
    }
}

bool set_nonblocking(std::intptr_t s, bool nb) noexcept {
    const int fd = static_cast<int>(s);
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    const int next = nb ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
    return ::fcntl(fd, F_SETFL, next) == 0;
}

int poll_socket(std::intptr_t s, bool want_write, int timeout_ms) noexcept {
    struct pollfd pfd{};
    pfd.fd = static_cast<int>(s);
    pfd.events = want_write ? POLLOUT : POLLIN;
    int rc = -1;
    do {
        rc = ::poll(&pfd, 1, timeout_ms);
    } while (rc < 0 && errno == EINTR);
    return rc;
}

int poll_connect_socket(std::intptr_t s, int timeout_ms) noexcept {
    return poll_socket(s, true, timeout_ms);
}

bool last_error_in_progress() noexcept {
    return errno == EINPROGRESS || errno == EWOULDBLOCK || errno == EAGAIN;
}
#endif

std::string unescape_quoted(std::string_view line, std::size_t quote_pos) {
    if (quote_pos >= line.size() || line[quote_pos] != '"') return {};
    std::string out;
    bool escaped = false;
    for (std::size_t i = quote_pos + 1; i < line.size(); ++i) {
        const char ch = line[i];
        if (escaped) {
            out.push_back(ch);
            escaped = false;
        } else if (ch == '\\') {
            escaped = true;
        } else if (ch == '"') {
            break;
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::string extract_token_value(std::string_view line, std::string_view key) {
    const auto pos = line.find(key);
    if (pos == std::string_view::npos) return {};
    const std::size_t val_start = pos + key.size();
    if (val_start >= line.size()) return {};
    if (line[val_start] == '"') {
        return unescape_quoted(line, val_start);
    }
    std::size_t end = val_start;
    while (end < line.size() && !std::isspace(static_cast<unsigned char>(line[end]))) {
        ++end;
    }
    return std::string(line.substr(val_start, end - val_start));
}

} // namespace

TorControlClient::TorControlClient(TorControlConfig config) : config_(std::move(config)) {}

TorControlClient::~TorControlClient() {
    close();
}

TorControlClient::TorControlClient(TorControlClient&& other) noexcept
    : config_(std::move(other.config_)),
      sock_(other.sock_),
      authenticated_(other.authenticated_),
      read_buffer_(std::move(other.read_buffer_)),
      last_newnym_(other.last_newnym_) {
    other.sock_ = kInvalidSocket;
    other.authenticated_ = false;
}

TorControlClient& TorControlClient::operator=(TorControlClient&& other) noexcept {
    if (this != &other) {
        close();
        config_ = std::move(other.config_);
        sock_ = other.sock_;
        authenticated_ = other.authenticated_;
        read_buffer_ = std::move(other.read_buffer_);
        last_newnym_ = other.last_newnym_;
        other.sock_ = kInvalidSocket;
        other.authenticated_ = false;
    }
    return *this;
}

void TorControlClient::close() noexcept {
    if (sock_ != kInvalidSocket) {
        if (authenticated_) {
            // Best-effort single non-blocking QUIT so close()/destructor never stalls on a dead peer.
            constexpr std::string_view kQuit = "QUIT\r\n";
#if defined(_WIN32)
            (void)::send(static_cast<SOCKET>(sock_), kQuit.data(), static_cast<int>(kQuit.size()), 0);
#elif defined(MSG_NOSIGNAL)
            (void)::send(static_cast<int>(sock_), kQuit.data(), kQuit.size(), MSG_NOSIGNAL);
#else
            (void)::send(static_cast<int>(sock_), kQuit.data(), kQuit.size(), 0);
#endif
        }
        close_native_socket(sock_);
        sock_ = kInvalidSocket;
    }
    authenticated_ = false;
    read_buffer_.clear();
}

Result<std::monostate, TorControlError> TorControlClient::open_socket() {
    close();
    ensure_wsa();

    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    const std::string port_str = std::to_string(config_.port);
    struct addrinfo* res = nullptr;
    if (::getaddrinfo(config_.host.c_str(), port_str.c_str(), &hints, &res) != 0 || !res) {
        return make_err(TorControlError::ConnectFailed);
    }

    std::intptr_t s = kInvalidSocket;
    bool connected = false;
    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
#if defined(_WIN32)
        const SOCKET raw = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (raw == INVALID_SOCKET) continue;
        s = static_cast<std::intptr_t>(raw);
#else
        const int raw = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (raw < 0) continue;
        s = static_cast<std::intptr_t>(raw);
#endif
        set_nonblocking(s, true);

#if defined(_WIN32)
        const int rc = ::connect(static_cast<SOCKET>(s), p->ai_addr, static_cast<int>(p->ai_addrlen));
#else
        const int rc = ::connect(static_cast<int>(s), p->ai_addr, p->ai_addrlen);
#endif
        if (rc == 0) {
            connected = true;
            break;
        }
        if (last_error_in_progress()) {
            const int prc = poll_connect_socket(s, config_.timeout_ms);
            if (prc > 0) {
                int so_err = 0;
#if defined(_WIN32)
                int len = static_cast<int>(sizeof(so_err));
                if (::getsockopt(static_cast<SOCKET>(s), SOL_SOCKET, SO_ERROR,
                                 reinterpret_cast<char*>(&so_err), &len) == 0 &&
                    so_err == 0) {
                    connected = true;
                    break;
                }
#else
                socklen_t len = sizeof(so_err);
                if (::getsockopt(static_cast<int>(s), SOL_SOCKET, SO_ERROR, &so_err, &len) == 0 &&
                    so_err == 0) {
                    connected = true;
                    break;
                }
#endif
            }
        }
        close_native_socket(s);
        s = kInvalidSocket;
    }

    ::freeaddrinfo(res);
    if (!connected || s == kInvalidSocket) {
        return make_err(TorControlError::ConnectFailed);
    }

    sock_ = s;
    return std::monostate{};
}

Result<std::monostate, TorControlError> TorControlClient::send_all(std::string_view data) {
    if (sock_ == kInvalidSocket) {
        return make_err(TorControlError::ConnectFailed);
    }
    std::size_t sent_total = 0;
    while (sent_total < data.size()) {
        const int prc = poll_socket(sock_, true, config_.timeout_ms);
        if (prc == 0) {
            return make_err(TorControlError::Timeout);
        }
        if (prc < 0) {
            return make_err(TorControlError::ConnectFailed);
        }
#if defined(_WIN32)
        const int n = ::send(
            static_cast<SOCKET>(sock_),
            data.data() + sent_total,
            static_cast<int>(data.size() - sent_total),
            0);
#elif defined(MSG_NOSIGNAL)
        const ssize_t n = ::send(
            static_cast<int>(sock_),
            data.data() + sent_total,
            data.size() - sent_total,
            MSG_NOSIGNAL);
#else
        const ssize_t n = ::send(
            static_cast<int>(sock_),
            data.data() + sent_total,
            data.size() - sent_total,
            0);
#endif
        if (n <= 0) {
            return make_err(TorControlError::ConnectFailed);
        }
        sent_total += static_cast<std::size_t>(n);
    }
    return std::monostate{};
}

Result<std::string, TorControlError> TorControlClient::read_line() {
    while (true) {
        const auto nl = read_buffer_.find('\n');
        if (nl != std::string::npos) {
            std::string line = read_buffer_.substr(0, nl);
            read_buffer_.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            return line;
        }

        const int prc = poll_socket(sock_, false, config_.timeout_ms);
        if (prc == 0) {
            return make_err(TorControlError::Timeout);
        }
        if (prc < 0) {
            return make_err(TorControlError::ConnectFailed);
        }

        std::array<char, 2048> chunk{};
#if defined(_WIN32)
        const int n = ::recv(
            static_cast<SOCKET>(sock_), chunk.data(), static_cast<int>(chunk.size()), 0);
#else
        const ssize_t n = ::recv(static_cast<int>(sock_), chunk.data(), chunk.size(), 0);
#endif
        if (n <= 0) {
            return make_err(TorControlError::ConnectFailed);
        }
        read_buffer_.append(chunk.data(), static_cast<std::size_t>(n));
    }
}

Result<std::vector<std::string>, TorControlError> TorControlClient::read_reply() {
    std::vector<std::string> lines;
    while (true) {
        auto line_res = read_line();
        if (line_res.is_err()) {
            return make_err(line_res.error());
        }
        std::string line = std::move(line_res.value());
        if (line.size() < 4 || !std::isdigit(static_cast<unsigned char>(line[0])) ||
            !std::isdigit(static_cast<unsigned char>(line[1])) ||
            !std::isdigit(static_cast<unsigned char>(line[2]))) {
            return make_err(TorControlError::ProtocolError);
        }
        const char sep = line[3];
        lines.push_back(std::move(line));
        if (sep == '+') {
            while (true) {
                auto data_line = read_line();
                if (data_line.is_err()) {
                    return make_err(data_line.error());
                }
                if (data_line.value() == ".") {
                    break;
                }
                lines.push_back(std::move(data_line.value()));
            }
        } else if (sep == ' ') {
            break;
        } else if (sep != '-') {
            return make_err(TorControlError::ProtocolError);
        }
    }
    return lines;
}

Result<TorControlClient::ProtocolInfo, TorControlError> TorControlClient::query_protocol_info() {
    auto send_res = send_all("PROTOCOLINFO 1\r\n");
    if (send_res.is_err()) {
        return make_err(send_res.error());
    }
    auto reply_res = read_reply();
    if (reply_res.is_err()) {
        return make_err(reply_res.error());
    }

    const auto& lines = reply_res.value();
    if (lines.empty() || lines.back().rfind("250 ", 0) != 0) {
        return make_err(TorControlError::ProtocolError);
    }

    ProtocolInfo info;
    for (const auto& line : lines) {
        if (line.rfind("250-AUTH ", 0) == 0 || line.rfind("250 AUTH ", 0) == 0) {
            const auto methods = extract_token_value(line, "METHODS=");
            if (methods.find("SAFECOOKIE") != std::string::npos) info.supports_safecookie = true;
            if (methods.find("COOKIE") != std::string::npos) info.supports_cookie = true;
            if (methods.find("HASHEDPASSWORD") != std::string::npos) {
                info.supports_hashed_password = true;
            }
            if (methods.find("NULL") != std::string::npos) info.supports_null = true;

            const auto cookie_file = extract_token_value(line, "COOKIEFILE=");
            if (!cookie_file.empty()) {
                info.cookie_file = cookie_file;
            }
        }
    }
    if (!config_.cookie_file_override.empty()) {
        info.cookie_file = config_.cookie_file_override;
    }
    return info;
}

Result<std::monostate, TorControlError> TorControlClient::authenticate_safecookie(
    const std::string& cookie_path) {
    if (cookie_path.empty()) {
        return make_err(TorControlError::CookieReadFailed);
    }
    std::ifstream ifs(cookie_path, std::ios::binary);
    if (!ifs) {
        return make_err(TorControlError::CookieReadFailed);
    }
    std::array<std::uint8_t, 32> cookie{};
    ifs.read(reinterpret_cast<char*>(cookie.data()), static_cast<std::streamsize>(cookie.size()));
    if (ifs.gcount() != static_cast<std::streamsize>(cookie.size())) {
        return make_err(TorControlError::CookieReadFailed);
    }

    std::array<std::uint8_t, 32> client_nonce{};
    if (!foundation::crypto::secure_random_bytes(client_nonce)) {
        return make_err(TorControlError::AuthFailed);
    }

    const std::string challenge_cmd =
        "AUTHCHALLENGE SAFECOOKIE " + foundation::crypto::to_hex_upper(client_nonce) + "\r\n";
    if (auto s = send_all(challenge_cmd); s.is_err()) return s;

    auto reply_res = read_reply();
    if (reply_res.is_err()) {
        return make_err(reply_res.error());
    }
    const auto& lines = reply_res.value();
    if (lines.empty() || lines.back().rfind("250 AUTHCHALLENGE ", 0) != 0) {
        return make_err(TorControlError::AuthFailed);
    }

    const auto server_hash_hex = extract_token_value(lines.back(), "SERVERHASH=");
    const auto server_nonce_hex = extract_token_value(lines.back(), "SERVERNONCE=");
    const auto server_hash = foundation::crypto::from_hex(server_hash_hex);
    const auto server_nonce = foundation::crypto::from_hex(server_nonce_hex);
    if (!server_hash || server_hash->size() != 32 || !server_nonce || server_nonce->size() != 32) {
        return make_err(TorControlError::ProtocolError);
    }

    // Concatenate cookie || client_nonce || server_nonce (96 bytes)
    std::array<std::uint8_t, 96> transcript{};
    std::memcpy(transcript.data(), cookie.data(), 32);
    std::memcpy(transcript.data() + 32, client_nonce.data(), 32);
    std::memcpy(transcript.data() + 64, server_nonce->data(), 32);

    const auto expected_server_hash =
        foundation::crypto::hmac_sha256(kServerHashKey, transcript);
    if (!foundation::crypto::constant_time_equal(expected_server_hash, *server_hash)) {
        close();
        return make_err(TorControlError::ServerHashMismatch);
    }

    const auto client_hash = foundation::crypto::hmac_sha256(kClientHashKey, transcript);
    const std::string auth_cmd =
        "AUTHENTICATE " + foundation::crypto::to_hex_upper(client_hash) + "\r\n";
    if (auto s = send_all(auth_cmd); s.is_err()) return s;

    auto auth_reply = read_reply();
    if (auth_reply.is_err()) {
        return make_err(auth_reply.error());
    }
    if (auth_reply.value().empty() || auth_reply.value().back().rfind("250 ", 0) != 0) {
        return make_err(TorControlError::AuthFailed);
    }

    authenticated_ = true;
    return std::monostate{};
}

Result<std::monostate, TorControlError> TorControlClient::authenticate_password() {
    std::string escaped;
    escaped.reserve(config_.password.size());
    for (char ch : config_.password) {
        if (ch == '\\' || ch == '"') escaped.push_back('\\');
        escaped.push_back(ch);
    }
    if (auto s = send_all("AUTHENTICATE \"" + escaped + "\"\r\n"); s.is_err()) return s;
    auto reply = read_reply();
    if (reply.is_err()) {
        return make_err(reply.error());
    }
    if (reply.value().empty() || reply.value().back().rfind("250 ", 0) != 0) {
        return make_err(TorControlError::AuthFailed);
    }
    authenticated_ = true;
    return std::monostate{};
}

Result<std::monostate, TorControlError> TorControlClient::authenticate_null() {
    if (auto s = send_all("AUTHENTICATE\r\n"); s.is_err()) return s;
    auto reply = read_reply();
    if (reply.is_err()) {
        return make_err(reply.error());
    }
    if (reply.value().empty() || reply.value().back().rfind("250 ", 0) != 0) {
        return make_err(TorControlError::AuthFailed);
    }
    authenticated_ = true;
    return std::monostate{};
}

Result<std::monostate, TorControlError> TorControlClient::connect_and_authenticate() {
    if (auto s = open_socket(); s.is_err()) return s;

    auto info_res = query_protocol_info();
    if (info_res.is_err()) {
        close();
        return make_err(info_res.error());
    }
    const auto& info = info_res.value();

    if (info.supports_safecookie && !info.cookie_file.empty()) {
        return authenticate_safecookie(info.cookie_file);
    }
    if (info.supports_hashed_password && !config_.password.empty()) {
        return authenticate_password();
    }
    if (info.supports_null) {
        return authenticate_null();
    }

    close();
    return make_err(TorControlError::AuthFailed);
}

int TorControlClient::seconds_until_newnym_ready() const noexcept {
    if (!last_newnym_.has_value()) return 0;
    const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::steady_clock::now() - *last_newnym_).count();
    if (elapsed >= 10) return 0;
    return static_cast<int>(10 - elapsed);
}

Result<std::monostate, TorControlError> TorControlClient::signal_newnym(bool respect_cooldown) {
    if (!is_connected()) {
        return make_err(TorControlError::AuthFailed);
    }
    if (respect_cooldown && seconds_until_newnym_ready() > 0) {
        return make_err(TorControlError::RateLimited);
    }

    if (auto s = send_all("SIGNAL NEWNYM\r\n"); s.is_err()) return s;
    auto reply = read_reply();
    if (reply.is_err()) {
        return make_err(reply.error());
    }
    if (reply.value().empty() || reply.value().back().rfind("250 ", 0) != 0) {
        return make_err(TorControlError::CommandFailed);
    }
    last_newnym_ = std::chrono::steady_clock::now();
    return std::monostate{};
}

Result<TorBootstrapStatus, TorControlError> TorControlClient::get_bootstrap_status() {
    if (!is_connected()) {
        return make_err(TorControlError::AuthFailed);
    }
    if (auto s = send_all("GETINFO status/bootstrap-phase\r\n"); s.is_err()) {
        return make_err(s.error());
    }
    auto reply = read_reply();
    if (reply.is_err()) {
        return make_err(reply.error());
    }

    TorBootstrapStatus status;
    status.connected = true;
    for (const auto& line : reply.value()) {
        if (line.find("status/bootstrap-phase=") != std::string::npos) {
            const auto prog_str = extract_token_value(line, "PROGRESS=");
            if (!prog_str.empty()) {
                try {
                    status.progress = std::stoi(prog_str);
                } catch (...) {
                    status.progress = 0;
                }
            }
            status.tag = extract_token_value(line, "TAG=");
            status.summary = extract_token_value(line, "SUMMARY=");
        }
    }
    return status;
}

Result<std::vector<TorCircuitInfo>, TorControlError> TorControlClient::get_circuits() {
    if (!is_connected()) {
        return make_err(TorControlError::AuthFailed);
    }
    if (auto s = send_all("GETINFO circuit-status\r\n"); s.is_err()) {
        return make_err(s.error());
    }
    auto reply = read_reply();
    if (reply.is_err()) {
        return make_err(reply.error());
    }

    std::vector<TorCircuitInfo> circuits;
    for (const auto& line : reply.value()) {
        if (line.rfind("250", 0) == 0) continue;
        std::istringstream iss(line);
        TorCircuitInfo info;
        if (iss >> info.id >> info.status) {
            iss >> info.path;
            circuits.push_back(std::move(info));
        }
    }
    return circuits;
}

} // namespace xanadu::privacy
