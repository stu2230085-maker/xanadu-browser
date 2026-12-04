#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/layout/bridge_geometry.hpp>
#include <xanadu/layout/layout_engine.hpp>
#include <xanadu/layout/line_breaker.hpp>
#include <xanadu/layout/text_measurer.hpp>

#include <string>

using namespace xanadu;

TEST_CASE("LineBreaker wraps ASCII words and enforces Japanese kinsoku line-start rules") {
    layout::FixedWidthTextMeasurer measurer;

    SUBCASE("English word wrap") {
        const std::string line = "Project Xanadu transclusion browser";
        // Body font is 16px -> 8px per ASCII char. 120px fits ~15 chars.
        const auto spans = layout::break_line_utf8(line, layout::FontRole::Body, measurer, 120.0f);
        REQUIRE(spans.size() >= 3);
        CHECK(line.substr(spans[0].local_start, spans[0].local_end - spans[0].local_start) == "Project Xanadu");
    }

    SUBCASE("Japanese kinsoku prevents '。' from starting a new line") {
        // 5 fullwidth chars = 80px. At max_width=80px, the 6th char '。' must NOT start line 2.
        const std::string jp = "あいうえお。かきくけこ";
        const auto spans = layout::break_line_utf8(jp, layout::FontRole::Body, measurer, 80.0f);
        REQUIRE(spans.size() >= 2);
        const std::string line2 = jp.substr(spans[1].local_start, spans[1].local_end - spans[1].local_start);
        CHECK_FALSE(line2.starts_with("。"));
    }
}

TEST_CASE("LayoutEngine computes multi-line SpanRectMap, transclusion rects, and hit-testing headlessly") {
    auto store = std::make_shared<core::BufferStore>();
    auto doc_a = core::XanaduDocument::create_immutable_snapshot(
        "https://example.org/a",
        "Origin",
        core::DocumentOriginKind::WebHtml,
        "Project Xanadu enables live bidirectional transclusion across panes.",
        store).value();

    auto note = core::XanaduDocument::create_mutable_note("xanadu://notes/layout", "Layout Note", store);
    REQUIRE(note->insert_utf8(0, "Summary: ").is_ok());
    const core::SpanRef transcluded_span{doc_a->id(), 15, 39}; // "enables live bidirectional transclusion"
    REQUIRE(note->transclude(note->byte_length(), transcluded_span).is_ok());

    layout::FixedWidthTextMeasurer measurer;
    layout::LayoutEngine engine;
    layout::LayoutConfig cfg;
    cfg.viewport_width = 220.0f; // Narrow viewport forces multi-line wrap
    cfg.page_padding = 10.0f;

    const auto out = engine.layout_document(*note, measurer, cfg);
    CHECK(out.doc_revision == note->revision());
    CHECK(out.total_height > 40.0f);
    CHECK(!out.text_runs.empty());

    // Origin span lookup must find multi-line rects inside note
    const auto rects = out.span_rects.rects_for_origin_span(*note, transcluded_span, measurer);
    REQUIRE(rects.size() >= 2);
    CHECK(rects[1].y > rects[0].y);

    // Hit-testing inside first run returns a valid UTF-8 byte offset
    const auto hit = out.span_rects.hit_test_byte_offset(rects[0].x + 8.0f, rects[0].y + 4.0f, measurer);
    REQUIRE(hit.has_value());
    CHECK(note->piece_table().is_valid_utf8_boundary(*hit));
}

