#include <xanadu/js/js_runtime.hpp>

#include "dom_proxy.hpp"
#include "xanadu_api.hpp"

#include <quickjs.h>

#include <chrono>
#include <string>

namespace xanadu::js {

namespace {

// quickjs-ng v0.18.0+ signature: int JSInterruptHandler(JSContext* ctx, void* opaque)
int sandbox_interrupt_handler(JSContext*, void* opaque) {
    auto* state = static_cast<detail::RuntimeState*>(opaque);
    if (state == nullptr || !state->deadline_active) {
        return 0;
    }
    if (std::chrono::steady_clock::now() >= state->deadline) {
        state->timed_out = true;
        return 1; // Interrupt execution immediately
    }
    return 0;
}

std::string extract_exception_message(JSContext* ctx, bool& out_oom) {
    out_oom = false;
    JSValue exc = JS_GetException(ctx);
    std::string msg = "JavaScript exception";
    if (!JS_IsNull(exc) && !JS_IsUndefined(exc)) {
        const char* str = JS_ToCString(ctx, exc);
        if (str != nullptr) {
            msg = str;
            JS_FreeCString(ctx, str);
        } else {
            // ToCString can fail when heap is completely exhausted
            out_oom = true;
            msg = "Out of memory";
        }
        if (msg.find("out of memory") != std::string::npos ||
            msg.find("Out of memory") != std::string::npos) {
            out_oom = true;
        }
    }
    JS_FreeValue(ctx, exc);
    return msg;
}

JsExecStats collect_stats(const detail::RuntimeState& state, double elapsed_ms, bool oom) noexcept {
    JsExecStats stats;
    stats.memory_limit_bytes = state.memory_limit_bytes;
    stats.last_exec_ms = elapsed_ms;
    stats.timed_out = state.timed_out;
    stats.out_of_memory = oom;
    if (state.rt != nullptr) {
        JSMemoryUsage usage{};
        JS_ComputeMemoryUsage(state.rt, &usage);
        stats.memory_used_bytes = static_cast<std::size_t>(usage.memory_used_size);
    }
    return stats;
}

} // namespace

struct JsSandboxContext::Impl {
    SandboxConfig config;
    detail::RuntimeState state;
    double last_exec_ms{0.0};
    bool last_oom{false};

    explicit Impl(SandboxConfig cfg) : config(cfg) {
        state.memory_limit_bytes = config.memory_limit_bytes;
        state.rt = JS_NewRuntime();
        if (state.rt != nullptr) {
            JS_SetMemoryLimit(state.rt, config.memory_limit_bytes);
            JS_SetMaxStackSize(state.rt, config.max_stack_bytes);
            JS_SetInterruptHandler(state.rt, &sandbox_interrupt_handler, &state);

            state.ctx = JS_NewContext(state.rt);
            if (state.ctx != nullptr) {
                JS_SetContextOpaque(state.ctx, &state);
                detail::install_dom_proxy(state);
                detail::install_xanadu_api(state);
            }
        }
    }

    ~Impl() {
        // Free all registered JS event listener callbacks BEFORE JS_FreeContext to guarantee zero leaks/cycles
        state.clear_listeners();
        if (state.ctx != nullptr) {
            JS_FreeContext(state.ctx);
            state.ctx = nullptr;
        }
        if (state.rt != nullptr) {
            JS_FreeRuntime(state.rt);
            state.rt = nullptr;
        }
    }

