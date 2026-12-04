#include "ui/app.hpp"

#include "ingest/ingest_router.hpp"
#include "ui/theme.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace xanadu::ui {

namespace {

constexpr const char* kTransclusionDndType = "XANADU_SPAN_REF";

void copy_to_buf(char* dst, std::size_t dst_size, std::string_view src) noexcept {
    const std::size_t n = std::min(src.size(), dst_size - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

} // namespace

XanaduApp::XanaduApp(std::filesystem::path db_path)
    : db_path_(std::move(db_path)),
      buffer_store_(std::make_shared<core::BufferStore>()) {

    auto db_res = core::LinkStore::open(db_path_);
    if (db_res.is_ok()) {
        link_store_ = std::make_unique<core::LinkStore>(std::move(db_res.value()));
    } else {
        auto mem_res = core::LinkStore::open(":memory:");
        if (mem_res.is_ok()) {
            link_store_ = std::make_unique<core::LinkStore>(std::move(mem_res.value()));
        }
    }

    fetch_pool_ = std::make_unique<net::AsyncFetchPool>(3);
}

XanaduApp::~XanaduApp() {
    for (auto& p : panes_) {
        p.active_stop_source.request_stop();
        if (p.document && p.document->is_mutable() && link_store_) {
            (void)link_store_->save_xanadu_document(*p.document);
        }
    }
}

void XanaduApp::init_default_workspace() {
    panes_.clear();
    panes_.resize(2);
    panes_[0].pane_id = next_pane_id_++;
    panes_[1].pane_id = next_pane_id_++;

    // Pane 0: Welcome / Xanadu overview snapshot (works completely offline on first launch)
    {
        auto welcome_uri = net::parse_uri("https://xanadu.local/welcome").value();
        auto welcome_doc = core::XanaduDocument::create_immutable_snapshot(
            welcome_uri.canonical_str(),
            "Welcome to xanadu-browser",
            core::DocumentOriginKind::WebHtml,
            "xanadu-browser — Transclusion Workspace\n"
            "Enter any https://, gopher://, file://, or xanadu:// URI in the Omnibar above.\n"
            "Select any passage in this pane and drag it into a xanadu:// synthesis note pane to create a live zero-copy transclusion with glowing Bezier bridge ribbons.\n"
            "Press Ctrl+K to open the Command Palette for pane splitting, new notes, and backlink jumps.\n",
            buffer_store_);
        if (welcome_doc.is_ok()) {
            auto doc = std::move(welcome_doc.value());
            core::StandoffAnnotation h1;
            h1.range = core::LogicalRange{0, 41};
            h1.kind = core::AnnotationKind::Heading;
            h1.level_or_depth = 1;
            h1.tag_name = "h1";
            (void)doc->add_annotation(std::move(h1));

            panes_[0].current_uri = welcome_uri;
            panes_[0].address_input = welcome_uri.canonical_str();
            panes_[0].attach_document(std::move(doc), link_store_.get(), {}, false);
        }
    }

    // Pane 1: Persistent xanadu://notes/scratchpad (restored from SQLite if previously saved)
    open_or_create_xanadu_note(1, "xanadu://notes/scratchpad");

    copy_to_buf(omnibar_buf_, sizeof(omnibar_buf_), panes_[0].address_input);
}

void XanaduApp::open_or_create_xanadu_note(std::size_t pane_idx, const std::string& canonical_uri) {
    if (pane_idx >= panes_.size()) return;
    auto parsed = net::parse_uri(canonical_uri);
    if (parsed.is_err()) return;

    auto& pane = panes_[pane_idx];
    pane.current_uri = parsed.value();
    pane.address_input = canonical_uri;
    pane.is_loading = false;

    std::unique_ptr<core::XanaduDocument> note;
    if (link_store_) {
        auto loaded = link_store_->load_xanadu_document(canonical_uri, buffer_store_);
        if (loaded.is_ok()) {
            note = std::move(loaded.value());
        }
    }
    if (!note) {
        note = core::XanaduDocument::create_mutable_note(canonical_uri, "Synthesis Note", buffer_store_);
        (void)note->insert_utf8(0, "# Synthesis Note\nDrop passages from any HTTPS or Gopher pane here to transclude.\n\n");
        if (link_store_) {
            (void)link_store_->save_xanadu_document(*note);
        }
    }
    pane.attach_document(std::move(note), link_store_.get(), {}, false);
}

void XanaduApp::navigate_pane(std::size_t pane_idx, std::string_view raw_uri, bool push_history) {
    if (pane_idx >= panes_.size()) return;
    auto parsed_res = net::parse_uri(raw_uri);
    if (parsed_res.is_err()) {
        // Convenience: prepend https:// if user typed a bare domain
        std::string guessed = "https://";
        guessed.append(raw_uri);
        parsed_res = net::parse_uri(guessed);
        if (parsed_res.is_err()) {
            panes_[pane_idx].status_message = "Invalid URI";
            return;
        }
    }

    const auto& uri = parsed_res.value();
    auto& pane = panes_[pane_idx];

    // Cancel any in-flight fetch on this pane
    pane.active_stop_source.request_stop();
    pane.active_stop_source = std::stop_source{};
    pane.active_nav_seq = next_nav_seq_++;
    pane.address_input = uri.canonical_str(true);
    pane.current_uri = uri;

    if (push_history) {
        if (pane.history_index >= 0 && static_cast<std::size_t>(pane.history_index + 1) < pane.history.size()) {
            pane.history.resize(static_cast<std::size_t>(pane.history_index + 1));
        }
        pane.history.push_back(pane.address_input);
        pane.history_index = static_cast<int>(pane.history.size()) - 1;
    }

    if (pane_idx == active_pane_idx_) {
        copy_to_buf(omnibar_buf_, sizeof(omnibar_buf_), pane.address_input);
    }

    if (uri.scheme == net::Scheme::Xanadu) {
        open_or_create_xanadu_note(pane_idx, uri.canonical_str());
        return;
    }

    pane.is_loading = true;
    pane.status_message = "Loading " + uri.canonical_str() + "...";
    fetch_pool_->enqueue(net::FetchRequest{
        pane.pane_id,
        pane.active_nav_seq,
        uri,
        pane.active_stop_source.get_token(),
        std::nullopt
    });
}

void XanaduApp::process_async_completions() {
    auto batch = fetch_pool_->drain_completed();
    for (auto& comp : batch) {
        auto it = std::find_if(panes_.begin(), panes_.end(), [&](const PaneState& p) {
            return p.pane_id == comp.request_id;
        });
        if (it == panes_.end() || it->active_nav_seq != comp.navigation_seq) {
            continue; // Stale navigation response; safely discard
        }

        it->is_loading = false;
        if (comp.result.is_err()) {
            it->status_message = "Fetch error: " + comp.result.error().message;
            continue;
        }

        const auto& resp = comp.result.value();
        it->current_uri = resp.final_uri;
        it->address_input = resp.final_uri.canonical_str();
        auto ingested = ingest::ingest_response(resp, buffer_store_);
        if (ingested.is_err()) {
            it->status_message = "Ingest error";
            continue;
        }

        auto& out = ingested.value();
        if (link_store_ && out.document && !out.outbound_links.empty()) {
            std::vector<std::pair<core::SpanRef, std::pair<core::SpanRef, core::LinkType>>> links;
            links.reserve(out.outbound_links.size());
            for (const auto& ol : out.outbound_links) {
                links.push_back({
                    core::SpanRef{out.document->id(), ol.source_range.start_byte, ol.source_range.length()},
                    {core::SpanRef{core::DocumentId{ol.target_canonical_uri}, 0, 0}, core::LinkType::Hyperlink}
                });
            }
            (void)link_store_->replace_document_outbound_links(out.document->id(), links);
        }

        it->status_message = "Loaded (" + out.detected_encoding + ")";
        it->attach_document(
            std::move(out.document),
            link_store_.get(),
            out.inline_scripts,
            inspector_settings_.run_page_scripts);
    }
}

void XanaduApp::perform_transclusion(std::size_t target_pane_idx, const TransclusionDragPayload& payload) {
    if (target_pane_idx >= panes_.size()) return;
    auto& target_pane = panes_[target_pane_idx];
    if (!target_pane.document || !target_pane.document->is_mutable()) {
        return;
    }

    const core::SpanRef foreign{
        core::DocumentId{payload.source_doc_id},
        payload.byte_offset,
        payload.byte_length
    };
    const std::uint32_t insert_pos = target_pane.document->byte_length();
    if (target_pane.document->transclude(insert_pos, foreign).is_ok()) {
        (void)target_pane.document->insert_utf8(target_pane.document->byte_length(), "\n\n");
        if (link_store_) {
            (void)link_store_->save_xanadu_document(*target_pane.document);
        }
        target_pane.status_message = "Transcluded " + std::to_string(payload.byte_length) + " bytes";
    }
}

void XanaduApp::render_omnibar() {
    const auto& active = panes_[active_pane_idx_];
    const auto badge = badge_for_scheme(active.current_uri.scheme);

    ImGui::PushStyleColor(ImGuiCol_Button, badge.bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, badge.bg);
    ImGui::PushStyleColor(ImGuiCol_Text, badge.fg);
    ImGui::Button(badge.label);
    ImGui::PopStyleColor(3);

    ImGui::SameLine();
    if (ImGui::Button("<") && active.history_index > 0) {
        auto& p = panes_[active_pane_idx_];
        --p.history_index;
        navigate_pane(active_pane_idx_, p.history[static_cast<std::size_t>(p.history_index)], false);
    }
    ImGui::SameLine();
    if (ImGui::Button(">") && active.history_index >= 0 &&
        static_cast<std::size_t>(active.history_index + 1) < active.history.size()) {
        auto& p = panes_[active_pane_idx_];
        ++p.history_index;
        navigate_pane(active_pane_idx_, p.history[static_cast<std::size_t>(p.history_index)], false);
    }

    ImGui::SameLine();
    const float right_buttons_w = 220.0f;
    ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - right_buttons_w));
    if (ImGui::InputTextWithHint("##Omnibar", "https://, gopher://, file://, xanadu://...",
            omnibar_buf_, sizeof(omnibar_buf_), ImGuiInputTextFlags_EnterReturnsTrue)) {
        navigate_pane(active_pane_idx_, omnibar_buf_, true);
    }

