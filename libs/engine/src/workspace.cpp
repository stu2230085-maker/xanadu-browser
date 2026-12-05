#include <xanadu/engine/workspace.hpp>

#include <xanadu/protocols/ingest_router.hpp>

#include <algorithm>
#include <cctype>

namespace xanadu::engine {

namespace {

bool is_onion_uri(const net::ParsedUri& uri) noexcept {
    return privacy::is_onion_host(uri.host);
}

bool is_synthetic_xanadu_view(const net::ParsedUri& uri) noexcept {
    return uri.scheme == net::Scheme::Xanadu &&
           (uri.host == "search" || uri.host == "graph");
}

std::string extract_query_param(std::string_view query, std::string_view key) {
    while (!query.empty()) {
        const auto amp = query.find('&');
        const auto part = query.substr(0, amp);
        if (const auto eq = part.find('='); eq != std::string_view::npos) {
            if (part.substr(0, eq) == key) {
                std::string raw(part.substr(eq + 1));
                for (char& c : raw) {
                    if (c == '+') c = ' ';
                }
                return net::percent_decode(raw);
            }
        }
        if (amp == std::string_view::npos) break;
        query.remove_prefix(amp + 1);
    }
    return {};
}

} // namespace

Workspace::Workspace(std::filesystem::path db_path, std::size_t fetch_workers)
    : db_path_(std::move(db_path)),
      buffer_store_(std::make_shared<core::BufferStore>()),
      privacy_manager_(std::make_shared<privacy::PrivacyManager>()),
      image_cache_(std::make_shared<media::ImageCache>()) {

    if (auto db_res = core::LinkStore::open(db_path_); db_res.is_ok()) {
        link_store_ = std::make_unique<core::LinkStore>(std::move(db_res.value()));
    } else if (auto mem_res = core::LinkStore::open(":memory:"); mem_res.is_ok()) {
        link_store_ = std::make_unique<core::LinkStore>(std::move(mem_res.value()));
    }

    if (auto ses_res = SessionStore::open(db_path_); ses_res.is_ok()) {
        session_store_ = std::make_unique<SessionStore>(std::move(ses_res.value()));
    } else if (auto mem_ses = SessionStore::open(":memory:"); mem_ses.is_ok()) {
        session_store_ = std::make_unique<SessionStore>(std::move(mem_ses.value()));
    }

    if (auto srch_res = search::SearchIndex::open(db_path_); srch_res.is_ok()) {
        search_index_ = std::make_unique<search::SearchIndex>(std::move(srch_res.value()));
    } else if (auto mem_srch = search::SearchIndex::open(":memory:"); mem_srch.is_ok()) {
        search_index_ = std::make_unique<search::SearchIndex>(std::move(mem_srch.value()));
    }

    if (auto tofu_res = net::TofuCertStore::open(db_path_); tofu_res.is_ok()) {
        tofu_store_ = std::make_shared<net::TofuCertStore>(std::move(tofu_res.value()));
    } else if (auto mem_tofu = net::TofuCertStore::open(":memory:"); mem_tofu.is_ok()) {
        tofu_store_ = std::make_shared<net::TofuCertStore>(std::move(mem_tofu.value()));
    }

    if (auto snap_res = versioning::SnapshotStore::open(db_path_); snap_res.is_ok()) {
        snapshot_store_ = std::make_unique<versioning::SnapshotStore>(std::move(snap_res.value()));
    } else if (auto mem_snap = versioning::SnapshotStore::open(":memory:"); mem_snap.is_ok()) {
        snapshot_store_ = std::make_unique<versioning::SnapshotStore>(std::move(mem_snap.value()));
    }

    fetch_pool_ = std::make_unique<net::AsyncFetchPool>(
        fetch_workers, net::FetchOptions{}, privacy_manager_, tofu_store_);

    image_worker_ = std::thread([this]() { image_worker_loop(); });
    tor_control_worker_ = std::thread([this]() { tor_control_worker_loop(); });
}

Workspace::~Workspace() {
    {
        std::lock_guard<std::mutex> lock(tor_control_mutex_);
        tor_control_worker_stop_ = true;
    }
    tor_control_cv_.notify_all();
    if (tor_control_worker_.joinable()) {
        tor_control_worker_.join();
    }

    {
        std::lock_guard<std::mutex> lock(image_queue_mutex_);
        image_worker_stop_ = true;
    }
    image_queue_cv_.notify_all();
    if (image_worker_.joinable()) {
        image_worker_.join();
    }

    for (auto& pane : panes_) {
        for (auto& tab : pane.tabs()) {
            tab.active_stop_source.request_stop();
            if (tab.document && tab.document->is_mutable() && link_store_) {
                (void)link_store_->save_xanadu_document(*tab.document);
            }
        }
    }
}

void Workspace::init_default_workspace() {
    panes_.clear();
    panes_.emplace_back(next_pane_id_++);
    panes_.emplace_back(next_pane_id_++);
    active_pane_idx_ = 0;

    auto& tab0 = panes_[0].add_tab(next_tab_id_++, true);
    {
        auto welcome_uri = net::parse_uri("https://xanadu.local/welcome").value();
        auto welcome_doc = core::XanaduDocument::create_immutable_snapshot(
            welcome_uri.canonical_str(),
            "Welcome to xanadu-browser",
            core::DocumentOriginKind::WebHtml,
            "xanadu-browser — Transclusion Workspace\n"
            "Enter any https://, gopher://, gemini://, file://, or xanadu:// URI in the Omnibar above.\n"
            "Select any passage in this pane and drag it into a xanadu:// synthesis note pane to create a live zero-copy transclusion with glowing Bezier bridge ribbons.\n"
            "Press Ctrl+K for Command Palette, Ctrl+Shift+F for Full-Text Search, Ctrl+Shift+G for the Knowledge Graph, or 'f' for Vim link hints.\n",
            buffer_store_);
        if (welcome_doc.is_ok()) {
            auto doc = std::move(welcome_doc.value());
            core::StandoffAnnotation h1;
            h1.range = core::LogicalRange{0, 41};
            h1.kind = core::AnnotationKind::Heading;
            h1.level_or_depth = 1;
            h1.tag_name = "h1";
            (void)doc->add_annotation(std::move(h1));

            tab0.current_uri = welcome_uri;
            tab0.address_input = welcome_uri.canonical_str();
            tab0.history.push(tab0.address_input);
            tab0.attach_document(std::move(doc), link_store_.get(), {}, false);
        }
    }

    (void)panes_[1].add_tab(next_tab_id_++, true);
    open_or_create_xanadu_note(1, 0, "xanadu://notes/scratchpad");
}

bool Workspace::restore_session_or_default() {
    if (!session_store_) {
        init_default_workspace();
        return false;
    }
    auto loaded = session_store_->load_session();
    if (loaded.is_err() || loaded.value().tabs.empty()) {
        init_default_workspace();
        return false;
    }

    const auto& snap = loaded.value();
    const std::size_t count = std::clamp<std::size_t>(snap.pane_count, 1, 3);
    panes_.clear();
    for (std::size_t i = 0; i < count; ++i) {
        panes_.emplace_back(next_pane_id_++);
    }

    for (const auto& entry : snap.tabs) {
        const std::size_t p_idx = std::min(entry.pane_index, panes_.size() - 1);
        auto& tab = panes_[p_idx].add_tab(next_tab_id_++, entry.is_active_in_pane);
        const std::size_t t_idx = panes_[p_idx].tabs().size() - 1;
        if (!entry.canonical_uri.empty()) {
            if (entry.canonical_uri == "https://xanadu.local/welcome") {
                tab.current_uri = net::parse_uri(entry.canonical_uri).value();
                tab.address_input = entry.canonical_uri;
                tab.history.push(entry.canonical_uri);
            } else {
                navigate_tab(p_idx, t_idx, entry.canonical_uri, true);
            }
        }
    }

    // Guarantee every pane has at least 1 tab
    for (std::size_t i = 0; i < panes_.size(); ++i) {
        if (panes_[i].tabs().empty()) {
            (void)panes_[i].add_tab(next_tab_id_++, true);
            open_or_create_xanadu_note(i, 0, "xanadu://notes/pane-" + std::to_string(i + 1));
        }
    }

    active_pane_idx_ = std::min(snap.active_pane_index, panes_.size() - 1);
    return true;
}

void Workspace::save_session() {
    if (!session_store_) return;
    SessionSnapshot snap;
    snap.pane_count = panes_.size();
    snap.active_pane_index = active_pane_idx_;

    for (std::size_t p = 0; p < panes_.size(); ++p) {
        const auto& pane = panes_[p];
        std::size_t saved_t_idx = 0;
        for (std::size_t t = 0; t < pane.tabs().size(); ++t) {
            const auto& tab = pane.tabs()[t];
            // Privacy rule: never persist ephemeral Tor / .onion tabs unless explicitly opted in
            if (!settings_.persist_tor_history && (tab.ephemeral_tor_session || is_onion_uri(tab.current_uri))) {
                continue;
            }
            if (tab.address_input.empty()) continue;
            snap.tabs.push_back(SavedTabEntry{
                p,
                saved_t_idx++,
                tab.address_input,
                t == pane.active_tab_index()
            });
        }
    }
    (void)session_store_->save_session(snap);
}

void Workspace::set_active_pane_index(std::size_t idx) noexcept {
    if (panes_.empty()) {
        active_pane_idx_ = 0;
        return;
    }
    active_pane_idx_ = std::min(idx, panes_.size() - 1);
}

TabState* Workspace::active_tab() noexcept {
    if (panes_.empty()) return nullptr;
    return panes_[std::min(active_pane_idx_, panes_.size() - 1)].active_tab();
}

const TabState* Workspace::active_tab() const noexcept {
    if (panes_.empty()) return nullptr;
    return panes_[std::min(active_pane_idx_, panes_.size() - 1)].active_tab();
}

std::size_t Workspace::add_pane(std::string_view initial_note_uri) {
    if (panes_.size() >= 3) {
        return panes_.size() - 1;
    }
    panes_.emplace_back(next_pane_id_++);
    const std::size_t p_idx = panes_.size() - 1;
    (void)panes_[p_idx].add_tab(next_tab_id_++, true);
    const std::string uri = initial_note_uri.empty()
        ? ("xanadu://notes/pane-" + std::to_string(panes_.size()))
        : std::string(initial_note_uri);
    open_or_create_xanadu_note(p_idx, 0, uri);
    return p_idx;
}

TabState* Workspace::new_tab_in_pane(std::size_t pane_idx, std::string_view initial_uri) {
    if (pane_idx >= panes_.size()) return nullptr;
    auto& tab = panes_[pane_idx].add_tab(next_tab_id_++, true);
    const std::size_t t_idx = panes_[pane_idx].tabs().size() - 1;
    if (!initial_uri.empty()) {
        navigate_tab(pane_idx, t_idx, initial_uri, true);
    } else {
        open_or_create_xanadu_note(pane_idx, t_idx, "xanadu://notes/tab-" + std::to_string(tab.tab_id));
    }
    return &panes_[pane_idx].tabs()[t_idx];
}

bool Workspace::close_tab_in_pane(std::size_t pane_idx, std::size_t tab_idx) {
    if (pane_idx >= panes_.size()) return false;
    return panes_[pane_idx].close_tab(tab_idx);
}

void Workspace::open_or_create_xanadu_note(
    std::size_t pane_idx, std::size_t tab_idx, const std::string& canonical_uri) {
    if (pane_idx >= panes_.size() || tab_idx >= panes_[pane_idx].tabs().size()) return;
    auto parsed = net::parse_uri(canonical_uri);
    if (parsed.is_err()) return;

    auto& tab = panes_[pane_idx].tabs()[tab_idx];
    tab.current_uri = parsed.value();
    tab.address_input = canonical_uri;
    tab.is_loading = false;
    tab.ephemeral_tor_session = false;

    std::unique_ptr<core::XanaduDocument> note;
    if (link_store_) {
        auto loaded = link_store_->load_xanadu_document(canonical_uri, buffer_store_);
        if (loaded.is_ok()) {
            note = std::move(loaded.value());
        }
    }
    if (!note) {
        note = core::XanaduDocument::create_mutable_note(canonical_uri, "Synthesis Note", buffer_store_);
        (void)note->insert_utf8(0, "# Synthesis Note\nDrop passages from any HTTPS, Gopher, or Gemini pane here to transclude.\n\n");
        if (link_store_) {
            (void)link_store_->save_xanadu_document(*note);
        }
    }
    tab.attach_document(std::move(note), link_store_.get(), {}, false);
    index_document_if_allowed(tab);
}

void Workspace::navigate_tab(
    std::size_t pane_idx, std::size_t tab_idx, std::string_view raw_uri, bool push_history) {
    if (pane_idx >= panes_.size() || tab_idx >= panes_[pane_idx].tabs().size()) return;

    auto parsed_res = net::parse_uri(raw_uri);
    if (parsed_res.is_err()) {
        std::string guessed = "https://";
        guessed.append(raw_uri);
        parsed_res = net::parse_uri(guessed);
        if (parsed_res.is_err()) {
            panes_[pane_idx].tabs()[tab_idx].status_message = "Invalid URI";
            return;
        }
    }

    net::ParsedUri uri = parsed_res.value();
    auto& tab = panes_[pane_idx].tabs()[tab_idx];

    tab.active_stop_source.request_stop();
    tab.active_stop_source = std::stop_source{};
    tab.active_nav_seq = next_nav_seq_++;
    tab.address_input = uri.canonical_str(true);
    tab.current_uri = uri;
    tab.ephemeral_tor_session = is_onion_uri(uri);

    if (push_history) {
        tab.history.push(tab.address_input);
    }

    if (uri.scheme == net::Scheme::Xanadu) {
        if (uri.host == "search") {
            const std::string q = extract_query_param(uri.query, "q");
            open_search_view(pane_idx, tab_idx, q);
            return;
        }
        if (uri.host == "graph") {
            open_graph_view(pane_idx, tab_idx);
            return;
        }
        open_or_create_xanadu_note(pane_idx, tab_idx, uri.canonical_str());
        return;
    }

    // Run sandboxed QuickJS-ng user extension onBeforeFetch hooks before enqueueing network I/O
    const auto ext_decision = extension_host_.run_before_fetch(
        uri.canonical_str(false), net::scheme_name(uri.scheme), uri.host);
    if (ext_decision.blocked) {
        tab.is_loading = false;
        tab.status_message = "Extension blocked: " + ext_decision.block_reason;
        return;
    }
    if (ext_decision.redirect_uri.has_value()) {
        if (auto redir = net::parse_uri(*ext_decision.redirect_uri); redir.is_ok()) {
            uri = std::move(redir.value());
            tab.current_uri = uri;
            tab.address_input = uri.canonical_str(true);
            tab.ephemeral_tor_session = is_onion_uri(uri);
        }
    }

    tab.is_loading = true;
    tab.pending_tofu_mismatch.reset();
    tab.pending_gemini_input.reset();
    tab.status_message = "Loading " + uri.canonical_str() + "...";
    net::FetchOptions fetch_opts;
    fetch_opts.isolation = privacy::IsolationContext{tab.tab_id, uri.host};
    fetch_opts.user_opted_in_tor_persistence = settings_.persist_tor_history;
    fetch_pool_->enqueue(net::FetchRequest{
        tab.tab_id,
        tab.active_nav_seq,
        uri,
        tab.active_stop_source.get_token(),
        std::move(fetch_opts)
    });
}

void Workspace::navigate_active_tab(std::string_view raw_uri, bool push_history) {
    if (panes_.empty()) return;
    const std::size_t p = std::min(active_pane_idx_, panes_.size() - 1);
    const std::size_t t = panes_[p].active_tab_index();
    navigate_tab(p, t, raw_uri, push_history);
}

void Workspace::go_back(std::size_t pane_idx) {
    if (pane_idx >= panes_.size()) return;
    auto* tab = panes_[pane_idx].active_tab();
    if (tab == nullptr) return;
    if (auto prev = tab->history.go_back(); prev.has_value()) {
        navigate_tab(pane_idx, panes_[pane_idx].active_tab_index(), *prev, false);
    }
}

void Workspace::go_forward(std::size_t pane_idx) {
    if (pane_idx >= panes_.size()) return;
    auto* tab = panes_[pane_idx].active_tab();
    if (tab == nullptr) return;
    if (auto next = tab->history.go_forward(); next.has_value()) {
        navigate_tab(pane_idx, panes_[pane_idx].active_tab_index(), *next, false);
    }
}

std::size_t Workspace::tick() {
    std::deque<TorControlCompletion> tor_completions;
    {
        std::lock_guard<std::mutex> lock(tor_control_mutex_);
        tor_completions.swap(tor_control_completions_);
    }
    for (auto& completion : tor_completions) {
        if (completion.operation == TorControlOperation::RotateCircuits) {
            if (auto* tab = active_tab(); tab != nullptr) {
                tab->status_message = std::move(completion.rotation_message);
            }
        } else {
            last_tor_status_ = std::move(completion.status);
            if (auto* tab = active_tab(); tab != nullptr) {
                tab->status_message = last_tor_status_.connected
                    ? "Tor ControlPort: " + last_tor_status_.summary
                    : last_tor_status_.summary;
            }
        }
        tor_control_busy_.store(false, std::memory_order_release);
    }

    auto batch = fetch_pool_->drain_completed();
    std::size_t processed = 0;

    for (auto& comp : batch) {
        TabState* target_tab = nullptr;
        for (auto& pane : panes_) {
            if (auto* found = pane.find_tab_by_id(comp.request_id); found != nullptr) {
                target_tab = found;
                break;
            }
        }
        if (target_tab == nullptr || target_tab->active_nav_seq != comp.navigation_seq) {
            continue;
        }

        ++processed;
        target_tab->is_loading = false;
        if (comp.result.is_err()) {
            const auto& err = comp.result.error();
            if (err.kind == net::NetErrorKind::GeminiTofuMismatch && err.tofu_mismatch.has_value()) {
                target_tab->pending_tofu_mismatch = err.tofu_mismatch;
            }
            target_tab->status_message = "Fetch error: " + err.message;
            continue;
        }

        const auto& resp = comp.result.value();
        target_tab->current_uri = resp.final_uri;
        target_tab->address_input = resp.final_uri.canonical_str();
        target_tab->routed_via_tor = resp.routed_via_tor;
        target_tab->ephemeral_tor_session =
            target_tab->ephemeral_tor_session || resp.routed_via_tor || is_onion_uri(resp.final_uri);

        if (resp.mime_type == "application/x-gemini-input" &&
            (resp.status_code == 10 || resp.status_code == 11)) {
            target_tab->pending_gemini_input = std::make_pair(resp.status_code, resp.gemini_meta);
            target_tab->gemini_input_buf.clear();
            target_tab->status_message = "Gemini input requested";
            continue;
        }

        auto ingested = protocols::ingest_response(resp, buffer_store_);
        if (ingested.is_err()) {
            target_tab->status_message = "Ingest error";
            continue;
        }

        auto& out = ingested.value();
        if (out.document) {
            (void)extension_host_.run_on_ingest(*out.document);
        }

        if (link_store_ && out.document && !out.outbound_links.empty() && !target_tab->ephemeral_tor_session) {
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

        js::SandboxConfig js_cfg;
        if (privacy_manager_ && privacy_manager_->should_quantize_js_timers(resp.routed_via_tor)) {
            js_cfg.timer_granularity_ms = 100;
        }

        target_tab->status_message = std::string(resp.routed_via_tor ? "Loaded via Tor (" : "Loaded (") +
                                     out.detected_encoding + ")";
        target_tab->attach_document(
            std::move(out.document),
            link_store_.get(),
            out.inline_scripts,
            settings_.run_page_scripts,
            js_cfg);

        if (target_tab->pending_highlight_range.has_value() && target_tab->document) {
            const auto r = *target_tab->pending_highlight_range;
            if (r.end_byte <= target_tab->document->byte_length() && !r.empty()) {
                target_tab->selection_range = r;
            }
            target_tab->pending_highlight_range.reset();
        }

        index_document_if_allowed(*target_tab);
        capture_snapshot_if_allowed(*target_tab);
    }
    return processed;
}

void Workspace::index_document_if_allowed(const TabState& tab) {
    if (!search_index_ || !tab.document) return;
    if (is_synthetic_xanadu_view(tab.current_uri)) {
        return;
    }
    privacy::DocumentPrivacyContext ctx;
    ctx.canonical_uri = tab.document->canonical_uri();
    ctx.host = tab.current_uri.host;
    ctx.routed_via_tor = tab.routed_via_tor;
    ctx.ephemeral_tor_session = tab.ephemeral_tor_session;
    ctx.user_opted_in_tor_persistence = settings_.persist_tor_history;
    (void)search_index_->index_document(*tab.document, ctx);
}

void Workspace::capture_snapshot_if_allowed(const TabState& tab) {
    if (!snapshot_store_ || !tab.document) return;
    if (is_synthetic_xanadu_view(tab.current_uri)) {
        return;
    }
    privacy::DocumentPrivacyContext ctx;
    ctx.canonical_uri = tab.document->canonical_uri();
    ctx.host = tab.current_uri.host;
    ctx.routed_via_tor = tab.routed_via_tor;
    ctx.ephemeral_tor_session = tab.ephemeral_tor_session;
    ctx.user_opted_in_tor_persistence = settings_.persist_tor_history;
    (void)snapshot_store_->capture_snapshot(*tab.document, ctx);
}

const graph::KnowledgeGraph& Workspace::rebuild_knowledge_graph(std::size_t max_nodes) {
    if (link_store_) {
        knowledge_graph_ = graph::KnowledgeGraph::build_from_link_store(*link_store_, max_nodes);
        (void)knowledge_graph_.solve(120, 0.05f);
    } else {
        knowledge_graph_.clear();
    }
    return knowledge_graph_;
}

void Workspace::open_graph_view(std::size_t pane_idx, std::size_t tab_idx) {
    if (pane_idx >= panes_.size() || tab_idx >= panes_[pane_idx].tabs().size()) return;
    auto& tab = panes_[pane_idx].tabs()[tab_idx];
    tab.is_loading = false;
    tab.routed_via_tor = false;
    tab.ephemeral_tor_session = false;

    const auto& g = rebuild_knowledge_graph();
    std::string body = "Xanadu Knowledge Graph\n";
    body += "Nodes: " + std::to_string(g.node_count()) +
            "  |  Edges: " + std::to_string(g.edge_count()) + "\n\n";

    struct LinkSpan {
        std::uint32_t start{0};
        std::uint32_t end{0};
        std::string href;
    };
    std::vector<LinkSpan> links;
    for (const auto& node : g.nodes()) {
        const auto s = static_cast<std::uint32_t>(body.size());
        body += node.canonical_uri;
        const auto e = static_cast<std::uint32_t>(body.size());
        links.push_back(LinkSpan{s, e, node.canonical_uri});
        body += "  (in:" + std::to_string(node.in_degree) +
                " out:" + std::to_string(node.out_degree) +
                " trans:" + std::to_string(node.transclusion_degree) + ")\n";
    }

    auto doc_res = core::XanaduDocument::create_immutable_snapshot(
        "xanadu://graph",
        "Knowledge Graph",
        core::DocumentOriginKind::XanaduNote,
        body,
        buffer_store_);
    if (doc_res.is_ok()) {
        auto doc = std::move(doc_res.value());
        core::StandoffAnnotation h1;
        h1.range = core::LogicalRange{0, 22};
        h1.kind = core::AnnotationKind::Heading;
        h1.level_or_depth = 1;
        h1.tag_name = "h1";
        (void)doc->add_annotation(std::move(h1));

        for (const auto& l : links) {
            core::StandoffAnnotation a;
            a.range = core::LogicalRange{l.start, l.end};
            a.kind = core::AnnotationKind::Link;
            a.tag_name = "a";
            a.href = l.href;
            (void)doc->add_annotation(std::move(a));
        }

        if (auto p = net::parse_uri("xanadu://graph"); p.is_ok()) {
            tab.current_uri = std::move(p.value());
        }
        tab.address_input = "xanadu://graph";
        tab.status_message = "Knowledge Graph: " + std::to_string(g.node_count()) +
                             " node(s), " + std::to_string(g.edge_count()) + " edge(s)";
        tab.attach_document(std::move(doc), link_store_.get(), {}, false);
    }
}

ext::ExtensionLoadResult Workspace::load_extension_script(std::string_view name, std::string_view js_code) {
    auto res = extension_host_.load_script(name, js_code);
    if (res.ok) {
        sync_extension_commands_to_bus();
    }
    return res;
}

std::size_t Workspace::load_extensions_from_directory(const std::filesystem::path& extensions_dir) {
    const std::size_t count = extension_host_.load_directory(extensions_dir);
    if (count > 0) {
        sync_extension_commands_to_bus();
    }
    return count;
}

void Workspace::sync_extension_commands_to_bus() {
    for (const auto& cmd : extension_host_.registered_commands()) {
        const std::string cmd_id = cmd.id;
        command_bus_.register_command(CommandEntry{
            cmd.id,
            "[EXT] " + cmd.label,
            {},
            [this, cmd_id]() {
                auto* tab = active_tab();
                core::XanaduDocument* doc = (tab != nullptr) ? tab->document.get() : nullptr;
                const auto res = extension_host_.invoke_command(cmd_id, doc);
                if (tab != nullptr) {
                    tab->status_message = res.ok
                        ? ("Extension command ran: " + cmd_id)
                        : ("Extension error: " + res.error);
                }
            }
        });
    }
}

std::vector<versioning::SnapshotMeta> Workspace::list_snapshots_for_uri(
    std::string_view canonical_uri, std::size_t limit) const {
    if (!snapshot_store_ || canonical_uri.empty()) return {};
    auto res = snapshot_store_->list_snapshots(canonical_uri, limit);
    if (res.is_err()) return {};
    return std::move(res.value());
}

bool Workspace::open_diff_view(std::int64_t old_snapshot_id, std::int64_t new_snapshot_id) {
    if (!snapshot_store_) return false;
    auto old_res = snapshot_store_->load_snapshot(old_snapshot_id, buffer_store_);
    auto new_res = snapshot_store_->load_snapshot(new_snapshot_id, buffer_store_);
    if (old_res.is_err() || new_res.is_err()) {
        return false;
    }

    while (panes_.size() < 2) {
        (void)add_pane();
    }
    auto* left_tab = panes_[0].active_tab();
    auto* right_tab = panes_[1].active_tab();
    if (left_tab == nullptr || right_tab == nullptr) {
        return false;
    }

    auto diff = versioning::compute_document_diff(*old_res.value(), *new_res.value());

    left_tab->is_loading = false;
    left_tab->address_input = old_res.value()->canonical_uri();
    if (auto p = net::parse_uri(left_tab->address_input); p.is_ok()) {
        left_tab->current_uri = std::move(p.value());
    }
    left_tab->status_message = "Diff Old Snapshot #" + std::to_string(old_snapshot_id);
    left_tab->attach_document(std::move(old_res.value()), link_store_.get(), {}, false);

    right_tab->is_loading = false;
    right_tab->address_input = new_res.value()->canonical_uri();
    if (auto p = net::parse_uri(right_tab->address_input); p.is_ok()) {
        right_tab->current_uri = std::move(p.value());
    }
    right_tab->status_message = "Diff New Snapshot #" + std::to_string(new_snapshot_id) +
        " (moved:" + std::to_string(diff.moved_count) +
        " mod:" + std::to_string(diff.modified_count) +
        " ins:" + std::to_string(diff.inserted_count) +
        " del:" + std::to_string(diff.deleted_count) + ")";
    right_tab->attach_document(std::move(new_res.value()), link_store_.get(), {}, false);

    active_diff_ = std::move(diff);
    return true;
}

bool Workspace::open_latest_diff_for_active_tab() {
    const auto* tab = active_tab();
    if (tab == nullptr || !tab->document) return false;
    const auto snaps = list_snapshots_for_uri(tab->document->canonical_uri(), 2);
    if (snaps.size() < 2) return false;
    // snaps[0] is newest, snaps[1] is previous
    return open_diff_view(snaps[1].snapshot_id, snaps[0].snapshot_id);
}

std::vector<search::SearchHit> Workspace::search_documents(
    std::string_view query, std::size_t limit) const {
    if (!search_index_ || query.empty()) return {};
    auto res = search_index_->search(search::SearchQuery{std::string(query), 0xFFFFFFFFU, limit});
    if (res.is_err()) return {};
    return std::move(res.value());
}

void Workspace::open_search_view(std::size_t pane_idx, std::size_t tab_idx, std::string_view query) {
    if (pane_idx >= panes_.size() || tab_idx >= panes_[pane_idx].tabs().size()) return;
    auto& tab = panes_[pane_idx].tabs()[tab_idx];
    tab.is_loading = false;
    tab.routed_via_tor = false;
    tab.ephemeral_tor_session = false;

    const auto hits = search_documents(query, 32);
    std::string body = "Xanadu Full-Text Search (SQLite FTS5)\n";
    if (query.empty()) {
        body += "Enter xanadu://search?q=<keyword> or use the Inspector Search box.\n";
    } else {
        body += "Query: \"" + std::string(query) + "\" — " + std::to_string(hits.size()) + " result(s)\n\n";
    }

    struct LinkSpan {
        std::uint32_t start{0};
        std::uint32_t end{0};
        std::string href;
    };
    std::vector<LinkSpan> links;

    for (const auto& hit : hits) {
        const auto title_start = static_cast<std::uint32_t>(body.size());
        const std::string heading = hit.title.empty() ? hit.canonical_uri : hit.title;
        body += heading;
        const auto title_end = static_cast<std::uint32_t>(body.size());
        links.push_back(LinkSpan{title_start, title_end, hit.canonical_uri});
        body += "\n";
        body += hit.canonical_uri + "  [bytes " + std::to_string(hit.matched_span.byte_offset) +
                ".." + std::to_string(hit.matched_span.end_offset()) + "]\n";
        if (!hit.snippet_utf8.empty()) {
            body += hit.snippet_utf8 + "\n";
        }
        body += "\n";
    }

    const std::string search_uri = query.empty()
        ? "xanadu://search"
        : ("xanadu://search?q=" + std::string(query));
    auto doc_res = core::XanaduDocument::create_immutable_snapshot(
        search_uri,
        query.empty() ? "Search" : ("Search: " + std::string(query)),
        core::DocumentOriginKind::XanaduNote,
        body,
        buffer_store_);
    if (doc_res.is_ok()) {
        auto doc = std::move(doc_res.value());
        core::StandoffAnnotation h1;
        h1.range = core::LogicalRange{0, 37};
        h1.kind = core::AnnotationKind::Heading;
        h1.level_or_depth = 1;
        h1.tag_name = "h1";
        (void)doc->add_annotation(std::move(h1));

        for (const auto& l : links) {
            core::StandoffAnnotation a;
            a.range = core::LogicalRange{l.start, l.end};
            a.kind = core::AnnotationKind::Link;
            a.tag_name = "a";
            a.href = l.href;
            (void)doc->add_annotation(std::move(a));
        }
        if (auto p = net::parse_uri(search_uri); p.is_ok()) {
            tab.current_uri = std::move(p.value());
        }
        tab.address_input = search_uri;
        tab.status_message = "Search: " + std::to_string(hits.size()) + " hit(s)";
        tab.attach_document(std::move(doc), link_store_.get(), {}, false);
    }
}

void Workspace::open_search_hit(std::size_t pane_idx, const search::SearchHit& hit) {
    if (pane_idx >= panes_.size()) return;
    const std::size_t t_idx = panes_[pane_idx].active_tab_index();
    if (t_idx >= panes_[pane_idx].tabs().size()) return;
    auto& tab = panes_[pane_idx].tabs()[t_idx];
    if (!hit.matched_span.empty()) {
        tab.pending_highlight_range = core::LogicalRange{
            hit.matched_span.byte_offset, hit.matched_span.end_offset()};
    }
    navigate_tab(pane_idx, t_idx, hit.canonical_uri, true);
    if (!tab.is_loading && tab.document && tab.pending_highlight_range.has_value()) {
        const auto r = *tab.pending_highlight_range;
        if (r.end_byte <= tab.document->byte_length() && !r.empty()) {
            tab.selection_range = r;
        }
        tab.pending_highlight_range.reset();
    }
}

void Workspace::approve_tofu_and_reload(std::size_t pane_idx, std::size_t tab_idx) {
    if (pane_idx >= panes_.size() || tab_idx >= panes_[pane_idx].tabs().size()) return;
    auto& tab = panes_[pane_idx].tabs()[tab_idx];
    if (!tab.pending_tofu_mismatch.has_value() || !tofu_store_) return;

    privacy::DocumentPrivacyContext ctx;
    ctx.canonical_uri = tab.address_input;
    ctx.host = tab.current_uri.host;
    ctx.routed_via_tor = tab.routed_via_tor;
    ctx.ephemeral_tor_session = tab.ephemeral_tor_session;
    ctx.user_opted_in_tor_persistence = settings_.persist_tor_history;

    (void)tofu_store_->trust_new_fingerprint(tab.pending_tofu_mismatch->observed, ctx);
    tab.pending_tofu_mismatch.reset();
    navigate_tab(pane_idx, tab_idx, tab.address_input, false);
}

void Workspace::submit_gemini_input(std::size_t pane_idx, std::size_t tab_idx, std::string_view input) {
    if (pane_idx >= panes_.size() || tab_idx >= panes_[pane_idx].tabs().size()) return;
    auto& tab = panes_[pane_idx].tabs()[tab_idx];
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(input.size() * 2);
    for (char ch : input) {
        const auto c = static_cast<unsigned char>(ch);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            encoded.push_back(static_cast<char>(c));
        } else {
            encoded.push_back('%');
            encoded.push_back(kHex[(c >> 4) & 0xFU]);
            encoded.push_back(kHex[c & 0xFU]);
        }
    }
    net::ParsedUri next = tab.current_uri;
    next.query = std::move(encoded);
    tab.pending_gemini_input.reset();
    navigate_tab(pane_idx, tab_idx, next.canonical_str(false), true);
}

std::string Workspace::rotate_tor_circuits() {
    if (tofu_store_) {
        tofu_store_->clear_ephemeral_pins();
    }
    if (image_cache_) {
        image_cache_->purge_ephemeral();
        image_cache_epoch_.fetch_add(1, std::memory_order_relaxed);
    }
    {
        std::lock_guard<std::mutex> lock(image_queue_mutex_);
        image_attempted_uris_.clear();
    }
    if (!privacy_manager_) {
        return "PrivacyManager not initialized";
    }
    auto res = privacy_manager_->rotate_identity();
    if (res.is_ok()) {
        return "Tor circuit rotated (NEWNYM sent, epoch " + std::to_string(res.value()) + ")";
    }
    return "Local isolation epoch rotated to " +
           std::to_string(privacy_manager_->current_isolation_epoch()) +
           " (ControlPort offline)";
}

privacy::TorBootstrapStatus Workspace::refresh_tor_status() {
    if (!privacy_manager_) {
        last_tor_status_ = {};
        return last_tor_status_;
    }
    auto res = privacy_manager_->query_tor_status();
    if (res.is_ok()) {
        last_tor_status_ = std::move(res.value());
    } else {
        last_tor_status_ = {};
        last_tor_status_.connected = false;
        last_tor_status_.summary = "ControlPort offline";
    }
    return last_tor_status_;
}

bool Workspace::request_rotate_tor_circuits_async() {
    bool expected = false;
    if (!tor_control_busy_.compare_exchange_strong(
            expected, true, std::memory_order_acq_rel, std::memory_order_acquire)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(tor_control_mutex_);
        if (tor_control_worker_stop_) {
            tor_control_busy_.store(false, std::memory_order_release);
            return false;
        }
        tor_control_jobs_.push_back(TorControlOperation::RotateCircuits);
    }
    tor_control_cv_.notify_one();
    return true;
}

bool Workspace::request_refresh_tor_status_async() {
    bool expected = false;
    if (!tor_control_busy_.compare_exchange_strong(
            expected, true, std::memory_order_acq_rel, std::memory_order_acquire)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(tor_control_mutex_);
        if (tor_control_worker_stop_) {
            tor_control_busy_.store(false, std::memory_order_release);
            return false;
        }
        tor_control_jobs_.push_back(TorControlOperation::RefreshStatus);
    }
    tor_control_cv_.notify_one();
    return true;
}

void Workspace::tor_control_worker_loop() {
    while (true) {
        TorControlOperation operation;
        {
            std::unique_lock<std::mutex> lock(tor_control_mutex_);
            tor_control_cv_.wait(lock, [this]() {
                return tor_control_worker_stop_ || !tor_control_jobs_.empty();
            });
            if (tor_control_worker_stop_) {
                return;
            }
            operation = tor_control_jobs_.front();
            tor_control_jobs_.pop_front();
        }

        TorControlCompletion completion;
        completion.operation = operation;
        if (operation == TorControlOperation::RotateCircuits) {
            completion.rotation_message = rotate_tor_circuits();
        } else if (privacy_manager_) {
            auto result = privacy_manager_->query_tor_status();
            if (result.is_ok()) {
                completion.status = std::move(result.value());
            } else {
                completion.status.summary = "ControlPort offline";
            }
        } else {
            completion.status.summary = "PrivacyManager not initialized";
        }

        {
            std::lock_guard<std::mutex> lock(tor_control_mutex_);
            tor_control_completions_.push_back(std::move(completion));
        }
    }
}

bool Workspace::transclude_into_tab(
    std::size_t target_pane_idx, std::size_t target_tab_idx, const core::SpanRef& foreign_span) {
    if (target_pane_idx >= panes_.size() || target_tab_idx >= panes_[target_pane_idx].tabs().size()) {
        return false;
    }
    auto& target_tab = panes_[target_pane_idx].tabs()[target_tab_idx];
    if (!target_tab.document || !target_tab.document->is_mutable()) {
        return false;
    }

    const std::uint32_t insert_pos = target_tab.document->byte_length();
    if (target_tab.document->transclude(insert_pos, foreign_span).is_err()) {
        return false;
    }
    (void)target_tab.document->insert_utf8(target_tab.document->byte_length(), "\n\n");
    if (link_store_) {
        (void)link_store_->save_xanadu_document(*target_tab.document);
    }
    index_document_if_allowed(target_tab);
    target_tab.status_message = "Transcluded " + std::to_string(foreign_span.byte_length) + " bytes";
    return true;
}

bool Workspace::transclude_image_into_tab(
    std::size_t target_pane_idx,
    std::size_t target_tab_idx,
    const core::ImageSpanRef& source_image,
    std::string_view alt_text) {
    if (source_image.empty()) {
        return false;
    }
    if (target_pane_idx >= panes_.size() || target_tab_idx >= panes_[target_pane_idx].tabs().size()) {
        return false;
    }
    auto& target_tab = panes_[target_pane_idx].tabs()[target_tab_idx];
    if (!target_tab.document || !target_tab.document->is_mutable()) {
        return false;
    }

    auto& doc = *target_tab.document;
    const std::string existing = doc.text_all();
    if (!existing.empty() && existing.back() != '\n') {
        (void)doc.insert_utf8(doc.byte_length(), "\n");
    }

    const std::uint32_t anchor_start = doc.byte_length();
    if (doc.insert_utf8(anchor_start, core::kObjectReplacementCharUtf8).is_err()) {
        return false;
    }
    const std::uint32_t anchor_end = doc.byte_length();
    (void)doc.insert_utf8(anchor_end, "\n\n");

    core::StandoffAnnotation ann;
    ann.range = core::LogicalRange{anchor_start, anchor_end};
    ann.kind = core::AnnotationKind::Image;
    ann.layer = core::AnnotationLayer::UserNotes;
    ann.tag_name = "img";
    ann.href = source_image.image_uri;
    ann.marker_or_note = alt_text.empty() ? source_image.image_uri : std::string(alt_text);
    ann.set_attr("origin_doc_id", source_image.origin_doc_id.value);
    ann.set_attr("crop_x", std::to_string(source_image.crop.x));
    ann.set_attr("crop_y", std::to_string(source_image.crop.y));
    ann.set_attr("crop_w", std::to_string(source_image.crop.w));
    ann.set_attr("crop_h", std::to_string(source_image.crop.h));
    (void)doc.add_annotation(std::move(ann));

    if (link_store_) {
        (void)link_store_->save_xanadu_document(doc);
        (void)link_store_->put_image_transclusion(doc.id(), anchor_start, source_image);
    }
    index_document_if_allowed(target_tab);
    target_tab.status_message = "Transcluded image region (" + source_image.image_uri + ")";
    return true;
}

layout::ImageSizeProvider Workspace::make_image_size_provider() const {
    auto cache = image_cache_;
    return [cache](std::string_view image_uri) -> std::optional<layout::ImageDimensionsHint> {
        if (!cache) return std::nullopt;
        const auto dims = cache->dimensions_of(image_uri);
        if (!dims.has_value()) return std::nullopt;
        return layout::ImageDimensionsHint{dims->width, dims->height};
    };
}

void Workspace::request_image_load(const TabState& tab, std::string_view image_uri) {
    if (!image_cache_ || image_uri.empty()) return;
    if (image_cache_->dimensions_of(image_uri).has_value()) return;

    auto parsed = net::parse_uri(image_uri);
    if (parsed.is_err()) return;
    const std::string canonical = parsed.value().canonical_str(false);

    {
        std::lock_guard<std::mutex> lock(image_queue_mutex_);
        if (!image_attempted_uris_.insert(canonical).second) {
            return; // Already queued or attempted
        }
        image_queue_.push_back(ImageFetchJob{
            std::move(parsed.value()),
            privacy::IsolationContext{tab.tab_id, tab.current_uri.host},
            settings_.persist_tor_history
        });
    }
    image_queue_cv_.notify_one();
}

void Workspace::image_worker_loop() {
    net::Fetcher fetcher(net::FetchOptions{}, privacy_manager_, tofu_store_);
    while (true) {
        ImageFetchJob job;
        {
            std::unique_lock<std::mutex> lock(image_queue_mutex_);
            image_queue_cv_.wait(lock, [this]() {
                return image_worker_stop_ || !image_queue_.empty();
            });
            if (image_worker_stop_) {
                return;
            }
            job = std::move(image_queue_.front());
            image_queue_.pop_front();
        }

        if (image_cache_) {
            const auto res = image_cache_->fetch_and_cache(
                job.uri, fetcher, job.isolation, job.persist_tor);
            if (res.is_ok()) {
                image_cache_epoch_.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
}

} // namespace xanadu::engine
