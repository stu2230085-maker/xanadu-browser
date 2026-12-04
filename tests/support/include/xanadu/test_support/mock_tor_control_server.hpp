#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>

namespace xanadu::test_support {

// Ephemeral loopback Tor ControlPort mock server (127.0.0.1:0) for deterministic offline tests.
// Implements PROTOCOLINFO 1, SAFECOOKIE HMAC-SHA256 challenge/response, GETINFO, and SIGNAL NEWNYM.
class MockTorControlServer {
public:
    explicit MockTorControlServer(bool tamper_server_hash = false);
    ~MockTorControlServer();

    MockTorControlServer(const MockTorControlServer&) = delete;
    MockTorControlServer& operator=(const MockTorControlServer&) = delete;

    [[nodiscard]] std::uint16_t port() const noexcept { return port_; }
    [[nodiscard]] const std::filesystem::path& cookie_path() const noexcept { return cookie_path_; }
    [[nodiscard]] int newnym_count() const noexcept { return newnym_count_.load(); }
    [[nodiscard]] int auth_attempts() const noexcept { return auth_attempts_.load(); }
    [[nodiscard]] int auth_successes() const noexcept { return auth_successes_.load(); }

    void stop();

private:
    void run_loop();
    void handle_client(std::intptr_t client_sock);

    bool tamper_server_hash_{false};
    std::intptr_t listen_sock_{-1};
    std::uint16_t port_{0};
    std::filesystem::path cookie_path_;
    std::string cookie_bytes_;
    std::atomic<bool> running_{false};
    std::atomic<int> newnym_count_{0};
    std::atomic<int> auth_attempts_{0};
    std::atomic<int> auth_successes_{0};
    std::thread server_thread_;
};

} // namespace xanadu::test_support
