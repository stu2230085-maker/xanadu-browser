#include <xanadu/privacy/tor_process_manager.hpp>

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <csignal>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace xanadu::privacy {

TorProcessManager::~TorProcessManager() {
    stop();
}

Result<std::monostate, TorProcessError> TorProcessManager::start(const TorProcessConfig& config) {
    if (is_running()) {
        return make_err(TorProcessError::AlreadyRunning);
    }
    if (config.executable_path.empty()) {
        return make_err(TorProcessError::EmptyExecutablePath);
    }
    std::error_code ec;
    if (!std::filesystem::exists(config.executable_path, ec)) {
        return make_err(TorProcessError::ExecutableNotFound);
    }

#if defined(_WIN32)
    const DWORD current_pid = ::GetCurrentProcessId();
    std::wstring cmd = L"\"" + config.executable_path.wstring() + L"\"";
    cmd += L" --SocksPort 127.0.0.1:" + std::to_wstring(config.socks_port);
    cmd += L" --ControlPort 127.0.0.1:" + std::to_wstring(config.control_port);
    if (config.cookie_authentication) {
        cmd += L" --CookieAuthentication 1";
    }
    if (!config.data_directory.empty()) {
        cmd += L" --DataDirectory \"" + config.data_directory.wstring() + L"\"";
    }
    cmd += L" --__OwningControllerProcess " + std::to_wstring(current_pid);

    HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back(L'\0');

    if (!::CreateProcessW(
            nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
        if (job) ::CloseHandle(job);
        return make_err(TorProcessError::SpawnFailed);
    }

    if (job) {
        ::AssignProcessToJobObject(job, pi.hProcess);
    }
    ::ResumeThread(pi.hThread);
    ::CloseHandle(pi.hThread);

    pid_ = static_cast<std::uint64_t>(pi.dwProcessId);
    platform_handle_ = pi.hProcess;
    job_handle_ = job;
    return std::monostate{};
#else
    const pid_t parent_pid = ::getpid();
    std::vector<std::string> args = {
        config.executable_path.string(),
        "--SocksPort",
        "127.0.0.1:" + std::to_string(config.socks_port),
        "--ControlPort",
        "127.0.0.1:" + std::to_string(config.control_port),
        "--__OwningControllerProcess",
        std::to_string(parent_pid),
    };
    if (config.cookie_authentication) {
        args.emplace_back("--CookieAuthentication");
        args.emplace_back("1");
    }
    if (!config.data_directory.empty()) {
        args.emplace_back("--DataDirectory");
        args.emplace_back(config.data_directory.string());
    }

    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (auto& a : args) {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);

    const pid_t child = ::fork();
    if (child < 0) {
        return make_err(TorProcessError::SpawnFailed);
    }
    if (child == 0) {
        ::prctl(PR_SET_PDEATHSIG, SIGTERM);
        ::execv(config.executable_path.c_str(), argv.data());
        ::_exit(127);
    }

    pid_ = static_cast<std::uint64_t>(child);
    return std::monostate{};
#endif
}

bool TorProcessManager::is_running() const noexcept {
    if (pid_ == 0) return false;
#if defined(_WIN32)
    if (!platform_handle_) return false;
    DWORD exit_code = 0;
    if (!::GetExitCodeProcess(static_cast<HANDLE>(platform_handle_), &exit_code)) {
        return false;
    }
    return exit_code == STILL_ACTIVE;
#else
    int status = 0;
    const pid_t rc = ::waitpid(static_cast<pid_t>(pid_), &status, WNOHANG);
    return rc == 0;
#endif
}

void TorProcessManager::stop() noexcept {
    if (pid_ == 0) return;
#if defined(_WIN32)
    if (platform_handle_) {
        ::TerminateProcess(static_cast<HANDLE>(platform_handle_), 0);
        ::WaitForSingleObject(static_cast<HANDLE>(platform_handle_), 2000);
        ::CloseHandle(static_cast<HANDLE>(platform_handle_));
        platform_handle_ = nullptr;
    }
    if (job_handle_) {
        ::CloseHandle(static_cast<HANDLE>(job_handle_));
        job_handle_ = nullptr;
    }
#else
    const pid_t child = static_cast<pid_t>(pid_);
    ::kill(child, SIGTERM);
    int status = 0;
    for (int i = 0; i < 20; ++i) {
        const pid_t rc = ::waitpid(child, &status, WNOHANG);
        if (rc == child || rc < 0) {
            pid_ = 0;
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ::kill(child, SIGKILL);
    (void)::waitpid(child, &status, 0);
#endif
    pid_ = 0;
}

} // namespace xanadu::privacy
