#include <xanadu/ext/extension_host.hpp>

#include <quickjs.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace xanadu::ext {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool is_onion_host_str(std::string_view host) noexcept {
    while (!host.empty() && host.back() == '.') {
        host.remove_suffix(1);
    }
    if (host.size() < 5) return false;
    const std::string low = to_lower_ascii(host);
    return low == "onion" || low.ends_with(".onion");
}

std::string extract_scheme_lower(std::string_view uri) {
    const auto pos = uri.find("://");
    if (pos == std::string_view::npos) return {};
    return to_lower_ascii(uri.substr(0, pos));
}

std::string extract_host_lower(std::string_view uri) {
    const auto sep = uri.find("://");
    if (sep == std::string_view::npos) return {};
    std::string_view rest = uri.substr(sep + 3);
    const auto slash = rest.find('/');
    if (slash != std::string_view::npos) rest = rest.substr(0, slash);
    const auto q = rest.find('?');
    if (q != std::string_view::npos) rest = rest.substr(0, q);
    if (!rest.empty() && rest.front() == '[') {
        const auto close = rest.find(']');
        if (close != std::string_view::npos) return to_lower_ascii(rest.substr(0, close + 1));
    } else if (const auto colon = rest.rfind(':'); colon != std::string_view::npos) {
        rest = rest.substr(0, colon);
    }
    return to_lower_ascii(rest);
}

bool is_safe_extension_redirect(
    std::string_view from_scheme,
    std::string_view from_host,
    std::string_view to_uri) {
    const std::string to_scheme = extract_scheme_lower(to_uri);
    if (to_scheme != "https" && to_scheme != "http" &&
        to_scheme != "gopher" && to_scheme != "gophers" &&
        to_scheme != "gemini") {
        return false; // Never let extensions redirect to file://, javascript:, etc.
    }
    const std::string to_host = extract_host_lower(to_uri);
    const bool from_onion = is_onion_host_str(from_host);
    const bool to_onion = is_onion_host_str(to_host);
    if (from_onion != to_onion) {
        return false; // Never cross clearnet <-> .onion boundary
    }
    const std::string low_from = to_lower_ascii(from_scheme);
    if (!to_onion && (low_from == "https" || low_from == "gemini") && to_scheme == "http") {
        return false; // Never downgrade TLS -> plaintext HTTP
    }
    return true;
}

bool matches_simple_selector(const core::StandoffAnnotation& ann, std::string_view sel) {
    if (sel.empty()) return false;
    std::string_view tag_part;
    std::string_view id_part;
    std::string_view class_part;
    if (const auto hash = sel.find('#'); hash != std::string_view::npos) {
        tag_part = sel.substr(0, hash);
        id_part = sel.substr(hash + 1);
    } else if (const auto dot = sel.find('.'); dot != std::string_view::npos) {
        tag_part = sel.substr(0, dot);
        class_part = sel.substr(dot + 1);
    } else {
        tag_part = sel;
    }

    if (!tag_part.empty() && to_lower_ascii(ann.tag_name) != to_lower_ascii(tag_part)) {
        return false;
    }
    if (!id_part.empty() && ann.dom_id != id_part) {
        return false;
    }
    if (!class_part.empty() && !ann.has_class(class_part)) {
        return false;
    }
    return true;
}

struct RegisteredCommand {
    ExtensionCommandInfo info;
    JSValue callback{JS_UNDEFINED};
};

struct HostState {
    JSRuntime* rt{nullptr};
    JSContext* ctx{nullptr};
    ExtensionSandboxConfig config;

    std::chrono::steady_clock::time_point deadline{};
    bool deadline_active{false};
    bool timed_out{false};

    std::string current_loading_ext;
    std::vector<std::string> loaded_extensions;
    std::vector<std::string> logs;

    std::vector<JSValue> before_fetch_hooks;
    std::vector<JSValue> on_ingest_hooks;
    std::vector<RegisteredCommand> commands;

    // Transient active document pointer valid ONLY during run_on_ingest / invoke_command
    core::XanaduDocument* active_doc{nullptr};
    std::size_t doc_mutations{0};