    void drain_microtasks(JsTurnResult& result, bool& oom) {
        JSContext* job_ctx = nullptr;
        while (true) {
            if (std::chrono::steady_clock::now() >= state.deadline) {
                state.timed_out = true;
                result.ok = false;
                result.return_value_or_error = "Script execution timed out in microtask queue";
                break;
            }
            const int rc = JS_ExecutePendingJob(state.rt, &job_ctx);
            if (rc == 0) {
                break; // No pending jobs
            }
            if (rc < 0) {
                result.ok = false;
                result.return_value_or_error = extract_exception_message(job_ctx ? job_ctx : state.ctx, oom);
                break;
            }
        }
    }
};

JsSandboxContext::JsSandboxContext(SandboxConfig config)
    : impl_(std::make_unique<Impl>(config)) {}

JsSandboxContext::~JsSandboxContext() = default;
JsSandboxContext::JsSandboxContext(JsSandboxContext&&) noexcept = default;
JsSandboxContext& JsSandboxContext::operator=(JsSandboxContext&&) noexcept = default;

void JsSandboxContext::bind_document(core::XanaduDocument* doc, core::LinkStore* link_store) {
    impl_->state.clear_listeners();
    impl_->state.doc = doc;
    impl_->state.link_store = link_store;
    impl_->state.bound_doc_instance_id = (doc != nullptr) ? doc->instance_id() : 0;
}

void JsSandboxContext::unbind_document() noexcept {
    impl_->state.clear_listeners();
    impl_->state.doc = nullptr;
    impl_->state.link_store = nullptr;
    impl_->state.bound_doc_instance_id = 0;
}

JsTurnResult JsSandboxContext::eval_script(std::string_view code, std::string_view filename) {
    JsTurnResult result;
    if (impl_->state.ctx == nullptr) {
        result.ok = false;
        result.return_value_or_error = "JS context not initialized";
        return result;
    }

    auto& st = impl_->state;
    st.turn_console_logs.clear();
    st.dom_mutated = false;
    st.links_mutated = false;
    st.timed_out = false;

    const auto t0 = std::chrono::steady_clock::now();
    st.deadline = t0 + impl_->config.timeout;
    st.deadline_active = true;

    const std::string fname(filename);
    JSValue val = JS_Eval(st.ctx, code.data(), code.size(), fname.c_str(), JS_EVAL_TYPE_GLOBAL);

    bool oom = false;
    if (JS_IsException(val)) {
        result.ok = false;
        result.return_value_or_error = extract_exception_message(st.ctx, oom);
    } else {
        if (!JS_IsUndefined(val)) {
            const char* s = JS_ToCString(st.ctx, val);
            if (s != nullptr) {
                result.return_value_or_error = s;
                JS_FreeCString(st.ctx, s);
            }
        }
        JS_FreeValue(st.ctx, val);
        impl_->drain_microtasks(result, oom);
    }

    st.deadline_active = false;
    const auto t1 = std::chrono::steady_clock::now();
    const double elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    impl_->last_exec_ms = elapsed_ms;
    impl_->last_oom = oom;

    if (st.timed_out) {
        result.ok = false;
        if (result.return_value_or_error.empty()) {
            result.return_value_or_error = "Interrupted: script timeout exceeded";
        }
    }

    result.dom_mutated = st.dom_mutated;
    result.links_mutated = st.links_mutated;
    result.console_logs = std::move(st.turn_console_logs);
    result.stats = collect_stats(st, elapsed_ms, oom);
    return result;
}

JsTurnResult JsSandboxContext::dispatch_event(core::AnnotationId target_element, std::string_view event_type) {
    JsTurnResult result;
    if (impl_->state.ctx == nullptr || impl_->state.doc == nullptr) {
        return result;
    }

    auto& st = impl_->state;
    auto it = st.listeners.find(target_element);
    if (it == st.listeners.end() || it->second.empty()) {
        result.stats = current_stats();
        return result;
    }

    st.turn_console_logs.clear();
    st.dom_mutated = false;
    st.links_mutated = false;
    st.timed_out = false;

    const auto t0 = std::chrono::steady_clock::now();
    st.deadline = t0 + impl_->config.timeout;
    st.deadline_active = true;

    // Copy callbacks to invoke safely even if listener registers new listeners
    std::vector<JSValue> to_call;
    for (const auto& entry : it->second) {
        if (entry.event_type == event_type) {
            to_call.push_back(JS_DupValue(st.ctx, entry.callback));
        }
    }

    bool oom = false;
    JSValue this_elem = detail::make_element_wrapper(st, target_element);
    for (JSValue fn : to_call) {
        JSValue ev_obj = JS_NewObject(st.ctx);
        JS_SetPropertyStr(st.ctx, ev_obj, "type", JS_NewStringLen(st.ctx, event_type.data(), event_type.size()));
        JS_SetPropertyStr(st.ctx, ev_obj, "target", JS_DupValue(st.ctx, this_elem));

        JSValue ret = JS_Call(st.ctx, fn, this_elem, 1, &ev_obj);
        JS_FreeValue(st.ctx, ev_obj);
        if (JS_IsException(ret)) {
            result.ok = false;
            result.return_value_or_error = extract_exception_message(st.ctx, oom);
            JS_FreeValue(st.ctx, fn);
            break;
        }
        JS_FreeValue(st.ctx, ret);
        JS_FreeValue(st.ctx, fn);
    }
    JS_FreeValue(st.ctx, this_elem);

    if (result.ok) {
        impl_->drain_microtasks(result, oom);
    }

    st.deadline_active = false;
    const auto t1 = std::chrono::steady_clock::now();
    const double elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    impl_->last_exec_ms = elapsed_ms;
    impl_->last_oom = oom;

    result.dom_mutated = st.dom_mutated;
    result.links_mutated = st.links_mutated;
    result.console_logs = std::move(st.turn_console_logs);
    result.stats = collect_stats(st, elapsed_ms, oom);
    return result;
}

JsExecStats JsSandboxContext::current_stats() const noexcept {
    return collect_stats(impl_->state, impl_->last_exec_ms, impl_->last_oom);
}

} // namespace xanadu::js
