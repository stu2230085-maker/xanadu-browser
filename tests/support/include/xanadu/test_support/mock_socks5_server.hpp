#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace xanadu::test_support {

struct RecordedSocks5Request {
    std::uint8_t atyp{0}; // Must be 0x03 (DOMAINNAME) for socks5h:// (zero DNS leak)
    std::string target_host;
    std::uint16_t target_port{0};
    std::string username;
    std::string password;
    std::string raw_http_request;
};

// Ephemeral loopback RFC 1928 + RFC 1929 SOCKS5 + inline HTTP responder for offline Tor transport tests.
class MockSocks5Server {
public:
    MockSocks5Server();
    ~MockSocks5Server();

    MockSocks5Server(const MockSocks5Server&) = delete;
    MockSocks5Server& operator=(const MockSocks5Server&) = delete;

    [[nodiscard]] std::uint16_t port() const noexcept { return port_; }
    [[nodiscard]] std::string socks5h_url() const {
        return "socks5h://127.0.0.1:" + std::to_string(port_);
    }

    // Registers a raw HTTP response (including status line, headers, \r\n\r\n, body) for a target host.
    void set_response_for_host(std::string host, std::string raw_http_response);

    [[nodiscard]] std::vector<RecordedSocks5Request> recorded_requests() const;
    void clear_recorded_requests();
    void stop();

private:
    void run_loop();
    void handle_client(std::intptr_t client_sock);

    std::intptr_t listen_sock_{-1};
    std::uint16_t port_{0};
    std::atomic<bool> running_{false};
    std::thread server_thread_;

    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::string> host_responses_;
    std::vector<RecordedSocks5Request> recorded_;
};

} // namespace xanadu::test_support
