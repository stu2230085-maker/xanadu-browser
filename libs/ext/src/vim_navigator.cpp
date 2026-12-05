#include <xanadu/ext/vim_navigator.hpp>

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace xanadu::ext {

namespace {

constexpr std::string_view kHintAlphabet = "asdfghjklqwertyuiop";

std::vector<std::string> generate_hint_labels(std::size_t count) {
    std::vector<std::string> labels;
    labels.reserve(count);
    if (count == 0) {
        return labels;
    }

    const std::size_t alpha_n = kHintAlphabet.size();
    if (count <= alpha_n) {
        for (std::size_t i = 0; i < count; ++i) {
            labels.emplace_back(1, kHintAlphabet[i]);
        }
        return labels;
    }

    // Two-character prefix-free codes so single-char labels never shadow two-char labels.
    for (std::size_t i = 0; i < alpha_n && labels.size() < count; ++i) {
        for (std::size_t j = 0; j < alpha_n && labels.size() < count; ++j) {
            std::string code;
            code.push_back(kHintAlphabet[i]);
            code.push_back(kHintAlphabet[j]);
            labels.push_back(std::move(code));
        }
    }
    return labels;
}

} // namespace

void VimNavigator::set_enabled(bool enabled) noexcept {
    enabled_ = enabled;
    if (!enabled_) {
        reset();
    }
}

void VimNavigator::reset() noexcept {
    mode_ = VimMode::Normal;
    pending_keys_.clear();
    hint_input_.clear();
    active_hints_.clear();
}

std::vector<LinkHint> VimNavigator::collect_visible_hints(
    const layout::LayoutOutput& layout_out,
    const layout::PaneViewportGeometry& viewport,
    std::size_t max_hints) {

    struct Candidate {
        std::string href;
        layout::Rect rect;
    };

    const float vis_top = viewport.scroll_y;
    const float vis_bottom = viewport.scroll_y + std::max(1.0f, viewport.screen_rect.h);

    std::vector<Candidate> cands;
    std::unordered_set<std::string> seen_href_line;

    for (const auto& run : layout_out.text_runs) {
        if (run.href.empty()) {
            continue;
        }
        if (run.doc_rect.bottom() < vis_top || run.doc_rect.y > vis_bottom) {
            continue;
        }
        // Deduplicate wrapped multi-run spans of the same link on adjacent lines
        const std::string dedup_key = run.href + "@" + std::to_string(static_cast<int>(run.doc_rect.y / 24.0f));
        if (!seen_href_line.insert(dedup_key).second) {
            continue;
        }
        cands.push_back(Candidate{run.href, run.doc_rect});
        if (cands.size() >= max_hints) {
            break;
        }
    }

    const auto labels = generate_hint_labels(cands.size());
    std::vector<LinkHint> hints;
    hints.reserve(cands.size());
    for (std::size_t i = 0; i < cands.size() && i < labels.size(); ++i) {
        hints.push_back(LinkHint{labels[i], std::move(cands[i].href), cands[i].rect});
    }
    return hints;
}

VimAction VimNavigator::handle_escape() noexcept {
    const bool was_hint = (mode_ == VimMode::HintFollow);
    reset();
    return was_hint ? VimAction{VimActionKind::ExitHintMode, 0.0f, {}} : VimAction{};
}

VimAction VimNavigator::handle_backspace() noexcept {
    if (mode_ == VimMode::HintFollow && !hint_input_.empty()) {
        hint_input_.pop_back();
    }
    return {};
}

VimAction VimNavigator::handle_char(
    char ch,
    const layout::LayoutOutput* layout_out,
    const layout::PaneViewportGeometry* viewport) {

    if (!enabled_) {
        return {};
    }

    if (mode_ == VimMode::HintFollow) {
        const auto low = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (low < 'a' || low > 'z') {
            return {};
        }
        hint_input_.push_back(low);

        std::size_t match_count = 0;
        std::size_t match_idx = 0;
        for (std::size_t i = 0; i < active_hints_.size(); ++i) {
            if (active_hints_[i].label == hint_input_) {
                std::string href = active_hints_[i].href;
                reset();
                return VimAction{VimActionKind::NavigateHref, 0.0f, std::move(href)};
            }
            if (active_hints_[i].label.starts_with(hint_input_)) {
                ++match_count;
                match_idx = i;
            }
        }

        if (match_count == 1) {
            std::string href = active_hints_[match_idx].href;
            reset();
            return VimAction{VimActionKind::NavigateHref, 0.0f, std::move(href)};
        }
        if (match_count == 0) {
            reset();
            return VimAction{VimActionKind::ExitHintMode, 0.0f, {}};
        }
        return {};
    }

    // Handle multi-key 'g' prefix sequences (gg = scroll top, gG/go = graph)
    if (pending_keys_ == "g") {
        pending_keys_.clear();
        if (ch == 'g') {
            return VimAction{VimActionKind::ScrollTop, 0.0f, {}};
        }
        if (ch == 'm') {
            return VimAction{VimActionKind::OpenGraph, 0.0f, {}};
        }
        return {};
    }

    switch (ch) {
        case 'j': return VimAction{VimActionKind::ScrollBy, 72.0f, {}};
        case 'k': return VimAction{VimActionKind::ScrollBy, -72.0f, {}};
        case 'd': return VimAction{VimActionKind::ScrollBy, 320.0f, {}};
        case 'u': return VimAction{VimActionKind::ScrollBy, -320.0f, {}};
        case 'g':
            pending_keys_ = "g";
            return {};
        case 'G': return VimAction{VimActionKind::ScrollBottom, 0.0f, {}};
        case 'h': return VimAction{VimActionKind::FocusPrevPane, 0.0f, {}};
        case 'l': return VimAction{VimActionKind::FocusNextPane, 0.0f, {}};
        case 'H': return VimAction{VimActionKind::GoBack, 0.0f, {}};
        case 'L': return VimAction{VimActionKind::GoForward, 0.0f, {}};
        case 'J': return VimAction{VimActionKind::PrevTab, 0.0f, {}};
        case 'K': return VimAction{VimActionKind::NextTab, 0.0f, {}};
        case 't': return VimAction{VimActionKind::NewTab, 0.0f, {}};
        case 'x': return VimAction{VimActionKind::CloseTab, 0.0f, {}};
        case '/': return VimAction{VimActionKind::OpenSearch, 0.0f, {}};
        case ':': return VimAction{VimActionKind::OpenCommandPalette, 0.0f, {}};
        case 'f': {
            if (layout_out != nullptr && viewport != nullptr) {
                active_hints_ = collect_visible_hints(*layout_out, *viewport);
                if (!active_hints_.empty()) {
                    mode_ = VimMode::HintFollow;
                    hint_input_.clear();
                    return VimAction{VimActionKind::EnterHintMode, 0.0f, {}};
                }
            }
            return {};
        }
        default:
            return {};
    }
}

} // namespace xanadu::ext
