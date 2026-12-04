#pragma once

#include <xanadu/core/annotation.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>

#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::js {

struct SandboxConfig {
    std::size_t memory_limit_bytes{32 * 1024 * 1024}; // 32 MiB hard heap cap
    std::size_t max_stack_bytes{512 * 1024};          // 512 KiB JS stack cap
    std::chrono::milliseconds timeout{500};           // 500 ms interrupt deadline per turn
    std::uint32_t timer_granularity_ms{0};            // >0 (e.g. 100) quantizes Date & performance.now()
};

struct JsExecStats {
    std::size_t memory_used_bytes{0};
    std::size_t memory_limit_bytes{0};
    double last_exec_ms{0.0};
    bool timed_out{false};
    bool out_of_memory{false};
};

struct JsTurnResult {
    bool ok{true};
    bool dom_mutated{false};
    bool links_mutated{false};
    std::string return_value_or_error;
    std::vector<std::string> console_logs;
    JsExecStats stats;
};

// Strictly sandboxed QuickJS-ng (v0.18.0+) runtime bound to a single XanaduDocument on the main thread.
// Public header has zero <quickjs.h> exposure (Pimpl).
class JsSandboxContext {
public:
    explicit JsSandboxContext(SandboxConfig config = {});
    ~JsSandboxContext();
    JsSandboxContext(JsSandboxContext&&) noexcept;
    JsSandboxContext& operator=(JsSandboxContext&&) noexcept;

    JsSandboxContext(const JsSandboxContext&) = delete;
    JsSandboxContext& operator=(const JsSandboxContext&) = delete;

    // Non-owning pointers; caller guarantees document/link_store outlive active eval calls or calls unbind_document().
    void bind_document(core::XanaduDocument* doc, core::LinkStore* link_store);
    void unbind_document() noexcept;

    [[nodiscard]] JsTurnResult eval_script(std::string_view code, std::string_view filename = "<inline>");
    [[nodiscard]] JsTurnResult dispatch_event(core::AnnotationId target_element, std::string_view event_type);
    [[nodiscard]] JsExecStats current_stats() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace xanadu::js
