#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <xanadu/core/annotation.hpp>
#include <xanadu/core/buffer_store.hpp>
#include <xanadu/core/document.hpp>
#include <xanadu/core/link_store.hpp>
#include <xanadu/core/piece_table.hpp>
#include <xanadu/foundation/utf8.hpp>

#include <filesystem>
#include <random>
#include <string>

using namespace xanadu::core;

TEST_CASE("UTF-8 validation, codepoint boundaries, and grapheme boundaries") {
    const std::string jp = "あいう🌐"; // 3 + 3 + 3 + 4 = 13 bytes
    CHECK(utf8::is_valid(jp));
    CHECK(utf8::is_codepoint_boundary(jp, 0));
    CHECK_FALSE(utf8::is_codepoint_boundary(jp, 1));
    CHECK_FALSE(utf8::is_codepoint_boundary(jp, 2));
    CHECK(utf8::is_codepoint_boundary(jp, 3));
    CHECK(utf8::is_codepoint_boundary(jp, 9));
    CHECK_FALSE(utf8::is_codepoint_boundary(jp, 10));
    CHECK(utf8::is_codepoint_boundary(jp, 13));

    CHECK(utf8::snap_to_codepoint_boundary(jp, 1, utf8::SnapDirection::Floor) == 0);
    CHECK(utf8::snap_to_codepoint_boundary(jp, 1, utf8::SnapDirection::Ceil) == 3);

    // Combining Japanese dakuten: 'か' (E3 81 8B) + U+3099 (E3 82 99) = 6 bytes, 1 grapheme cluster
    const std::string combining = "\xE3\x81\x8B\xE3\x82\x99X";
    CHECK(utf8::next_grapheme_boundary(combining, 0) == 6);
    CHECK(utf8::snap_to_grapheme_boundary(combining, 3, utf8::SnapDirection::Floor) == 0);
    CHECK(utf8::snap_to_grapheme_boundary(combining, 3, utf8::SnapDirection::Ceil) == 6);

    // Invalid UTF-8 sanitization
    const std::string bad = std::string("ok") + char(0xFF) + "!";
    CHECK_FALSE(utf8::is_valid(bad));
    const std::string cleaned = utf8::sanitize(bad);
    CHECK(utf8::is_valid(cleaned));
    CHECK(cleaned.find("ok") == 0);
}

TEST_CASE("PieceTable zero-copy transclusion, mid-span edit splitting, and UTF-8 boundary guards") {
    auto store = std::make_shared<BufferStore>();
    auto doc_a_res = XanaduDocument::create_immutable_snapshot(
        "https://example.org/xanadu",
        "Origin A",
        DocumentOriginKind::WebHtml,
        "Project Xanadu は双方向ハイパーテキストの原点である。",
        store);
    REQUIRE(doc_a_res.is_ok());
    auto& doc_a = *doc_a_res.value();

    // Verify BufferStore pointer identity (zero copy)
    const auto origin_ptr = store->find(doc_a.id());
    REQUIRE(origin_ptr != nullptr);
    const char* raw_addr_before = origin_ptr->data();

    auto note = XanaduDocument::create_mutable_note("xanadu://notes/study", "Study Note", store);
    REQUIRE(note->insert_utf8(0, "引用: ").is_ok());

    // Transclude "双方向ハイパーテキスト" from doc_a
    const std::string full_a = doc_a.text_all();
    const std::string target_phrase = "双方向ハイパーテキスト";
    const auto pos = static_cast<std::uint32_t>(full_a.find(target_phrase));
    const auto len = static_cast<std::uint32_t>(target_phrase.size());
    REQUIRE(pos != std::string::npos);

    const SpanRef quoted_span{doc_a.id(), pos, len};
    REQUIRE(note->transclude(note->byte_length(), quoted_span).is_ok());
    CHECK(note->text_all() == "引用: 双方向ハイパーテキスト");
    CHECK(store->find(doc_a.id())->data() == raw_addr_before); // Zero copy confirmed

    // Attempting to insert in the middle of a 3-byte Japanese UTF-8 character must be rejected
    const auto bad_offset = static_cast<std::uint32_t>(std::string("引用: ").size()) + 1;
    auto bad_ins = note->insert_utf8(bad_offset, "X");
    REQUIRE(bad_ins.is_err());
    CHECK(bad_ins.error() == CoreError::InvalidUtf8Boundary);

    // Insert "[注]" cleanly between "双方向" (9 bytes) and "ハイパーテキスト"
    const auto split_offset = static_cast<std::uint32_t>(std::string("引用: 双方向").size());
    REQUIRE(note->insert_utf8(split_offset, "[注]").is_ok());
    CHECK(note->text_all() == "引用: 双方向[注]ハイパーテキスト");

    // locate_origin_span must return BOTH split fragments with exact I-space coordinates!
    const auto located = note->piece_table().locate_origin_span(quoted_span);
    REQUIRE(located.size() == 2);
    CHECK(note->text_slice(located[0].first).value() == "双方向");
    CHECK(note->text_slice(located[1].first).value() == "ハイパーテキスト");
    CHECK(located[0].second.byte_offset == pos);
    CHECK(located[1].second.byte_offset == pos + 9);
}

