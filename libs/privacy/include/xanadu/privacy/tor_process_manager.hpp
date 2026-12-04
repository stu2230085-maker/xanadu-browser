#pragma once

#include <xanadu/foundation/result.hpp>

#include <cstdint>
#include <filesystem>
#include <string>

namespace xanadu::privacy {

enum class TorProcessError : std::uint8_t {
    EmptyExecutablePath,
    ExecutableNotFound,
    AlreadyRunning,
    SpawnFailed
};

struct TorProcessConfig {
    std::filesystem::path executable_path;
    std::filesystem::path data_directory;
    std::uint16_t socks_port{9050};
    std::uint16_t control_port{9051};
    bool cookie_authentication{true};
};

// Optional external Tor daemon supervisor. Always terminates child cleanly on stop()/destruction
// and binds child lifetime to parent process (Linux PR_SET_PDEATHSIG / Windows Job Object).
class TorProcessManager {
public:
    TorProcessManager() = default;
    ~TorProcessManager();

    TorProcessManager(const TorProcessManager&) = delete;
    TorProcessManager& operator=(const TorProcessManager&) = delete;

    [[nodiscard]] Result<std::monostate, TorProcessError> start(const TorProcessConfig& config);
    void stop() noexcept;
    [[nodiscard]] bool is_running() const noexcept;
    [[nodiscard]] std::uint64_t pid() const noexcept { return pid_; }

private:
    std::uint64_t pid_{0};
    void* platform_handle_{nullptr};
    void* job_handle_{nullptr};
};

} // namespace xanadu::privacy
