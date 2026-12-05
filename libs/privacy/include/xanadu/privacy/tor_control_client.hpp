#pragma once

#include <xanadu/foundation/result.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::privacy {

enum class TorControlError : std::uint8_t {
    ConnectFailed,
    Timeout,
    ProtocolError,
    CookieReadFailed,
    ServerHashMismatch,
    AuthFailed,
    CommandFailed,
    RateLimited
};

struct TorControlConfig {
    std::string host{"127.0.0.1"};
    std::uint16_t port{9051};
    int timeout_ms{3000};
    std::string password;
    std::string cookie_file_override;
};

struct TorBootstrapStatus {
    bool connected{false};
    int progress{0};
    std::string tag;
    std::string summary;
};

struct TorCircuitInfo {
    std::string id;
    std::string status;
    std::string path;
};

class TorControlClient {
public:
    explicit TorControlClient(TorControlConfig config = {});
    ~TorControlClient();

    TorControlClient(const TorControlClient&) = delete;
    TorControlClient& operator=(const TorControlClient&) = delete;
    TorControlClient(TorControlClient&& other) noexcept;
    TorControlClient& operator=(TorControlClient&& other) noexcept;

    [[nodiscard]] Result<std::monostate, TorControlError> connect_and_authenticate();
    [[nodiscard]] Result<std::monostate, TorControlError> signal_newnym(bool respect_cooldown = false);
    [[nodiscard]] Result<TorBootstrapStatus, TorControlError> get_bootstrap_status();
    [[nodiscard]] Result<std::vector<TorCircuitInfo>, TorControlError> get_circuits();

    [[nodiscard]] bool is_connected() const noexcept { return sock_ != -1 && authenticated_; }
    [[nodiscard]] int seconds_until_newnym_ready() const noexcept;

    void close() noexcept;

private:
    struct ProtocolInfo {
        bool supports_safecookie{false};
        bool supports_cookie{false};
        bool supports_hashed_password{false};
        bool supports_null{false};
        std::string cookie_file;
    };

    [[nodiscard]] Result<std::monostate, TorControlError> open_socket();
    [[nodiscard]] Result<std::monostate, TorControlError> send_all(std::string_view data);
    [[nodiscard]] Result<std::string, TorControlError> read_line();
    [[nodiscard]] Result<std::vector<std::string>, TorControlError> read_reply();
    [[nodiscard]] Result<ProtocolInfo, TorControlError> query_protocol_info();
    [[nodiscard]] Result<std::monostate, TorControlError> authenticate_safecookie(
        const std::string& cookie_path);
    [[nodiscard]] Result<std::monostate, TorControlError> authenticate_password();
    [[nodiscard]] Result<std::monostate, TorControlError> authenticate_null();

    TorControlConfig config_;
    std::intptr_t sock_{-1};
    bool authenticated_{false};
    std::string read_buffer_;
    std::optional<std::chrono::steady_clock::time_point> last_newnym_;
};

} // namespace xanadu::privacy