TEST_CASE("AnnotationSet 6-case edit rebasing and generational SlotMap safety") {
    auto store = std::make_shared<BufferStore>();
    auto note = XanaduDocument::create_mutable_note("xanadu://notes/edit", "Edit Test", store);
    REQUIRE(note->insert_utf8(0, "AAA BBB CCC DDD EEE").is_ok());

    auto make_ann = [&](std::uint32_t s, std::uint32_t e, std::string id_str) {
        StandoffAnnotation a;
        a.range = LogicalRange{s, e};
        a.kind = AnnotationKind::UserHighlight;
        a.layer = AnnotationLayer::UserNotes;
        a.dom_id = std::move(id_str);
        return note->add_annotation(std::move(a)).value();
    };

    const auto id_before = make_ann(0, 3, "before");     // "AAA"
    const auto id_left_ov = make_ann(2, 6, "left_ov");   // "A BB"
    const auto id_inside = make_ann(5, 7, "inside");     // "BB"
    const auto id_enclose = make_ann(4, 15, "enclose");  // "BBB CCC DDD"
    const auto id_right_ov = make_ann(9, 14, "right_ov");// "CC DD"
    const auto id_after = make_ann(16, 19, "after");     // "EEE"

    // Erase [4, 11) -> removes "BBB CCC" (7 bytes)
    REQUIRE(note->erase_range(LogicalRange{4, 11}).is_ok());
    CHECK(note->text_all() == "AAA  DDD EEE");

    // Case 1: Strictly before -> unchanged [0, 3)
    REQUIRE(note->annotations().get(id_before) != nullptr);
    CHECK(note->annotations().get(id_before)->range == LogicalRange{0, 3});

    // Case 6: Right partial overlap [2, 6) clipped to [2, 4)
    REQUIRE(note->annotations().get(id_left_ov) != nullptr);
    CHECK(note->annotations().get(id_left_ov)->range == LogicalRange{2, 4});

    // Case 4: Fully covered [5, 7) -> tombstoned (stale generational handle returns nullptr)
    CHECK(note->annotations().get(id_inside) == nullptr);
    CHECK_FALSE(note->annotations().find_by_dom_id("inside").has_value());

    // Case 3: Strictly enclosing [4, 15) -> contracted by 7 bytes to [4, 8)
    REQUIRE(note->annotations().get(id_enclose) != nullptr);
    CHECK(note->annotations().get(id_enclose)->range == LogicalRange{4, 8});

    // Case 5: Left partial overlap [9, 14) -> starts at edit_pos (4), ends at 14 - 7 = 7
    REQUIRE(note->annotations().get(id_right_ov) != nullptr);
    CHECK(note->annotations().get(id_right_ov)->range == LogicalRange{4, 7});

    // Case 2: Strictly after [16, 19) -> shifted by -7 to [9, 12)
    REQUIRE(note->annotations().get(id_after) != nullptr);
    CHECK(note->annotations().get(id_after)->range == LogicalRange{9, 12});
    CHECK(note->text_slice(note->annotations().get(id_after)->range).value() == "EEE");
}