TEST_CASE("BridgeGeometry handles independent pane scroll clamping, edge pinning, and culling") {
    const layout::PaneViewportGeometry left_vp{layout::Rect{0.0f, 40.0f, 400.0f, 300.0f}, 0.0f};
    const layout::PaneViewportGeometry right_vp{layout::Rect{440.0f, 40.0f, 400.0f, 300.0f}, 0.0f};

    const layout::Rect left_span_doc{16.0f, 100.0f, 200.0f, 22.0f};
    const layout::Rect right_span_doc{16.0f, 180.0f, 200.0f, 22.0f};

    SUBCASE("Both endpoints visible") {
        auto vis = layout::compute_bridge_ribbon(
            std::span(&left_span_doc, 1), left_vp,
            std::span(&right_span_doc, 1), right_vp,
            core::LinkType::Transclusion);
        CHECK(vis.left_state == layout::EndpointPinState::Visible);
        CHECK(vis.right_state == layout::EndpointPinState::Visible);
        CHECK(vis.draw_cross_curve);
        CHECK(vis.left_y0 == doctest::Approx(140.0f));
        CHECK(vis.right_y0 == doctest::Approx(220.0f));

        const auto quads = layout::tessellate_bridge_ribbon(vis, 24);
        CHECK(quads.size() == 24);
    }

    SUBCASE("Left scrolled past top -> PinnedTop while right stays Visible") {
        auto scrolled_left = left_vp;
        scrolled_left.scroll_y = 200.0f; // Span y=100..122 is now above top edge
        auto vis = layout::compute_bridge_ribbon(
            std::span(&left_span_doc, 1), scrolled_left,
            std::span(&right_span_doc, 1), right_vp,
            core::LinkType::Transclusion);
        CHECK(vis.left_state == layout::EndpointPinState::PinnedTop);
        CHECK(vis.right_state == layout::EndpointPinState::Visible);
        CHECK(vis.draw_cross_curve);
        CHECK(vis.left_y0 >= scrolled_left.screen_rect.y);
        CHECK(vis.left_y1 <= scrolled_left.screen_rect.y + 8.0f);
    }

    SUBCASE("Both endpoints off-screen -> culled by default, shown when hovered/forced") {
        auto scrolled_left = left_vp;
        scrolled_left.scroll_y = 200.0f; // PinnedTop
        auto scrolled_right = right_vp;
        const layout::Rect far_below{16.0f, 900.0f, 200.0f, 22.0f}; // PinnedBottom

        auto culled = layout::compute_bridge_ribbon(
            std::span(&left_span_doc, 1), scrolled_left,
            std::span(&far_below, 1), scrolled_right,
            core::LinkType::Transclusion, false);
        CHECK(culled.left_state == layout::EndpointPinState::PinnedTop);
        CHECK(culled.right_state == layout::EndpointPinState::PinnedBottom);
        CHECK_FALSE(culled.draw_cross_curve);
        CHECK(layout::tessellate_bridge_ribbon(culled, 24).empty());

        auto forced = layout::compute_bridge_ribbon(
            std::span(&left_span_doc, 1), scrolled_left,
            std::span(&far_below, 1), scrolled_right,
            core::LinkType::Transclusion, true);
        CHECK(forced.draw_cross_curve);
        CHECK(layout::tessellate_bridge_ribbon(forced, 24).size() == 24);
    }
}

TEST_CASE("LayoutEngine 2-pass table layout handles colspan, cell wrapping, and SpanRectMap") {
    auto store = std::make_shared<core::BufferStore>();
    // Text layout matching html_ingest output:
    // Row 0: "Metric\tResult\n"
    // Row 1: "Latency\t12ms\t99p\n"
    const std::string body = "Metric\tResult\nLatency\t12ms\t99p\n";
    auto doc = core::XanaduDocument::create_immutable_snapshot(
        "https://tbl.example/", "Table", core::DocumentOriginKind::WebHtml, body, store).value();

    auto add_ann = [&](core::AnnotationKind k, std::uint32_t s, std::uint32_t e,
                       std::uint8_t lvl = 0, std::optional<std::string> colspan = std::nullopt) {
        core::StandoffAnnotation a;
        a.kind = k;
        a.range = {s, e};
        a.level_or_depth = lvl;
        if (colspan.has_value()) a.set_attr("colspan", *colspan);
        (void)doc->add_annotation(std::move(a));
    };

    add_ann(core::AnnotationKind::Table, 0, static_cast<std::uint32_t>(body.size()));
    add_ann(core::AnnotationKind::TableRow, 0, 14);
    add_ann(core::AnnotationKind::TableCell, 0, 6, 1);                  // "Metric" (th)
    add_ann(core::AnnotationKind::TableCell, 7, 13, 1, "2");            // "Result" (th colspan=2)
    add_ann(core::AnnotationKind::TableRow, 14, static_cast<std::uint32_t>(body.size()));
    add_ann(core::AnnotationKind::TableCell, 14, 21, 0);                // "Latency"
    add_ann(core::AnnotationKind::TableCell, 22, 26, 0);                // "12ms"
    add_ann(core::AnnotationKind::TableCell, 27, 30, 0);                // "99p"

    layout::FixedWidthTextMeasurer measurer;
    layout::LayoutEngine engine;
    layout::LayoutConfig cfg;
    cfg.viewport_width = 400.0f;

    const auto out = engine.layout_document(*doc, measurer, cfg);
    // 5 cells -> 5 bordered cell decorations + 5 text runs
    CHECK(out.decorations.size() == 5);
    REQUIRE(out.text_runs.size() == 5);
    // Col 0 cells ("Metric" and "Latency") must share the same x coordinate
    CHECK(out.text_runs[0].doc_rect.x == doctest::Approx(out.text_runs[2].doc_rect.x));
    // Row 1 must be strictly below Row 0
    CHECK(out.text_runs[2].doc_rect.y > out.text_runs[0].doc_rect.y);
    // Colspan=2 header box must span wider than col 1 alone
    CHECK(out.decorations[1].doc_rect.w > out.decorations[3].doc_rect.w);
    // SpanRectMap must resolve "12ms" accurately
    const auto rects = out.span_rects.rects_for_logical_range({22, 26}, measurer);
    REQUIRE(rects.size() == 1);
    CHECK(rects[0].x == doctest::Approx(out.text_runs[3].doc_rect.x));
}

