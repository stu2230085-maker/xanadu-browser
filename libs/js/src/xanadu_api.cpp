#include "xanadu_api.hpp"

#include <xanadu/core/annotation.hpp>
#include <xanadu/core/span.hpp>

namespace xanadu::js::detail {

namespace {

RuntimeState* get_state(JSContext* ctx) noexcept {
    return static_cast<RuntimeState*>(JS_GetContextOpaque(ctx));
}

// window.xanadu.getBacklinks() -> Array<{ linkId, sourceDocId, sourceOffset, sourceLength, targetOffset, targetLength, linkType }>
JSValue js_xanadu_get_backlinks(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto* state = get_state(ctx);
    JSValue arr = JS_NewArray(ctx);
    if (JS_IsException(arr)) {
        return arr;
    }
    if (state == nullptr || state->doc == nullptr || state->link_store == nullptr) {
        return arr;
    }

    auto res = state->link_store->get_backlinks(state->doc->id());
    if (res.is_err()) {
        return arr;
    }

    const auto& links = res.value();
    for (std::uint32_t i = 0; i < links.size(); ++i) {
        const auto& rec = links[i];
        JSValue obj = JS_NewObject(ctx);
        if (JS_IsException(obj)) {
            JS_FreeValue(ctx, arr);
            return obj;
        }
        JS_SetPropertyStr(ctx, obj, "linkId", JS_NewInt64(ctx, rec.link_id));
        JS_SetPropertyStr(ctx, obj, "sourceDocId", JS_NewStringLen(ctx, rec.source.doc_id.value.data(), rec.source.doc_id.value.size()));
        JS_SetPropertyStr(ctx, obj, "sourceOffset", JS_NewUint32(ctx, rec.source.byte_offset));
        JS_SetPropertyStr(ctx, obj, "sourceLength", JS_NewUint32(ctx, rec.source.byte_length));
        JS_SetPropertyStr(ctx, obj, "targetOffset", JS_NewUint32(ctx, rec.target.byte_offset));
        JS_SetPropertyStr(ctx, obj, "targetLength", JS_NewUint32(ctx, rec.target.byte_length));
        JS_SetPropertyStr(ctx, obj, "linkType", JS_NewInt32(ctx, static_cast<int>(rec.type)));
        JS_SetPropertyUint32(ctx, arr, i, obj);
    }
    return arr;
}

// window.xanadu.transclude({ docId, offset, length }, insertAtOffset?) -> boolean
JSValue js_xanadu_transclude(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* state = get_state(ctx);
    if (state == nullptr || state->doc == nullptr || argc < 1 || !JS_IsObject(argv[0])) {
        return JS_FALSE;
    }

    JSValue j_doc_id = JS_GetPropertyStr(ctx, argv[0], "docId");
    JSValue j_offset = JS_GetPropertyStr(ctx, argv[0], "offset");
    JSValue j_length = JS_GetPropertyStr(ctx, argv[0], "length");

    const char* doc_id_c = JS_ToCString(ctx, j_doc_id);
    std::uint32_t offset = 0;
    std::uint32_t length = 0;
    const int rc_off = JS_ToUint32(ctx, &offset, j_offset);
    const int rc_len = JS_ToUint32(ctx, &length, j_length);

    JS_FreeValue(ctx, j_doc_id);
    JS_FreeValue(ctx, j_offset);
    JS_FreeValue(ctx, j_length);

    if (doc_id_c == nullptr || rc_off != 0 || rc_len != 0) {
        if (doc_id_c != nullptr) JS_FreeCString(ctx, doc_id_c);
        return JS_FALSE;
    }

    core::SpanRef foreign{core::DocumentId{doc_id_c}, offset, length};
    JS_FreeCString(ctx, doc_id_c);

    std::uint32_t insert_at = state->doc->byte_length();
    if (argc >= 2) {
        (void)JS_ToUint32(ctx, &insert_at, argv[1]);
    }

    auto res = state->doc->transclude(insert_at, foreign);
    if (res.is_err()) {
        return JS_FALSE;
    }
    state->dom_mutated = true;

    if (state->link_store != nullptr) {
        const core::SpanRef src{state->doc->id(), insert_at, foreign.byte_length};
        (void)state->link_store->put_link(src, foreign, core::LinkType::Transclusion);
        state->links_mutated = true;
    }
    return JS_TRUE;
}

// window.xanadu.annotate(startByte, endByte, tag) -> boolean
JSValue js_xanadu_annotate(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* state = get_state(ctx);
    if (state == nullptr || state->doc == nullptr || argc < 3) {
        return JS_FALSE;
    }

    std::uint32_t start = 0;
    std::uint32_t end = 0;
    if (JS_ToUint32(ctx, &start, argv[0]) != 0 || JS_ToUint32(ctx, &end, argv[1]) != 0) {
        return JS_FALSE;
    }
    const char* tag_c = JS_ToCString(ctx, argv[2]);
    if (tag_c == nullptr) {
        return JS_FALSE;
    }

    core::StandoffAnnotation ann;
    ann.range = core::LogicalRange{start, end};
    ann.kind = core::AnnotationKind::UserHighlight;
    ann.layer = core::AnnotationLayer::UserNotes;
    ann.marker_or_note = tag_c;
    ann.tag_name = "mark";
    JS_FreeCString(ctx, tag_c);

    auto added = state->doc->add_annotation(std::move(ann));
    if (added.is_err()) {
        return JS_FALSE;
    }
    state->dom_mutated = true;
    return JS_TRUE;
}

} // namespace

void install_xanadu_api(RuntimeState& state) {
    JSValue global = JS_GetGlobalObject(state.ctx);
    JSValue xanadu_obj = JS_NewObject(state.ctx);

    JS_SetPropertyStr(state.ctx, xanadu_obj, "getBacklinks",
        JS_NewCFunction(state.ctx, &js_xanadu_get_backlinks, "getBacklinks", 0));
    JS_SetPropertyStr(state.ctx, xanadu_obj, "transclude",
        JS_NewCFunction(state.ctx, &js_xanadu_transclude, "transclude", 2));
    JS_SetPropertyStr(state.ctx, xanadu_obj, "annotate",
        JS_NewCFunction(state.ctx, &js_xanadu_annotate, "annotate", 3));

    JS_SetPropertyStr(state.ctx, global, "xanadu", xanadu_obj);
    JS_FreeValue(state.ctx, global);
}

} // namespace xanadu::js::detail