TEST_CASE("XanaduDocument replace_annotation_text keeps parent alive and tombstones children") {
    auto store = std::make_shared<BufferStore>();
    auto doc = XanaduDocument::create_immutable_snapshot(
        "https://example.org/dom",
        "DOM Test",
        DocumentOriginKind::WebHtml,
        "Hello World!",
        store).value();

    StandoffAnnotation parent;
    parent.range = LogicalRange{0, 11};
    parent.tag_name = "div";
    parent.dom_id = "box";
    const auto parent_id = doc->add_annotation(std::move(parent)).value();

    StandoffAnnotation child;
    child.range = LogicalRange{6, 11};
    child.tag_name = "span";
    child.dom_id = "inner";
    const auto child_id = doc->add_annotation(std::move(child)).value();

    REQUIRE(doc->replace_annotation_text(parent_id, "Xanadu").is_ok());
    CHECK(doc->text_all() == "Xanadu!");
    REQUIRE(doc->annotations().get(parent_id) != nullptr);
    CHECK(doc->annotations().get(parent_id)->range == LogicalRange{0, 6});
    CHECK(doc->annotations().get(child_id) == nullptr); // Destroyed by parent textContent assignment
}

TEST_CASE("Randomized fuzz test: 1,000 UTF-8 edits preserve PieceTable & AnnotationSet invariants") {
    auto store = std::make_shared<BufferStore>();
    auto note = XanaduDocument::create_mutable_note("xanadu://notes/fuzz", "Fuzz", store);
    REQUIRE(note->insert_utf8(0, "初期テキストAlphaBeta日本語🌐テスト").is_ok());

    std::mt19937 rng(42);
    const std::vector<std::string> samples = {"a", "XYZ", "漢", "かな", "🔗", "\n"};

    for (int step = 0; step < 1000; ++step) {
        const std::string cur = note->text_all();
        REQUIRE(utf8::is_valid(cur));
        REQUIRE(cur.size() == note->byte_length());

        // Collect all valid UTF-8 codepoint boundaries
        std::vector<std::uint32_t> bounds;
        for (std::uint32_t i = 0; i <= cur.size(); ++i) {
            if (utf8::is_codepoint_boundary(cur, i)) {
                bounds.push_back(i);
            }
        }

        const int op = static_cast<int>(rng() % 3);
        if (op == 0 || cur.empty()) {
            const std::uint32_t pos = bounds[rng() % bounds.size()];
            const std::string& ins = samples[rng() % samples.size()];
            REQUIRE(note->insert_utf8(pos, ins).is_ok());
        } else if (op == 1 && bounds.size() >= 2) {
            std::size_t a = rng() % bounds.size();
            std::size_t b = rng() % bounds.size();
            if (a > b) std::swap(a, b);
            if (a < b) {
                REQUIRE(note->erase_range(LogicalRange{bounds[a], bounds[b]}).is_ok());
            }
        } else if (bounds.size() >= 2) {
            std::size_t a = rng() % bounds.size();
            std::size_t b = rng() % bounds.size();
            if (a > b) std::swap(a, b);
            StandoffAnnotation ann;
            ann.range = LogicalRange{bounds[a], bounds[b]};
            ann.kind = AnnotationKind::UserHighlight;
            REQUIRE(note->add_annotation(std::move(ann)).is_ok());
        }

        // Verify invariants across every live annotation
        const std::string after = note->text_all();
        for (const auto* ann : note->annotations().all_live()) {
            REQUIRE(ann->range.start_byte <= ann->range.end_byte);
            REQUIRE(ann->range.end_byte <= after.size());
            REQUIRE(utf8::is_codepoint_boundary(after, ann->range.start_byte));
            REQUIRE(utf8::is_codepoint_boundary(after, ann->range.end_byte));
        }
    }
}