    void clear_hooks_and_commands() noexcept {
        if (ctx != nullptr) {
            for (JSValue fn : before_fetch_hooks) JS_FreeValue(ctx, fn);
            for (JSValue fn : on_ingest_hooks) JS_FreeValue(ctx, fn);
            for (auto& cmd : commands) JS_FreeValue(ctx, cmd.callback);
        }
        before_fetch_hooks.clear();
        on_ingest_hooks.clear();
        commands.clear();
        loaded_extensions.clear();
    }

    void push_log(std::string line) {
        if (logs.size() >= 256) {
            logs.erase(logs.begin());
        }
        logs.push_back(std::move(line));
    }
};

HostState* get_host(JSContext* ctx) noexcept {
    return static_cast<HostState*>(JS_GetContextOpaque(ctx));
}

int ext_interrupt_handler(JSContext*, void* opaque) {
    auto* st = static_cast<HostState*>(opaque);
    if (st == nullptr || !st->deadline_active) return 0;
    if (std::chrono::steady_clock::now() >= st->deadline) {
        st->timed_out = true;
        return 1;
    }
    return 0;
}

std::string get_exception_string(JSContext* ctx) {
    JSValue exc = JS_GetException(ctx);
    std::string msg = "Extension JS error";
    if (!JS_IsNull(exc) && !JS_IsUndefined(exc)) {
        const char* s = JS_ToCString(ctx, exc);
        if (s != nullptr) {
            msg = s;
            JS_FreeCString(ctx, s);
        }
    }
    JS_FreeValue(ctx, exc);
    return msg;
}

void drain_jobs(HostState& st) {
    JSContext* job_ctx = nullptr;
    while (std::chrono::steady_clock::now() < st.deadline) {
        const int rc = JS_ExecutePendingJob(st.rt, &job_ctx);
        if (rc == 0) break;
        if (rc < 0) {
            st.push_log("[ext error] " + get_exception_string(job_ctx ? job_ctx : st.ctx));
            break;
        }
    }
}

JSValue js_ext_log(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* st = get_host(ctx);
    if (st == nullptr) return JS_UNDEFINED;
    std::string line;
    for (int i = 0; i < argc; ++i) {
        if (i > 0) line.push_back(' ');
        const char* s = JS_ToCString(ctx, argv[i]);
        if (s != nullptr) {
            line.append(s);
            JS_FreeCString(ctx, s);
        }
    }
    st->push_log(std::move(line));
    return JS_UNDEFINED;
}

JSValue js_ext_on_before_fetch(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* st = get_host(ctx);
    if (st == nullptr || argc < 1 || !JS_IsFunction(ctx, argv[0])) return JS_FALSE;
    st->before_fetch_hooks.push_back(JS_DupValue(ctx, argv[0]));
    return JS_TRUE;
}

JSValue js_ext_on_ingest(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* st = get_host(ctx);
    if (st == nullptr || argc < 1 || !JS_IsFunction(ctx, argv[0])) return JS_FALSE;
    st->on_ingest_hooks.push_back(JS_DupValue(ctx, argv[0]));
    return JS_TRUE;
}

JSValue js_ext_register_command(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* st = get_host(ctx);
    if (st == nullptr || argc < 3 || !JS_IsFunction(ctx, argv[2])) return JS_FALSE;

    const char* id_c = JS_ToCString(ctx, argv[0]);
    const char* label_c = JS_ToCString(ctx, argv[1]);
    if (id_c == nullptr || label_c == nullptr) {
        if (id_c != nullptr) JS_FreeCString(ctx, id_c);
        if (label_c != nullptr) JS_FreeCString(ctx, label_c);
        return JS_FALSE;
    }

    std::string id(id_c);
    std::string label(label_c);
    JS_FreeCString(ctx, id_c);
    JS_FreeCString(ctx, label_c);

    for (auto& existing : st->commands) {
        if (existing.info.id == id) {
            JS_FreeValue(ctx, existing.callback);
            existing.info.label = std::move(label);
            existing.info.extension_name = st->current_loading_ext;
            existing.callback = JS_DupValue(ctx, argv[2]);
            return JS_TRUE;
        }
    }

    st->commands.push_back(RegisteredCommand{
        ExtensionCommandInfo{std::move(id), std::move(label), st->current_loading_ext},
        JS_DupValue(ctx, argv[2])
    });
    return JS_TRUE;
}

