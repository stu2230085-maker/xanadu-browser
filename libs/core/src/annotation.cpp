#include <xanadu/core/annotation.hpp>

#include <algorithm>
#include <cctype>

namespace xanadu::core {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::vector<std::string> split_classes(std::string_view value) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < value.size()) {
        while (i < value.size() && std::isspace(static_cast<unsigned char>(value[i])) != 0) {
            ++i;
        }
        const std::size_t start = i;
        while (i < value.size() && std::isspace(static_cast<unsigned char>(value[i])) == 0) {
            ++i;
        }
        if (i > start) {
            out.emplace_back(value.substr(start, i - start));
        }
    }
    return out;
}

bool matches_simple_selector(const StandoffAnnotation& ann, std::string_view sel) {
    if (sel.empty()) {
        return false;
    }
    // Supports: #id, .class, tag, tag#id, tag.class
    std::string_view tag_part;
    std::string_view id_part;
    std::string_view class_part;

    if (const std::size_t hash_pos = sel.find('#'); hash_pos != std::string_view::npos) {
        tag_part = sel.substr(0, hash_pos);
        id_part = sel.substr(hash_pos + 1);
    } else if (const std::size_t dot_pos = sel.find('.'); dot_pos != std::string_view::npos) {
        tag_part = sel.substr(0, dot_pos);
        class_part = sel.substr(dot_pos + 1);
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

} // namespace

bool StandoffAnnotation::has_class(std::string_view cls) const noexcept {
    for (const auto& c : classes) {
        if (c == cls) {
            return true;
        }
    }
    return false;
}

std::optional<std::string_view> StandoffAnnotation::get_attr(std::string_view name) const noexcept {
    if (name == "id") {
        return dom_id.empty() ? std::nullopt : std::optional<std::string_view>(dom_id);
    }
    if (name == "href") {
        return href.empty() ? std::nullopt : std::optional<std::string_view>(href);
    }
    for (const auto& [k, v] : extra_attrs) {
        if (k == name) {
            return std::string_view(v);
        }
    }
    return std::nullopt;
}

void StandoffAnnotation::set_attr(std::string_view name, std::string value) {
    if (name == "href") {
        href = std::move(value);
        return;
    }
    if (name == "class") {
        classes = split_classes(value);
        return;
    }
    if (name == "hidden") {
        hidden = (value != "false");
        return;
    }
    for (auto& [k, v] : extra_attrs) {
        if (k == name) {
            v = std::move(value);
            return;
        }
    }
    extra_attrs.emplace_back(std::string(name), std::move(value));
}

void AnnotationSet::unindex_dom_id(const StandoffAnnotation& ann) noexcept {
    if (ann.dom_id.empty()) {
        return;
    }
    if (auto it = dom_id_index_.find(ann.dom_id); it != dom_id_index_.end() && it->second == ann.id) {
        dom_id_index_.erase(it);
    }
}

Result<AnnotationId, CoreError> AnnotationSet::add(StandoffAnnotation ann, std::uint32_t doc_byte_length) {
    if (ann.range.start_byte > ann.range.end_byte || ann.range.end_byte > doc_byte_length) {
        return make_err(CoreError::OutOfRange);
    }

    std::uint32_t idx = 0;
    if (!free_list_.empty()) {
        idx = free_list_.back();
        free_list_.pop_back();
    } else {
        idx = static_cast<std::uint32_t>(slots_.size());
        slots_.emplace_back();
    }

    auto& slot = slots_[idx];
    if (slot.generation == 0) {
        slot.generation = 1;
    }
    ann.id = AnnotationId{idx, slot.generation};
    slot.alive = true;
    slot.data = std::move(ann);
    ++live_count_;

    if (!slot.data.dom_id.empty()) {
        dom_id_index_.try_emplace(slot.data.dom_id, slot.data.id);
    }
    return slot.data.id;
}

bool AnnotationSet::remove(AnnotationId id) noexcept {
    if (id.is_null() || id.slot_index >= slots_.size()) {
        return false;
    }
    auto& slot = slots_[id.slot_index];
    if (!slot.alive || slot.generation != id.generation) {
        return false;
    }
    unindex_dom_id(slot.data);
    slot.alive = false;
    ++slot.generation;
    if (slot.generation == 0) {
        slot.generation = 1;
    }
    slot.data = StandoffAnnotation{};
    free_list_.push_back(id.slot_index);
    --live_count_;
    return true;
}

const StandoffAnnotation* AnnotationSet::get(AnnotationId id) const noexcept {
    if (id.is_null() || id.slot_index >= slots_.size()) {
        return nullptr;
    }
    const auto& slot = slots_[id.slot_index];
    if (!slot.alive || slot.generation != id.generation) {
        return nullptr;
    }
    return &slot.data;
}

StandoffAnnotation* AnnotationSet::get_mut(AnnotationId id) noexcept {
    if (id.is_null() || id.slot_index >= slots_.size()) {
        return nullptr;
    }
    auto& slot = slots_[id.slot_index];
    if (!slot.alive || slot.generation != id.generation) {
        return nullptr;
    }
    return &slot.data;
}

void AnnotationSet::update_dom_id(AnnotationId id, std::string new_dom_id) {
    auto* ann = get_mut(id);
    if (ann == nullptr) {
        return;
    }
    unindex_dom_id(*ann);
    ann->dom_id = std::move(new_dom_id);
    if (!ann->dom_id.empty()) {
        dom_id_index_[ann->dom_id] = id;
    }
}

void AnnotationSet::rebase_on_edit(
    std::uint32_t edit_pos,
    std::uint32_t deleted_len,
    std::uint32_t inserted_len,
    std::optional<AnnotationId> target_element) {

    const std::uint32_t P = edit_pos;
    const std::uint32_t D = deleted_len;
    const std::uint32_t I = inserted_len;
    const std::uint32_t Q = P + D;
    const std::int64_t delta = static_cast<std::int64_t>(I) - static_cast<std::int64_t>(D);

    auto shift = [delta](std::uint32_t v) noexcept -> std::uint32_t {
        const std::int64_t shifted = static_cast<std::int64_t>(v) + delta;
        return shifted < 0 ? 0U : static_cast<std::uint32_t>(shifted);
    };

    std::vector<AnnotationId> to_tombstone;

    for (auto& slot : slots_) {
        if (!slot.alive) {
            continue;
        }
        auto& ann = slot.data;
        const std::uint32_t S = ann.range.start_byte;
        const std::uint32_t E = ann.range.end_byte;
        const bool is_target = target_element.has_value() && (ann.id == *target_element);

        // Case 1: Strictly before edit (E <= P)
        if (E <= P) {
            if (D == 0 && S == P && E == P) {
                if (is_target || ann.stickiness == SpanStickiness::Inclusive) {
                    ann.range.end_byte = P + I;
                } else {
                    ann.range.start_byte = P + I;
                    ann.range.end_byte = P + I;
                }
            } else if (D == 0 && E == P && ann.stickiness == SpanStickiness::Inclusive) {
                ann.range.end_byte = P + I;
            }
            continue;
        }

        // Case 2: Strictly after edit (S >= Q)
        if (S >= Q) {
            if (D == 0 && S == P && ann.stickiness == SpanStickiness::Inclusive) {
                ann.range.end_byte = shift(E);
            } else {
                ann.range.start_byte = shift(S);
                ann.range.end_byte = shift(E);
            }
            continue;
        }

        // Case 3: Annotation contains the entire edit range (S <= P && Q <= E)
        if (S <= P && Q <= E) {
            const bool exact_match = (S == P && E == Q);
            if (!exact_match) {
                // Strictly encloses edit: expand/contract end
                ann.range.end_byte = shift(E);
            } else if (is_target) {
                // Target element whose textContent is being replaced: keep element alive with new range
                ann.range.start_byte = P;
                ann.range.end_byte = P + I;
            } else if (D > 0) {
                // Exact span was completely overwritten/deleted (e.g., child element destroyed by parent textContent)
                to_tombstone.push_back(ann.id);
            } else {
                ann.range.end_byte = shift(E);
            }
            continue;
        }

        // Case 4: Edit range completely covers annotation (P <= S && E <= Q)
        if (P <= S && E <= Q) {
            if (is_target) {
                ann.range.start_byte = P;
                ann.range.end_byte = P + I;
            } else {
                to_tombstone.push_back(ann.id);
            }
            continue;
        }

        // Case 5: Left partial overlap (P <= S < Q < E)
        if (P <= S && S < Q && Q < E) {
            ann.range.start_byte = P + I;
            ann.range.end_byte = shift(E);
            continue;
        }

        // Case 6: Right partial overlap (S < P < E <= Q)
        if (S < P && P < E && E <= Q) {
            ann.range.end_byte = P;
            continue;
        }
    }

    for (const auto id : to_tombstone) {
        remove(id);
    }
}

std::vector<const StandoffAnnotation*> AnnotationSet::all_live(std::uint8_t active_layer_mask) const {
    std::vector<const StandoffAnnotation*> out;
    out.reserve(live_count_);
    for (const auto& slot : slots_) {
        if (slot.alive && (layer_bit(slot.data.layer) & active_layer_mask) != 0) {
            out.push_back(&slot.data);
        }
    }
    return out;
}

std::vector<const StandoffAnnotation*> AnnotationSet::query_overlapping(
    LogicalRange range, std::uint8_t active_layer_mask) const {
    std::vector<const StandoffAnnotation*> out;
    for (const auto& slot : slots_) {
        if (!slot.alive || (layer_bit(slot.data.layer) & active_layer_mask) == 0) {
            continue;
        }
        if (slot.data.range.overlaps(range) ||
            (range.empty() && slot.data.range.start_byte <= range.start_byte && range.start_byte <= slot.data.range.end_byte)) {
            out.push_back(&slot.data);
        }
    }
    return out;
}

std::optional<AnnotationId> AnnotationSet::find_by_dom_id(std::string_view dom_id) const {
    if (auto it = dom_id_index_.find(std::string(dom_id)); it != dom_id_index_.end()) {
        if (get(it->second) != nullptr) {
            return it->second;
        }
    }
    return std::nullopt;
}

std::optional<AnnotationId> AnnotationSet::query_selector_first(std::string_view selector) const {
    if (selector.empty()) {
        return std::nullopt;
    }
    if (selector.front() == '#' && selector.find('.') == std::string_view::npos) {
        return find_by_dom_id(selector.substr(1));
    }

    const StandoffAnnotation* best = nullptr;
    for (const auto& slot : slots_) {
        if (!slot.alive) {
            continue;
        }
        if (matches_simple_selector(slot.data, selector)) {
            if (best == nullptr ||
                slot.data.range.start_byte < best->range.start_byte ||
                (slot.data.range.start_byte == best->range.start_byte &&
                 slot.data.id.slot_index < best->id.slot_index)) {
                best = &slot.data;
            }
        }
    }
    return best ? std::optional<AnnotationId>(best->id) : std::nullopt;
}

} // namespace xanadu::core