TEST_CASE("LayoutEngine mini-math renderer builds stacked fraction, sqrt, scripts, and Greek boxes") {
    auto store = std::make_shared<core::BufferStore>();
    const std::string tex = "\\sum_{i=1}^{n} \\frac{\\alpha + \\pi}{\\sqrt{x^2 + 1}}";
    auto doc = core::XanaduDocument::create_immutable_snapshot(
        "https://math.example/", "Math", core::DocumentOriginKind::WebHtml, tex, store).value();

    core::StandoffAnnotation a;
    a.kind = core::AnnotationKind::MathBlock;
    a.range = {0, static_cast<std::uint32_t>(tex.size())};
    a.marker_or_note = tex;
    (void)doc->add_annotation(std::move(a));

    layout::FixedWidthTextMeasurer measurer;
    layout::LayoutEngine engine;
    layout::LayoutConfig cfg;
    cfg.viewport_width = 500.0f;

    const auto out = engine.layout_document(*doc, measurer, cfg);
    // Block chrome + fraction bar + sqrt vinculum overbar -> at least 3 decorations
    CHECK(out.decorations.size() >= 3);

    bool saw_sum = false;
    bool saw_alpha = false;
    bool saw_pi = false;
    bool saw_sqrt = false;
    for (const auto& run : out.text_runs) {
        if (run.text == "\xE2\x88\x91") saw_sum = true;
        if (run.text == "\xCE\xB1") saw_alpha = true;
        if (run.text == "\xCF\x80") saw_pi = true;
        if (run.text == "\xE2\x88\x9A") saw_sqrt = true;
    }
    CHECK(saw_sum);
    CHECK(saw_alpha);
    CHECK(saw_pi);
    CHECK(saw_sqrt);

    // Stacked fraction box must be taller than a single line of body text
    const auto span_rects = out.span_rects.rects_for_logical_range_coarse({0, static_cast<std::uint32_t>(tex.size())});
    REQUIRE(span_rects.size() == 1);
    CHECK(span_rects[0].h > measurer.font_metrics(layout::FontRole::Body).line_height_px * 1.8f);
}

TEST_CASE("LayoutEngine lays out ImageDrawItem with ImageSizeProvider and projects crop bridge rects") {
    auto store = std::make_shared<core::BufferStore>();
    const std::string body(core::kObjectReplacementCharUtf8);
    auto doc = core::XanaduDocument::create_immutable_snapshot(
        "xanadu://notes/fig1", "Figure Note", core::DocumentOriginKind::LocalFile, body, store).value();

    core::StandoffAnnotation img;
    img.kind = core::AnnotationKind::Image;
    img.range = {0, static_cast<std::uint32_t>(body.size())};
    img.href = "https://paper.example/diagram.png";
    img.marker_or_note = "Architecture";
    img.set_attr("origin_doc_id", "https://paper.example/doc#fnv:0123456789abcdef");
    img.set_attr("crop_x", "0.25");
    img.set_attr("crop_y", "0.50");
    img.set_attr("crop_w", "0.50");
    img.set_attr("crop_h", "0.25");
    (void)doc->add_annotation(std::move(img));

    layout::FixedWidthTextMeasurer measurer;
    layout::LayoutEngine engine;
    layout::LayoutConfig cfg;
    cfg.viewport_width = 600.0f;
    cfg.image_size_provider = [](std::string_view uri) -> std::optional<layout::ImageDimensionsHint> {
        if (uri == "https://paper.example/diagram.png") {
            return layout::ImageDimensionsHint{800, 400};
        }
        return std::nullopt;
    };

    const auto out = engine.layout_document(*doc, measurer, cfg);
    REQUIRE(out.images.size() == 1);
    const auto& item = out.images[0];
    // Natural 800x400 * crop (0.50 x 0.25) = 400 x 100 (fits cleanly in 568px content width)
    CHECK(item.doc_rect.w == doctest::Approx(400.0f));
    CHECK(item.doc_rect.h == doctest::Approx(100.0f));
    REQUIRE(item.transclusion_source.has_value());
    CHECK(item.transclusion_source->origin_doc_id.value == "https://paper.example/doc#fnv:0123456789abcdef");

    // Verify project_image_crop_rect maps normalized crop back to exact sub-rect on full source image
    const layout::Rect full_src_rect{16.0f, 40.0f, 800.0f, 400.0f};
    const layout::Rect sub = layout::project_image_crop_rect(full_src_rect, item.uv_crop);
    CHECK(sub.x == doctest::Approx(216.0f));
    CHECK(sub.y == doctest::Approx(240.0f));
    CHECK(sub.w == doctest::Approx(400.0f));
    CHECK(sub.h == doctest::Approx(100.0f));
}

