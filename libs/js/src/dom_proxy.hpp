#pragma once

#include <xanadu/core/annotation.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>

#include <quickjs.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace xanadu::js::detail {

// 16-byte POD opaque stored inside QuickJS DOM element wrapper objects.
// Holds ZERO raw C++ pointers to XanaduDocument or StandoffAnnotation -> UAF impossible.
struct DomElementOpaque {
    std::uint64_t doc_instance_id{0};
    core::AnnotationId ann_id;
};

struct EventListenerEntry {
    std::string event_type;
    JSValue callback{JS_UNDEFINED};
};

// Shared internal runtime state attached to JSContext via JS_SetContextOpaque.
struct RuntimeState {
    JSRuntime* rt{nullptr};
    JSContext* ctx{nullptr};
    JSClassID element_class_id{0};

    core::XanaduDocument* doc{nullptr};
    core::LinkStore* link_store{nullptr};
    std::uint64_t bound_doc_instance_id{0};

    // Sandbox execution state for the current turn
    std::chrono::steady_clock::time_point deadline{};
    bool deadline_active{false};
    bool timed_out{false};
    bool dom_mutated{false};
    bool links_mutated{false};
    std::size_t memory_limit_bytes{32 * 1024 * 1024};

    std::vector<std::string> turn_console_logs;
    std::unordered_map<core::AnnotationId, std::vector<EventListenerEntry>> listeners;

    void clear_listeners() noexcept {
        if (ctx != nullptr) {
            for (auto& [_, entries] : listeners) {
                for (auto& e : entries) {
                    JS_FreeValue(ctx, e.callback);
                }
            }
        }
        listeners.clear();
    }

    [[nodiscard]] core::XanaduDocument* active_doc_for(std::uint64_t instance_id) const noexcept {
        if (doc == nullptr || bound_doc_instance_id == 0 || bound_doc_instance_id != instance_id) {
            return nullptr;
        }
        return doc;
    }
};

void install_dom_proxy(RuntimeState& state);
void install_xanadu_api(RuntimeState& state);

JSValue make_element_wrapper(RuntimeState& state, core::AnnotationId id);

} // namespace xanadu::js::detail
