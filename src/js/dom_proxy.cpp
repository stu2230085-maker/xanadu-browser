#include "js/dom_proxy.hpp"

#include <cstring>

namespace xanadu::js::detail {

namespace {

RuntimeState* get_state(JSContext* ctx) noexcept {
    return static_cast<RuntimeState*>(JS_GetContextOpaque(ctx));
}

void element_finalizer(JSRuntime* rt, JSValue val) {
    auto* opaque = static_cast<DomElementOpaque*>(JS_GetOpaque(val, JS_GetClassID(val)));
    if (opaque != nullptr) {
        js_free_rt(rt, opaque);
    }
}

DomElementOpaque* get_element_opaque(JSContext* ctx, JSValueConst this_val) noexcept {
    auto* state = get_state(ctx);
    if (state == nullptr) {
        return nullptr;
    }
    return static_cast<DomElementOpaque*>(JS_GetOpaque2(ctx, this_val, state->element_class_id));
}

JSValue js_console_log(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* state = get_state(ctx);
    if (state == nullptr) {
        return JS_UNDEFINED;
    }
    std::string line;
    for (int i = 0; i < argc; ++i) {
        if (i > 0) line.push_back(' ');
        const char* s = JS_ToCString(ctx, argv[i]);
        if (s != nullptr) {
            line.append(s);
            JS_FreeCString(ctx, s);
        }
    }
    state->turn_console_logs.push_back(std::move(line));
    return JS_UNDEFINED;
}

JSValue js_element_get_text_content(JSContext* ctx, JSValueConst this_val) {
    auto* state = get_state(ctx);
    auto* op = get_element_opaque(ctx, this_val);
    if (state == nullptr || op == nullptr) {
        return JS_NULL;
    }
    auto* doc = state->active_doc_for(op->doc_instance_id);
    if (doc == nullptr) {
        return JS_NULL;
    }
    const auto* ann = doc->annotations().get(op->ann_id);
    if (ann == nullptr) {
        return JS_NULL; // Tombstoned / detached element -> safe null
    }
    auto slice = doc->text_slice(ann->range);
    if (slice.is_err()) {
        return JS_NewString(ctx, "");
    }
    return JS_NewStringLen(ctx, slice.value().data(), slice.value().size());
}

JSValue js_element_set_text_content(JSContext* ctx, JSValueConst this_val, JSValueConst val) {
    auto* state = get_state(ctx);
    auto* op = get_element_opaque(ctx, this_val);
    if (state == nullptr || op == nullptr) {
        return JS_UNDEFINED;
    }
    auto* doc = state->active_doc_for(op->doc_instance_id);
    if (doc == nullptr) {
        return JS_UNDEFINED;
    }
    std::size_t len = 0;
    const char* str = JS_ToCStringLen(ctx, &len, val);
    if (str == nullptr) {
        return JS_EXCEPTION;
    }
    const auto res = doc->replace_annotation_text(op->ann_id, std::string_view(str, len));
    JS_FreeCString(ctx, str);
    if (res.is_ok()) {
        state->dom_mutated = true;
    }
    return JS_UNDEFINED;
}

JSValue js_element_get_attribute(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc < 1) return JS_NULL;
    auto* state = get_state(ctx);
    auto* op = get_element_opaque(ctx, this_val);
    if (state == nullptr || op == nullptr) return JS_NULL;
    auto* doc = state->active_doc_for(op->doc_instance_id);
    if (doc == nullptr) return JS_NULL;
    const auto* ann = doc->annotations().get(op->ann_id);
    if (ann == nullptr) return JS_NULL;

    const char* name = JS_ToCString(ctx, argv[0]);
    if (name == nullptr) return JS_EXCEPTION;
    const auto attr = ann->get_attr(name);
    JS_FreeCString(ctx, name);

    if (!attr.has_value()) {
        return JS_NULL;
    }
    return JS_NewStringLen(ctx, attr->data(), attr->size());
}

JSValue js_element_set_attribute(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc < 2) return JS_UNDEFINED;
    auto* state = get_state(ctx);
    auto* op = get_element_opaque(ctx, this_val);
    if (state == nullptr || op == nullptr) return JS_UNDEFINED;
    auto* doc = state->active_doc_for(op->doc_instance_id);
    if (doc == nullptr) return JS_UNDEFINED;

    const char* name = JS_ToCString(ctx, argv[0]);
    if (name == nullptr) return JS_EXCEPTION;
    const char* value = JS_ToCString(ctx, argv[1]);
    if (value == nullptr) {
        JS_FreeCString(ctx, name);
        return JS_EXCEPTION;
    }
    const auto res = doc->set_annotation_attribute(op->ann_id, name, std::string(value));
    JS_FreeCString(ctx, name);
    JS_FreeCString(ctx, value);
    if (res.is_ok()) {
        state->dom_mutated = true;
    }
    return JS_UNDEFINED;
}

