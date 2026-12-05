#pragma once

#include <xanadu/core/document.hpp>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::ext {

struct ExtensionSandboxConfig {
    std::size_t memory_limit_bytes{16 * 1024 * 1024}; // 16 MiB cap for user extensions
    std::size_t max_stack_bytes{256 * 1024};          // 256 KiB stack cap
    std::chrono::milliseconds hook_timeout{200};      // 200 ms hard timeout per hook call
};

struct ExtensionLoadResult {
    bool ok{true};
    std::string extension_name;
    std::string error;
};

struct BeforeFetchDecision {
    bool blocked{false};
    std::string block_reason;
    std::optional<std::string> redirect_uri;
};

struct ExtensionCommandInfo {
    std::string id;
    std::string label;
    std::string extension_name;
};

// Sandboxed QuickJS-ng (v0.18.0+) extension & user-script host.
// Exposes global `xanaduExt` API to scripts (zero OS libc, zero <quickjs.h> in public headers):
//   xanaduExt.onBeforeFetch((req) => ({ block: true, reason } | { redirectUrl } | null))
//   xanaduExt.onIngest((doc) => { doc.hideSelector(".banner"); doc.annotate(0, 5, "tag"); doc.setTitle("..."); })
//   xanaduExt.registerCommand(id, label, (doc) => { ... })
//   xanaduExt.log(msg)
class ExtensionHost {
public:
    explicit ExtensionHost(ExtensionSandboxConfig config = {});
    ~ExtensionHost();

    ExtensionHost(const ExtensionHost&) = delete;
    ExtensionHost& operator=(const ExtensionHost&) = delete;
    ExtensionHost(ExtensionHost&&) noexcept;
    ExtensionHost& operator=(ExtensionHost&&) noexcept;

    ExtensionLoadResult load_script(std::string_view extension_name, std::string_view js_code);
    std::size_t load_directory(const std::filesystem::path& extensions_dir);
    void unload_all();

    [[nodiscard]] BeforeFetchDecision run_before_fetch(
        std::string_view canonical_uri,
        std::string_view scheme,
        std::string_view host);

    std::size_t run_on_ingest(core::XanaduDocument& doc);

    [[nodiscard]] std::vector<ExtensionCommandInfo> registered_commands() const;
    ExtensionLoadResult invoke_command(
        std::string_view command_id,
        core::XanaduDocument* active_doc = nullptr);

    [[nodiscard]] const std::vector<std::string>& loaded_extensions() const noexcept;
    [[nodiscard]] const std::vector<std::string>& logs() const noexcept;
    void clear_logs() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::ext