// Document handle methods exposed only inside onIngest / invoke_command
JSValue js_doc_set_title(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* st = get_host(ctx);
    if (st == nullptr || st->active_doc == nullptr || argc < 1) return JS_FALSE;
    const char* title_c = JS_ToCString(ctx, argv[0]);
    if (title_c == nullptr) return JS_FALSE;
    st->active_doc->set_title(std::string(title_c));
    JS_FreeCString(ctx, title_c);
    ++st->doc_mutations;
    return JS_TRUE;
}

JSValue js_doc_hide_selector(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* st = get_host(ctx);
    if (st == nullptr || st->active_doc == nullptr || argc < 1) return JS_NewInt32(ctx, 0);
    const char* sel_c = JS_ToCString(ctx, argv[0]);
    if (sel_c == nullptr) return JS_NewInt32(ctx, 0);
    const std::string selector(sel_c);
    JS_FreeCString(ctx, sel_c);

    std::vector<core::AnnotationId> matched_ids;
    for (const auto* ann : st->active_doc->annotations().all_live()) {
        if (ann != nullptr && !ann->hidden && matches_simple_selector(*ann, selector)) {
            matched_ids.push_back(ann->id);
        }
    }

    int hidden_count = 0;
    for (core::AnnotationId id : matched_ids) {
        if (auto* mut = st->active_doc->annotations_mut().get_mut(id); mut != nullptr) {
            mut->hidden = true;
            ++hidden_count;
        }
    }
    if (hidden_count > 0) {
        st->active_doc->bump_revision();
        st->doc_mutations += static_cast<std::size_t>(hidden_count);
    }
    return JS_NewInt32(ctx, hidden_count);
}

JSValue js_doc_annotate(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* st = get_host(ctx);
    if (st == nullptr || st->active_doc == nullptr || argc < 3) return JS_FALSE;

    std::uint32_t start = 0;
    std::uint32_t end = 0;
    if (JS_ToUint32(ctx, &start, argv[0]) != 0 || JS_ToUint32(ctx, &end, argv[1]) != 0) {
        return JS_FALSE;
    }
    const char* tag_c = JS_ToCString(ctx, argv[2]);
    if (tag_c == nullptr) return JS_FALSE;

    core::StandoffAnnotation ann;
    ann.range = core::LogicalRange{start, end};
    ann.kind = core::AnnotationKind::UserHighlight;
    ann.layer = core::AnnotationLayer::UserNotes;
    ann.tag_name = "mark";
    ann.marker_or_note = tag_c;
    JS_FreeCString(ctx, tag_c);

    if (st->active_doc->add_annotation(std::move(ann)).is_err()) {
        return JS_FALSE;
    }
    ++st->doc_mutations;
    return JS_TRUE;
}

JSValue make_doc_handle(JSContext* ctx, const core::XanaduDocument& doc) {
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "uri",
        JS_NewStringLen(ctx, doc.canonical_uri().data(), doc.canonical_uri().size()));
    JS_SetPropertyStr(ctx, obj, "title",
        JS_NewStringLen(ctx, doc.title().data(), doc.title().size()));
    JS_SetPropertyStr(ctx, obj, "byteLength", JS_NewUint32(ctx, doc.byte_length()));
    JS_SetPropertyStr(ctx, obj, "setTitle",
        JS_NewCFunction(ctx, &js_doc_set_title, "setTitle", 1));
    JS_SetPropertyStr(ctx, obj, "hideSelector",
        JS_NewCFunction(ctx, &js_doc_hide_selector, "hideSelector", 1));
    JS_SetPropertyStr(ctx, obj, "annotate",
        JS_NewCFunction(ctx, &js_doc_annotate, "annotate", 3));
    return obj;
}