    ImGui::SameLine();
    if (ImGui::Button("Go")) {
        navigate_pane(active_pane_idx_, omnibar_buf_, true);
    }
    ImGui::SameLine();
    if (ImGui::Button("+Pane") && panes_.size() < 3) {
        PaneState np;
        np.pane_id = next_pane_id_++;
        panes_.push_back(std::move(np));
        open_or_create_xanadu_note(panes_.size() - 1, "xanadu://notes/pane-" + std::to_string(panes_.size()));
    }
    ImGui::SameLine();
    if (ImGui::Button(inspector_settings_.open ? "Hide Insp" : "Inspector")) {
        inspector_settings_.open = !inspector_settings_.open;
    }
}

void XanaduApp::render_pane(std::size_t pane_idx, float width_px) {
    auto& pane = panes_[pane_idx];
    const bool is_active = (pane_idx == active_pane_idx_);

    ImGui::PushID(static_cast<int>(pane.pane_id));
    if (is_active) {
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.34f, 0.65f, 1.00f, 0.85f));
    }

    ImGui::BeginChild("##PaneContainer", ImVec2(width_px, 0.0f), ImGuiChildFlags_Borders);
    if (is_active) {
        ImGui::PopStyleColor();
    }

    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        active_pane_idx_ = pane_idx;
        copy_to_buf(omnibar_buf_, sizeof(omnibar_buf_), pane.address_input);
    }

    // Pane header bar
    const auto badge = badge_for_scheme(pane.current_uri.scheme);
    ImGui::TextColored(badge.fg, "[%s]", badge.label);
    ImGui::SameLine();
    ImGui::TextUnformatted(pane.document ? pane.document->title().c_str() : "(Empty)");
    if (pane.is_loading) {
        ImGui::SameLine();
        ImGui::TextDisabled("(Loading...)");
    }

    // Drag button when a text range is selected (supports dragging into any xanadu:// pane)
    if (pane.selection_range.has_value() && pane.document) {
        ImGui::SameLine();
        ImGui::SmallButton("Drag Transclusion");
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            auto spans_res = pane.document->piece_table().resolve_to_origin_spans(*pane.selection_range);
            if (spans_res.is_ok() && !spans_res.value().empty()) {
                const auto& first_span = spans_res.value().front();
                TransclusionDragPayload payload;
                payload.source_doc_id = first_span.doc_id.value;
                payload.byte_offset = first_span.byte_offset;
                payload.byte_length = first_span.byte_length;
                if (auto preview = pane.document->text_slice(*pane.selection_range); preview.is_ok()) {
                    payload.preview_text = preview.value().substr(0, 64);
                }
                active_drag_payload_ = payload;
                int dummy = 1;
                ImGui::SetDragDropPayload(kTransclusionDndType, &dummy, sizeof(dummy));
                ImGui::Text("Transclude: \"%s...\"", payload.preview_text.c_str());
            }
            ImGui::EndDragDropSource();
        }
    }
    ImGui::Separator();

    // Scrollable document canvas
    const float footer_reserve = (pane.document && pane.document->is_mutable()) ? 36.0f : 0.0f;
    ImGui::BeginChild("##DocScroll", ImVec2(0.0f, -footer_reserve), ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);

    if (pane.pending_scroll_target_y.has_value()) {
        ImGui::SetScrollY(*pane.pending_scroll_target_y);
        pane.pending_scroll_target_y.reset();
    }

    const ImVec2 win_pos = ImGui::GetWindowPos();
    const ImVec2 win_size = ImGui::GetWindowSize();
    const float scroll_y = ImGui::GetScrollY();
    pane.viewport_geom = layout::PaneViewportGeometry{
        layout::Rect{win_pos.x, win_pos.y, win_size.x, win_size.y},
        scroll_y
    };

    pane.ensure_layout_up_to_date(
        layout_engine_,
        font_manager_,
        std::max(120.0f, win_size.x - 16.0f),
        inspector_settings_.layer_mask(),
        inspector_settings_.reader_hide_chrome);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();

    // Reserve full virtual document height so ImGui scrollbar works natively
    ImGui::Dummy(ImVec2(std::max(1.0f, win_size.x - 16.0f), std::max(1.0f, pane.layout_cache.total_height)));

    // Drag-and-drop target on mutable xanadu:// notes
    if (pane.document && pane.document->is_mutable() && ImGui::BeginDragDropTarget()) {
        if (ImGui::AcceptDragDropPayload(kTransclusionDndType) != nullptr && active_drag_payload_.has_value()) {
            perform_transclusion(pane_idx, *active_drag_payload_);
            active_drag_payload_.reset();
        }
        ImGui::EndDragDropTarget();
    }

    // Draw background decorations (highlights, code blocks, blockquote/transclusion bars)
    for (const auto& dec : pane.layout_cache.decorations) {
        const ImVec2 p0(origin.x + dec.doc_rect.x, origin.y + dec.doc_rect.y);
        const ImVec2 p1(origin.x + dec.doc_rect.right(), origin.y + dec.doc_rect.bottom());
        if (p1.y < win_pos.y || p0.y > win_pos.y + win_size.y) {
            continue; // Simple vertical viewport culling
        }
        if (dec.fill_rgba != 0) {
            dl->AddRectFilled(p0, p1, rgba_to_imu32(dec.fill_rgba), 3.0f);
        }
        if (dec.border_rgba != 0 && dec.border_thickness > 0.0f) {
            dl->AddRect(p0, p1, rgba_to_imu32(dec.border_rgba), 3.0f, 0, dec.border_thickness);
        }
    }

    // Draw selection highlight
    if (pane.selection_range.has_value() && !pane.selection_range->empty()) {
        const auto sel_rects = pane.layout_cache.span_rects.rects_for_logical_range(*pane.selection_range, font_manager_);
        for (const auto& r : sel_rects) {
            dl->AddRectFilled(
                ImVec2(origin.x + r.x, origin.y + r.y),
                ImVec2(origin.x + r.right(), origin.y + r.bottom()),
                IM_COL32(88, 166, 255, 85), 2.0f);
        }
    }

    // Draw text runs and handle link clicks / JS click events
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool win_hovered = ImGui::IsWindowHovered();
    std::string clicked_href;
    std::optional<core::AnnotationId> clicked_elem_id;

    for (const auto& run : pane.layout_cache.text_runs) {
        const ImVec2 p0(origin.x + run.doc_rect.x, origin.y + run.doc_rect.y);
        const ImVec2 p1(origin.x + run.doc_rect.right(), origin.y + run.doc_rect.bottom());
        if (p1.y < win_pos.y || p0.y > win_pos.y + win_size.y) {
            continue;
        }

        ImFont* font = font_manager_.font_for_role(run.font_role);
        const float font_sz = font_manager_.font_size_for_role(run.font_role);
        const ImU32 col = rgba_to_imu32(run.rgba_color);
        dl->AddText(font, font_sz, p0, col, run.text.data(), run.text.data() + run.text.size());

        if (run.underline) {
            dl->AddLine(ImVec2(p0.x, p1.y - 2.0f), ImVec2(p1.x, p1.y - 2.0f), col, 1.0f);
        }

        if (win_hovered && mouse.x >= p0.x && mouse.x <= p1.x && mouse.y >= p0.y && mouse.y <= p1.y) {
            if (!run.href.empty()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                    (!pane.selection_range.has_value() || pane.selection_range->empty())) {
                    clicked_href = run.href;
                }
            }
            if (run.element_annotation_id.has_value() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                clicked_elem_id = run.element_annotation_id;
            }
        }
    }

    // Mouse drag selection inside document
    if (win_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const auto off = pane.layout_cache.span_rects.hit_test_byte_offset(
            mouse.x - origin.x, mouse.y - origin.y, font_manager_);
        pane.selection_anchor = off;
        pane.selection_range.reset();
    } else if (pane.selection_anchor.has_value() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.0f)) {
        const auto cur = pane.layout_cache.span_rects.hit_test_byte_offset(
            mouse.x - origin.x, mouse.y - origin.y, font_manager_);
        if (cur.has_value()) {
            const std::uint32_t a = std::min(*pane.selection_anchor, *cur);
            const std::uint32_t b = std::max(*pane.selection_anchor, *cur);
            if (a < b) {
                pane.selection_range = core::LogicalRange{a, b};
            }
        }
    }

    ImGui::EndChild(); // ##DocScroll

    // Mutable xanadu:// note quick-append bar
    if (pane.document && pane.document->is_mutable()) {
        char note_buf[512]{};
        copy_to_buf(note_buf, sizeof(note_buf), pane.note_append_input);
        ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - 68.0f));
        const bool submitted = ImGui::InputTextWithHint(
            "##NoteAppend", "Append note text...", note_buf, sizeof(note_buf), ImGuiInputTextFlags_EnterReturnsTrue);
        pane.note_append_input = note_buf;
        ImGui::SameLine();
        if ((submitted || ImGui::Button("Add")) && !pane.note_append_input.empty()) {
            (void)pane.document->insert_utf8(pane.document->byte_length(), pane.note_append_input + "\n");
            pane.note_append_input.clear();
            if (link_store_) {
                (void)link_store_->save_xanadu_document(*pane.document);
            }
        }
    }

    ImGui::EndChild(); // ##PaneContainer
    ImGui::PopID();

    // Deferred actions after child window closes
    if (clicked_elem_id.has_value() && pane.js_context) {
        const auto js_res = pane.js_context->dispatch_event(*clicked_elem_id, "click");
        pane.last_js_stats = js_res.stats;
    }
    if (!clicked_href.empty()) {
        navigate_pane(pane_idx, clicked_href, true);
    }
}

