#pragma once

#include <xanadu/core/annotation.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/span.hpp>
#include <xanadu/layout/bridge_geometry.hpp>
#include <xanadu/layout/text_measurer.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::layout {

struct ImageDimensionsHint {
    int width{0};
    int height{0};
};

// Callback decoupling headless layout from libs/media so libs/layout stays at DAG Rank 40 without media dep.
using ImageSizeProvider = std::function<std::optional<ImageDimensionsHint>(std::string_view image_uri)>;

struct TextRunItem {
    Rect doc_rect;
    core::LogicalRange logical_range;
    std::string text; // Materialized UTF-8 slice for zero-lookup rendering
    FontRole font_role{FontRole::Body};
    std::uint32_t rgba_color{0xE6EDF3FF};
    bool underline{false};
    bool is_marker{false};
    std::optional<core::AnnotationId> link_annotation_id;
    std::optional<core::AnnotationId> element_annotation_id;
    std::string href;
};

struct DecorationItem {
    Rect doc_rect;
    std::uint32_t fill_rgba{0};
    std::uint32_t border_rgba{0};
    float border_thickness{0.0f};
    bool left_accent_bar{false};
};

struct ImageDrawItem {
    Rect doc_rect;
    core::LogicalRange logical_range;
    std::string image_uri;
    std::string alt_text;
    core::NormalizedRect uv_crop{0.0f, 0.0f, 1.0f, 1.0f};
    std::optional<core::ImageSpanRef> transclusion_source;
    core::AnnotationId annotation_id;
};

class SpanRectMap {
public:
    struct Entry {
        core::LogicalRange logical_range;
        Rect doc_rect;
        FontRole font_role{FontRole::Body};
        std::string text;
    };

    void clear() noexcept { entries_.clear(); }
    void add_entry(Entry entry) { entries_.push_back(std::move(entry)); }

    // Returns exact visual rects (potentially multiple lines) covering the given logical byte range.
    [[nodiscard]] std::vector<Rect> rects_for_logical_range(
        core::LogicalRange range,
        const TextMeasurer& measurer) const;

    // Convenience overload returning whole run rects overlapping range without re-measuring sub-slices.
    [[nodiscard]] std::vector<Rect> rects_for_logical_range_coarse(core::LogicalRange range) const;

    // Maps an external I-space origin SpanRef to all visual rects in doc where that span is displayed or transcluded.
    [[nodiscard]] std::vector<Rect> rects_for_origin_span(
        const core::XanaduDocument& doc,
        const core::SpanRef& origin_span,
        const TextMeasurer& measurer) const;

    // Hit-tests a document-space point (doc_x, doc_y) back to the nearest UTF-8 codepoint boundary byte offset.
    [[nodiscard]] std::optional<std::uint32_t> hit_test_byte_offset(
        float doc_x, float doc_y, const TextMeasurer& measurer) const;

    [[nodiscard]] const std::vector<Entry>& entries() const noexcept { return entries_; }

private:
    std::vector<Entry> entries_;
};

struct LayoutOutput {
    std::uint64_t doc_revision{0};
    float viewport_width{0.0f};
    float total_height{0.0f};
    std::vector<DecorationItem> decorations;
    std::vector<TextRunItem> text_runs;
    std::vector<ImageDrawItem> images;
    SpanRectMap span_rects;
};

struct LayoutConfig {
    float viewport_width{640.0f};
    float page_padding{16.0f};
    float paragraph_gap{8.0f};
    float max_image_height{420.0f};
    std::uint8_t visible_layer_mask{0x07}; // Bitmask of AnnotationLayer
    bool reader_hide_chrome{false};
    ImageSizeProvider image_size_provider;
};

class LayoutEngine {
public:
    [[nodiscard]] LayoutOutput layout_document(
        const core::XanaduDocument& doc,
        const TextMeasurer& measurer,
        const LayoutConfig& config) const;
};

} // namespace xanadu::layout
