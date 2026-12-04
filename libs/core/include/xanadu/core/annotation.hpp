#pragma once

#include <xanadu/foundation/result.hpp>
#include <xanadu/core/span.hpp>

#include <compare>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xanadu::core {

struct AnnotationId {
    std::uint32_t slot_index{0};
    std::uint32_t generation{0};

    [[nodiscard]] constexpr bool is_null() const noexcept { return generation == 0; }
    auto operator<=>(const AnnotationId&) const = default;
};

enum class AnnotationLayer : std::uint8_t {
    Original = 0,
    Reader = 1,
    UserNotes = 2
};

[[nodiscard]] constexpr std::uint8_t layer_bit(AnnotationLayer layer) noexcept {
    return static_cast<std::uint8_t>(1U << static_cast<std::uint8_t>(layer));
}

enum class AnnotationKind : std::uint8_t {
    Heading,
    Paragraph,
    Preformatted,
    Blockquote,
    List,
    ListItem,
    HorizontalRule,
    Container,
    Link,
    Strong,
    Emphasis,
    InlineCode,
    UserHighlight,
    UserNote,
    LinkAnchor,
    Table,
    TableRow,
    TableCell,
    MathInline,
    MathBlock,
    Image
};

enum class SpanStickiness : std::uint8_t {
    Exclusive,
    Inclusive
};

struct StyleOverrides {
    std::optional<std::uint32_t> fg_rgba;
    std::optional<std::uint32_t> bg_rgba;
    bool underline{false};
};

struct StandoffAnnotation {
    AnnotationId id;
    LogicalRange range;
    AnnotationKind kind{AnnotationKind::Paragraph};
    AnnotationLayer layer{AnnotationLayer::Original};
    SpanStickiness stickiness{SpanStickiness::Exclusive};

    std::uint8_t level_or_depth{0};
    bool hidden{false};
    bool preserve_whitespace{false};
    bool compact_margin{false};
    bool is_chrome{false}; // True for <nav>, <header>, <footer>, <aside> (toggleable in Reader mode)
    bool navigable{true};

    std::string tag_name;
    std::string dom_id;
    std::vector<std::string> classes;
    std::string href;
    std::string marker_or_note;
    StyleOverrides style;
    std::vector<std::pair<std::string, std::string>> extra_attrs;

    [[nodiscard]] bool has_class(std::string_view cls) const noexcept;
    [[nodiscard]] std::optional<std::string_view> get_attr(std::string_view name) const noexcept;
    void set_attr(std::string_view name, std::string value);
};

// Generational SlotMap storing StandoffAnnotations with O(1) handle lookup and exact 6-case edit rebasing.
class AnnotationSet {
public:
    Result<AnnotationId, CoreError> add(StandoffAnnotation ann, std::uint32_t doc_byte_length);
    bool remove(AnnotationId id) noexcept;

    [[nodiscard]] const StandoffAnnotation* get(AnnotationId id) const noexcept;
    [[nodiscard]] StandoffAnnotation* get_mut(AnnotationId id) noexcept;

    // Updates dom_id index when JS calls element.setAttribute("id", ...).
    void update_dom_id(AnnotationId id, std::string new_dom_id);

    // Rebases all live annotations after replacing [edit_pos, edit_pos + deleted_len) with inserted_len bytes.
    // When target_element is provided (e.g. el.textContent = "..."), target_element expands/contracts to the new
    // range while child annotations strictly inside [edit_pos, edit_pos + deleted_len) are tombstoned.
    void rebase_on_edit(
        std::uint32_t edit_pos,
        std::uint32_t deleted_len,
        std::uint32_t inserted_len,
        std::optional<AnnotationId> target_element = std::nullopt);

    [[nodiscard]] std::vector<const StandoffAnnotation*> all_live(std::uint8_t active_layer_mask = 0xFF) const;
    [[nodiscard]] std::vector<const StandoffAnnotation*> query_overlapping(
        LogicalRange range, std::uint8_t active_layer_mask = 0xFF) const;

    [[nodiscard]] std::optional<AnnotationId> find_by_dom_id(std::string_view dom_id) const;
    [[nodiscard]] std::optional<AnnotationId> query_selector_first(std::string_view selector) const;

    [[nodiscard]] std::size_t live_count() const noexcept { return live_count_; }

private:
    struct Slot {
        std::uint32_t generation{1};
        bool alive{false};
        StandoffAnnotation data;
    };

    void unindex_dom_id(const StandoffAnnotation& ann) noexcept;

    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_list_;
    std::unordered_map<std::string, AnnotationId> dom_id_index_;
    std::size_t live_count_{0};
};

} // namespace xanadu::core

template <>
struct std::hash<xanadu::core::AnnotationId> {
    std::size_t operator()(const xanadu::core::AnnotationId& id) const noexcept {
        return (static_cast<std::size_t>(id.slot_index) << 32) ^ static_cast<std::size_t>(id.generation);
    }
};