void XanaduApp::render_status_bar() {
    const auto& active = panes_[active_pane_idx_];
    std::string span_str = "(no selection)";
    if (active.document) {
        if (active.selection_range.has_value()) {
            span_str = active.document->id().value + " [" +
                       std::to_string(active.selection_range->start_byte) + ".." +
                       std::to_string(active.selection_range->end_byte) + "]";
        } else {
            span_str = active.document->id().value;
        }
    }
    const double js_kb = static_cast<double>(active.last_js_stats.memory_used_bytes) / 1024.0;
    ImGui::Text("Span: %s  |  QuickJS: %.1f KiB (%.2f ms)  |  %s",
        span_str.c_str(), js_kb, active.last_js_stats.last_exec_ms, active.status_message.c_str());
}

void XanaduApp::render_frame() {
    process_async_completions();

    // Global shortcut: Ctrl+K opens Command Palette
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_K)) {
        command_palette_.open();
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##XanaduMainShell", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus);

    render_omnibar();
    ImGui::Separator();

    const float status_h = 26.0f;
    const float inspector_w = inspector_settings_.open ? 288.0f : 0.0f;
    const ImVec2 canvas_origin = ImGui::GetCursorScreenPos();
    const float canvas_w = std::max(200.0f, ImGui::GetContentRegionAvail().x - inspector_w);
    const float canvas_h = std::max(100.0f, ImGui::GetContentRegionAvail().y - status_h - 6.0f);

    // Multi-pane transpointing canvas
    ImGui::BeginChild("##TranspointingCanvas", ImVec2(canvas_w, canvas_h), ImGuiChildFlags_None);
    const float bridge_gutter = 44.0f;
    const float total_gutters = panes_.size() > 1 ? bridge_gutter * static_cast<float>(panes_.size() - 1) : 0.0f;
    const float pane_w = std::max(160.0f, (canvas_w - total_gutters) / static_cast<float>(panes_.size()));

    for (std::size_t i = 0; i < panes_.size(); ++i) {
        if (i > 0) {
            ImGui::SameLine(0.0f, bridge_gutter);
        }
        render_pane(i, pane_w);
    }
    ImGui::EndChild();

    // Right collapsible Inspector
    if (inspector_settings_.open && link_store_) {
        ImGui::SameLine();
        inspector_panel_.render(&panes_[active_pane_idx_], *link_store_, inspector_settings_,
            [this](const std::string& uri) {
                navigate_pane(active_pane_idx_, uri, true);
            });
    }

    // Draw live Bezier transpointing ribbons clipped strictly to the pane canvas
    if (link_store_) {
        bridge_renderer_.render_bridges(
            panes_,
            *link_store_,
            font_manager_,
            canvas_origin,
            ImVec2(canvas_origin.x + canvas_w, canvas_origin.y + canvas_h));
    }

    ImGui::Separator();
    render_status_bar();

    // Command Palette modal
    if (command_palette_.is_open()) {
        std::vector<CommandAction> actions;
        actions.push_back({"New Synthesis Note (xanadu://notes/new)", "", [this]() {
            open_or_create_xanadu_note(active_pane_idx_, "xanadu://notes/note-" + std::to_string(next_nav_seq_++));
        }});
        actions.push_back({"Split Pane (Add Pane)", "", [this]() {
            if (panes_.size() < 3) {
                PaneState np;
                np.pane_id = next_pane_id_++;
                panes_.push_back(std::move(np));
                open_or_create_xanadu_note(panes_.size() - 1, "xanadu://notes/pane-" + std::to_string(panes_.size()));
            }
        }});
        actions.push_back({"Toggle Right Inspector", "", [this]() {
            inspector_settings_.open = !inspector_settings_.open;
        }});
        actions.push_back({"Toggle Reader Mode (Hide Chrome)", "", [this]() {
            inspector_settings_.reader_hide_chrome = !inspector_settings_.reader_hide_chrome;
        }});
        actions.push_back({"Open Floodgap Gopherhole (gopher://gopher.floodgap.com/)", "", [this]() {
            navigate_pane(active_pane_idx_, "gopher://gopher.floodgap.com/", true);
        }});
        command_palette_.render(actions);
    }

    ImGui::End();
}

int XanaduApp::run() {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow(
        "xanadu-browser", 1360, 820, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window == nullptr) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    if (renderer == nullptr) {
        std::fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    apply_xanadu_dark_theme();
    font_manager_.load_fonts();

    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    init_default_workspace();

    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) {
                running = false;
            }
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                event.window.windowID == SDL_GetWindowID(window)) {
                running = false;
            }
        }

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        render_frame();

        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 14, 17, 22, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
    }

    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

} // namespace xanadu::ui