void install_host_api(HostState& st) {
    JSValue global = JS_GetGlobalObject(st.ctx);
    JSValue api = JS_NewObject(st.ctx);

    JS_SetPropertyStr(st.ctx, api, "onBeforeFetch",
        JS_NewCFunction(st.ctx, &js_ext_on_before_fetch, "onBeforeFetch", 1));
    JS_SetPropertyStr(st.ctx, api, "onIngest",
        JS_NewCFunction(st.ctx, &js_ext_on_ingest, "onIngest", 1));
    JS_SetPropertyStr(st.ctx, api, "registerCommand",
        JS_NewCFunction(st.ctx, &js_ext_register_command, "registerCommand", 3));
    JS_SetPropertyStr(st.ctx, api, "log",
        JS_NewCFunction(st.ctx, &js_ext_log, "log", 1));

    JS_SetPropertyStr(st.ctx, global, "xanaduExt", api);

    JSValue console_obj = JS_NewObject(st.ctx);
    JS_SetPropertyStr(st.ctx, console_obj, "log",
        JS_NewCFunction(st.ctx, &js_ext_log, "log", 1));
    JS_SetPropertyStr(st.ctx, global, "console", console_obj);

    JS_FreeValue(st.ctx, global);
}

} // namespace

struct ExtensionHost::Impl {
    HostState state;

    explicit Impl(ExtensionSandboxConfig cfg) {
        state.config = cfg;
        init_runtime();
    }

    ~Impl() {
        destroy_runtime();
    }

    void init_runtime() {
        state.rt = JS_NewRuntime();
        if (state.rt == nullptr) return;
        JS_SetMemoryLimit(state.rt, state.config.memory_limit_bytes);
        JS_SetMaxStackSize(state.rt, state.config.max_stack_bytes);
        JS_SetInterruptHandler(state.rt, &ext_interrupt_handler, &state);

        state.ctx = JS_NewContext(state.rt);
        if (state.ctx != nullptr) {
            JS_SetContextOpaque(state.ctx, &state);
            install_host_api(state);
        }
    }

    void destroy_runtime() noexcept {
        state.clear_hooks_and_commands();
        state.active_doc = nullptr;
        if (state.ctx != nullptr) {
            JS_FreeContext(state.ctx);
            state.ctx = nullptr;
        }
        if (state.rt != nullptr) {
            JS_FreeRuntime(state.rt);
            state.rt = nullptr;
        }
    }
};

ExtensionHost::ExtensionHost(ExtensionSandboxConfig config)
    : impl_(std::make_unique<Impl>(config)) {}

ExtensionHost::~ExtensionHost() = default;
ExtensionHost::ExtensionHost(ExtensionHost&&) noexcept = default;
ExtensionHost& ExtensionHost::operator=(ExtensionHost&&) noexcept = default;

ExtensionLoadResult ExtensionHost::load_script(std::string_view extension_name, std::string_view js_code) {
    ExtensionLoadResult res;
    res.extension_name = std::string(extension_name);
    if (!impl_ || impl_->state.ctx == nullptr) {
        res.ok = false;
        res.error = "Extension runtime unavailable";
        return res;
    }

    auto& st = impl_->state;
    st.current_loading_ext = res.extension_name;
    st.timed_out = false;
    st.deadline = std::chrono::steady_clock::now() + st.config.hook_timeout;
    st.deadline_active = true;

    const std::string fname = res.extension_name.empty() ? "<extension>" : res.extension_name;
    JSValue val = JS_Eval(st.ctx, js_code.data(), js_code.size(), fname.c_str(), JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(val)) {
        res.ok = false;
        res.error = st.timed_out ? "Extension init timed out" : get_exception_string(st.ctx);
        st.push_log("[ext:" + fname + "] " + res.error);
    } else {
        JS_FreeValue(st.ctx, val);
        drain_jobs(st);
        if (st.timed_out) {
            res.ok = false;
            res.error = "Extension init timed out in microtask";
        } else {
            st.loaded_extensions.push_back(fname);
        }
    }

    st.deadline_active = false;
    st.current_loading_ext.clear();
    return res;
}