TEST_CASE("LinkStore SQLite bidirectional queries and xanadu:// note persistence across DB reopen") {
    const auto tmp_db = std::filesystem::temp_directory_path() / "xanadu_test_core_links.sqlite3";
    std::error_code ec;
    std::filesystem::remove(tmp_db, ec);

    DocumentId doc_a_id;
    {
        auto db_res = LinkStore::open(tmp_db);
        REQUIRE(db_res.is_ok());
        auto& db = db_res.value();

        auto store = std::make_shared<BufferStore>();
        auto doc_a = XanaduDocument::create_immutable_snapshot(
            "https://example.org/a", "Doc A", DocumentOriginKind::WebHtml, "Hello Xanadu World", store).value();
        doc_a_id = doc_a->id();

        auto note = XanaduDocument::create_mutable_note("xanadu://notes/synth", "Synthesis", store);
        REQUIRE(note->insert_utf8(0, "Note: ").is_ok());
        REQUIRE(note->transclude(note->byte_length(), SpanRef{doc_a_id, 6, 6}).is_ok()); // "Xanadu"

        StandoffAnnotation hl;
        hl.range = LogicalRange{0, 4};
        hl.kind = AnnotationKind::UserHighlight;
        hl.layer = AnnotationLayer::UserNotes;
        hl.marker_or_note = "important";
        REQUIRE(note->add_annotation(std::move(hl)).is_ok());

        REQUIRE(db.save_xanadu_document(*note).is_ok());

        // Forward link from note -> doc_a
        auto fwd = db.get_forward_links(note->id());
        REQUIRE(fwd.is_ok());
        REQUIRE(fwd.value().size() == 1);
        CHECK(fwd.value()[0].type == LinkType::Transclusion);
        CHECK(fwd.value()[0].target == SpanRef{doc_a_id, 6, 6});

        // Backlink query on doc_a
        auto back = db.get_backlinks(doc_a_id);
        REQUIRE(back.is_ok());
        REQUIRE(back.value().size() == 1);
        CHECK(back.value()[0].source.doc_id == note->id());

        // Overlapping span backlink query
        auto ov_hit = db.get_backlinks_overlapping(SpanRef{doc_a_id, 8, 2});
        REQUIRE(ov_hit.is_ok());
        CHECK(ov_hit.value().size() == 1);

        auto ov_miss = db.get_backlinks_overlapping(SpanRef{doc_a_id, 0, 5});
        REQUIRE(ov_miss.is_ok());
        CHECK(ov_miss.value().empty());
    }

    // Reopen DB with a brand-new empty BufferStore to verify full restart persistence
    {
        auto db_res = LinkStore::open(tmp_db);
        REQUIRE(db_res.is_ok());
        auto fresh_store = std::make_shared<BufferStore>();
        auto loaded = db_res.value().load_xanadu_document("xanadu://notes/synth", fresh_store);
        REQUIRE(loaded.is_ok());
        CHECK(loaded.value()->text_all() == "Note: Xanadu");
        CHECK(loaded.value()->annotations().live_count() == 1);
        CHECK(loaded.value()->piece_table().locate_origin_span(SpanRef{doc_a_id, 6, 6}).size() == 1);
    }

    std::filesystem::remove(tmp_db, ec);
}

TEST_CASE("ImageSpanRef persists in LinkStore and U+FFFC anchor rebases cleanly on text edits") {
    auto db = LinkStore::open(":memory:").value();
    auto store = std::make_shared<BufferStore>();
    auto note = XanaduDocument::create_mutable_note("xanadu://notes/fig-note", "Figure Note", store);

    REQUIRE(note->insert_utf8(0, "Figure: ").is_ok());
    const std::uint32_t img_pos = note->byte_length();
    REQUIRE(note->insert_utf8(img_pos, kObjectReplacementCharUtf8).is_ok());

    StandoffAnnotation img_ann;
    img_ann.range = LogicalRange{img_pos, img_pos + 3};
    img_ann.kind = AnnotationKind::Image;
    img_ann.tag_name = "img";
    img_ann.href = "https://example.org/diagram.png";
    const auto ann_id = note->add_annotation(std::move(img_ann)).value();

    // Prepending UTF-8 text before U+FFFC shifts image annotation cleanly by exact byte length
    const std::string prefix = "前置テキスト: ";
    REQUIRE(note->insert_utf8(0, prefix).is_ok());
    const auto* rebased = note->annotations().get(ann_id);
    REQUIRE(rebased != nullptr);
    CHECK(rebased->range.start_byte == img_pos + prefix.size());
    CHECK(note->text_slice(rebased->range).value() == kObjectReplacementCharUtf8);

    // Persist rectangular image transclusion and verify forward/backlink queries
    ImageSpanRef crop{DocumentId{"https://example.org/paper#fnv:0123456789abcdef"},
                      "https://example.org/diagram.png",
                      NormalizedRect{0.25f, 0.10f, 0.50f, 0.40f}};
    CHECK(crop.crop.is_valid());
    REQUIRE(db.put_image_transclusion(note->id(), rebased->range.start_byte, crop).is_ok());

    auto fwd = db.get_image_transclusions_from(note->id()).value();
    REQUIRE(fwd.size() == 1);
    CHECK(fwd[0].target_image.image_uri == "https://example.org/diagram.png");
    CHECK(fwd[0].target_image.crop.x == doctest::Approx(0.25f));
    CHECK(fwd[0].target_image.crop.w == doctest::Approx(0.50f));

    auto back = db.get_image_backlinks(crop.origin_doc_id).value();
    REQUIRE(back.size() == 1);
    CHECK(back[0].source_doc_id == note->id());
}