JSValue js_element_add_event_listener(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    if (argc < 2 || !JS_IsFunction(ctx, argv[1])) {
        return JS_UNDEFINED;
    }
    auto* state = get_state(ctx);
    auto* op = get_element_opaque(ctx, this_val);
    if (state == nullptr || op == nullptr) return JS_UNDEFINED;
    auto* doc = state->active_doc_for(op->doc_instance_id);
    if (doc == nullptr || doc->annotations().get(op->ann_id) == nullptr) {
        return JS_UNDEFINED;
    }

    const char* ev = JS_ToCString(ctx, argv[0]);
    if (ev == nullptr) return JS_EXCEPTION;
    std::string event_type(ev);
    JS_FreeCString(ctx, ev);

    state->listeners[op->ann_id].push_back(EventListenerEntry{
        std::move(event_type),
        JS_DupValue(ctx, argv[1])
    });
    return JS_UNDEFINED;
}

JSValue js_document_get_element_by_id(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1) return JS_NULL;
    auto* state = get_state(ctx);
    if (state == nullptr || state->doc == nullptr) return JS_NULL;

    const char* id = JS_ToCString(ctx, argv[0]);
    if (id == nullptr) return JS_EXCEPTION;
    const auto found = state->doc->annotations().find_by_dom_id(id);
    JS_FreeCString(ctx, id);

    if (!found.has_value()) {
        return JS_NULL;
    }
    return make_element_wrapper(*state, *found);
}

JSValue js_document_query_selector(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc < 1) return JS_NULL;
    auto* state = get_state(ctx);
    if (state == nullptr || state->doc == nullptr) return JS_NULL;

    const char* sel = JS_ToCString(ctx, argv[0]);
    if (sel == nullptr) return JS_EXCEPTION;
    const auto found = state->doc->annotations().query_selector_first(sel);
    JS_FreeCString(ctx, sel);

    if (!found.has_value()) {
        return JS_NULL;
    }
    return make_element_wrapper(*state, *found);
}

} // namespace

JSValue make_element_wrapper(RuntimeState& state, core::AnnotationId id) {
    JSValue obj = JS_NewObjectClass(state.ctx, state.element_class_id);
    if (JS_IsException(obj)) {
        return obj;
    }
    auto* opaque = static_cast<DomElementOpaque*>(js_mallocz(state.ctx, sizeof(DomElementOpaque)));
    if (opaque == nullptr) {
        JS_FreeValue(state.ctx, obj);
        return JS_ThrowOutOfMemory(state.ctx);
    }
    opaque->doc_instance_id = state.bound_doc_instance_id;
    opaque->ann_id = id;
    JS_SetOpaque(obj, opaque);
    return obj;
}

void install_dom_proxy(RuntimeState& state) {
    JSClassDef elem_def{};
    elem_def.class_name = "XanaduElement";
    elem_def.finalizer = &element_finalizer;

    JS_NewClassID(state.rt, &state.element_class_id);
    JS_NewClass(state.rt, state.element_class_id, &elem_def);

    JSValue proto = JS_NewObject(state.ctx);

    static const JSCFunctionListEntry kElementProtoFuncs[] = {
        JS_CGETSET_DEF("textContent", &js_element_get_text_content, &js_element_set_text_content),
        JS_CFUNC_DEF("getAttribute", 1, &js_element_get_attribute),
        JS_CFUNC_DEF("setAttribute", 2, &js_element_set_attribute),
        JS_CFUNC_DEF("addEventListener", 2, &js_element_add_event_listener),
    };
    JS_SetPropertyFunctionList(
        state.ctx,
        proto,
        kElementProtoFuncs,
        static_cast<int>(sizeof(kElementProtoFuncs) / sizeof(kElementProtoFuncs[0])));

    JS_SetClassProto(state.ctx, state.element_class_id, proto);

    JSValue global = JS_GetGlobalObject(state.ctx);

    // window === globalThis
    JS_SetPropertyStr(state.ctx, global, "window", JS_DupValue(state.ctx, global));

    // console.log
    JSValue console_obj = JS_NewObject(state.ctx);
    JS_SetPropertyStr(state.ctx, console_obj, "log",
        JS_NewCFunction(state.ctx, &js_console_log, "log", 1));
    JS_SetPropertyStr(state.ctx, global, "console", console_obj);

    // document.getElementById / document.querySelector
    JSValue doc_obj = JS_NewObject(state.ctx);
    JS_SetPropertyStr(state.ctx, doc_obj, "getElementById",
        JS_NewCFunction(state.ctx, &js_document_get_element_by_id, "getElementById", 1));
    JS_SetPropertyStr(state.ctx, doc_obj, "querySelector",
        JS_NewCFunction(state.ctx, &js_document_query_selector, "querySelector", 1));
    JS_SetPropertyStr(state.ctx, global, "document", doc_obj);

    JS_FreeValue(state.ctx, global);
}

} // namespace xanadu::js::detail
