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