std::size_t ExtensionHost::load_directory(const std::filesystem::path& extensions_dir) {
    std::error_code ec;
    if (!std::filesystem::exists(extensions_dir, ec) || !std::filesystem::is_directory(extensions_dir, ec)) {
        return 0;
    }

    std::vector<std::filesystem::path> scripts;
    for (const auto& entry : std::filesystem::directory_iterator(extensions_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (to_lower_ascii(entry.path().extension().string()) == ".js") {
            scripts.push_back(entry.path());
        }
    }
    std::sort(scripts.begin(), scripts.end());

    std::size_t loaded = 0;
    for (const auto& path : scripts) {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) continue;
        std::ostringstream oss;
        oss << ifs.rdbuf();
        if (load_script(path.stem().string(), oss.str()).ok) {
            ++loaded;
        }
    }
    return loaded;
}

void ExtensionHost::unload_all() {
    if (!impl_) return;
    const auto cfg = impl_->state.config;
    impl_->destroy_runtime();
    impl_->state.config = cfg;
    impl_->init_runtime();
}

BeforeFetchDecision ExtensionHost::run_before_fetch(
    std::string_view canonical_uri,
    std::string_view scheme,
    std::string_view host) {

    BeforeFetchDecision decision;
    if (!impl_ || impl_->state.ctx == nullptr || impl_->state.before_fetch_hooks.empty()) {
        return decision;
    }

    auto& st = impl_->state;
    std::string cur_uri(canonical_uri);
    std::string cur_scheme(scheme);
    std::string cur_host(host);

    for (JSValue fn : st.before_fetch_hooks) {
        st.timed_out = false;
        st.deadline = std::chrono::steady_clock::now() + st.config.hook_timeout;
        st.deadline_active = true;

        JSValue req = JS_NewObject(st.ctx);
        JS_SetPropertyStr(st.ctx, req, "uri", JS_NewStringLen(st.ctx, cur_uri.data(), cur_uri.size()));
        JS_SetPropertyStr(st.ctx, req, "scheme", JS_NewStringLen(st.ctx, cur_scheme.data(), cur_scheme.size()));
        JS_SetPropertyStr(st.ctx, req, "host", JS_NewStringLen(st.ctx, cur_host.data(), cur_host.size()));

        JSValue ret = JS_Call(st.ctx, fn, JS_UNDEFINED, 1, &req);
        JS_FreeValue(st.ctx, req);

        if (JS_IsException(ret)) {
            st.push_log("[ext onBeforeFetch] " +
                (st.timed_out ? std::string("hook timed out") : get_exception_string(st.ctx)));
            st.deadline_active = false;
            continue;
        }

        if (JS_IsObject(ret)) {
            JSValue j_block = JS_GetPropertyStr(st.ctx, ret, "block");
            const bool want_block = (JS_ToBool(st.ctx, j_block) == 1);
            JS_FreeValue(st.ctx, j_block);

            if (want_block) {
                decision.blocked = true;
                JSValue j_reason = JS_GetPropertyStr(st.ctx, ret, "reason");
                const char* r = JS_ToCString(st.ctx, j_reason);
                decision.block_reason = (r != nullptr && !JS_IsUndefined(j_reason))
                    ? std::string(r)
                    : std::string("Blocked by user extension");
                if (r != nullptr) JS_FreeCString(st.ctx, r);
                JS_FreeValue(st.ctx, j_reason);
                JS_FreeValue(st.ctx, ret);
                st.deadline_active = false;
                return decision;
            }

            JSValue j_redir = JS_GetPropertyStr(st.ctx, ret, "redirectUrl");
            if (JS_IsString(j_redir)) {
                const char* u = JS_ToCString(st.ctx, j_redir);
                if (u != nullptr) {
                    std::string target(u);
                    JS_FreeCString(st.ctx, u);
                    if (is_safe_extension_redirect(cur_scheme, cur_host, target)) {
                        cur_uri = target;
                        cur_scheme = extract_scheme_lower(cur_uri);
                        cur_host = extract_host_lower(cur_uri);
                        decision.redirect_uri = cur_uri;
                    } else {
                        st.push_log("[ext onBeforeFetch] Rejected unsafe redirectUrl: " + target);
                    }
                }
            }
            JS_FreeValue(st.ctx, j_redir);
        }

        JS_FreeValue(st.ctx, ret);
        drain_jobs(st);
        st.deadline_active = false;
    }

    return decision;
}

std::size_t ExtensionHost::run_on_ingest(core::XanaduDocument& doc) {
    if (!impl_ || impl_->state.ctx == nullptr || impl_->state.on_ingest_hooks.empty()) {
        return 0;
    }

    auto& st = impl_->state;
    st.active_doc = &doc;
    st.doc_mutations = 0;

    for (JSValue fn : st.on_ingest_hooks) {
        st.timed_out = false;
        st.deadline = std::chrono::steady_clock::now() + st.config.hook_timeout;
        st.deadline_active = true;

        JSValue doc_obj = make_doc_handle(st.ctx, doc);
        JSValue ret = JS_Call(st.ctx, fn, JS_UNDEFINED, 1, &doc_obj);
        JS_FreeValue(st.ctx, doc_obj);

        if (JS_IsException(ret)) {
            st.push_log("[ext onIngest] " +
                (st.timed_out ? std::string("hook timed out") : get_exception_string(st.ctx)));
        } else {
            JS_FreeValue(st.ctx, ret);
            drain_jobs(st);
        }
        st.deadline_active = false;
    }

    const std::size_t mutations = st.doc_mutations;
    st.active_doc = nullptr;
    return mutations;
}

std::vector<ExtensionCommandInfo> ExtensionHost::registered_commands() const {
    std::vector<ExtensionCommandInfo> out;
    if (!impl_) return out;
    out.reserve(impl_->state.commands.size());
    for (const auto& cmd : impl_->state.commands) {
        out.push_back(cmd.info);
    }
    return out;
}

ExtensionLoadResult ExtensionHost::invoke_command(
    std::string_view command_id,
    core::XanaduDocument* active_doc) {

    ExtensionLoadResult res;
    res.extension_name = std::string(command_id);
    if (!impl_ || impl_->state.ctx == nullptr) {
        res.ok = false;
        res.error = "Extension runtime unavailable";
        return res;
    }

    auto& st = impl_->state;
    for (const auto& cmd : st.commands) {
        if (cmd.info.id != command_id) continue;
        res.extension_name = cmd.info.extension_name;
        st.active_doc = active_doc;
        st.doc_mutations = 0;
        st.timed_out = false;
        st.deadline = std::chrono::steady_clock::now() + st.config.hook_timeout;
        st.deadline_active = true;

        JSValue arg = (active_doc != nullptr) ? make_doc_handle(st.ctx, *active_doc) : JS_NULL;
        JSValue ret = JS_Call(st.ctx, cmd.callback, JS_UNDEFINED, 1, &arg);
        JS_FreeValue(st.ctx, arg);

        if (JS_IsException(ret)) {
            res.ok = false;
            res.error = st.timed_out ? "Extension command timed out" : get_exception_string(st.ctx);
            st.push_log("[ext cmd:" + cmd.info.id + "] " + res.error);
        } else {
            JS_FreeValue(st.ctx, ret);
            drain_jobs(st);
            if (st.timed_out) {
                res.ok = false;
                res.error = "Extension command timed out in microtask";
            }
        }
        st.deadline_active = false;
        st.active_doc = nullptr;
        return res;
    }

    res.ok = false;
    res.error = "Command not found";
    return res;
}

const std::vector<std::string>& ExtensionHost::loaded_extensions() const noexcept {
    static const std::vector<std::string> kEmpty;
    return impl_ ? impl_->state.loaded_extensions : kEmpty;
}

const std::vector<std::string>& ExtensionHost::logs() const noexcept {
    static const std::vector<std::string> kEmpty;
    return impl_ ? impl_->state.logs : kEmpty;
}

void ExtensionHost::clear_logs() noexcept {
    if (impl_) {
        impl_->state.logs.clear();
    }
}

} // namespace xanadu::ext
