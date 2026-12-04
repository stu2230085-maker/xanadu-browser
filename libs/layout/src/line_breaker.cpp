#include <xanadu/layout/line_breaker.hpp>

#include <xanadu/foundation/utf8.hpp>

#include <algorithm>

namespace xanadu::layout {

namespace {

bool is_cjk_or_fullwidth(char32_t cp) noexcept {
    return (cp >= 0x3000 && cp <= 0x30FF) || // CJK Symbols, Hiragana, Katakana
           (cp >= 0x3400 && cp <= 0x9FFF) || // CJK Unified Ideographs
           (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFF01 && cp <= 0xFF60) || // Fullwidth forms
           (cp >= 0x20000 && cp <= 0x2FA1F);
}

// Japanese line-start prohibited characters (gyoto kinsoku)
bool is_line_start_prohibited(char32_t cp) noexcept {
    switch (cp) {
        case U'、': case U'。': case U'，': case U'．': case U'・':
        case U'：': case U'；': case U'？': case U'！':
        case U'）': case U'」': case U'』': case U'】': case U'〉': case U'》': case U'〕':
        case U'ー': case U'っ': case U'ゃ': case U'ゅ': case U'ょ':
        case U'ッ': case U'ャ': case U'ュ': case U'ョ':
        case U',': case U'.': case U'!': case U'?': case U')': case U']': case U';': case U':':
            return true;
        default:
            return false;
    }
}

} // namespace

std::vector<LineBreakSpan> break_line_utf8(
    std::string_view utf8_line,
    FontRole role,
    const TextMeasurer& measurer,
    float max_width_px,
    bool preserve_whitespace) {

    std::vector<LineBreakSpan> lines;
    if (utf8_line.empty()) {
        lines.push_back(LineBreakSpan{0, 0, 0.0f});
        return lines;
    }
    if (max_width_px <= 1.0f) {
        max_width_px = 1.0f;
    }

    const float full_w = measurer.measure_width(role, utf8_line);
    if (full_w <= max_width_px) {
        lines.push_back(LineBreakSpan{0, static_cast<std::uint32_t>(utf8_line.size()), full_w});
        return lines;
    }

    // Collect codepoint byte boundaries and values
    struct CpInfo {
        std::size_t start;
        std::size_t end;
        char32_t cp;
        float w;
    };
    std::vector<CpInfo> cps;
    cps.reserve(utf8_line.size());
    std::size_t pos = 0;
    while (pos < utf8_line.size()) {
        const std::size_t s = pos;
        const char32_t cp = core::utf8::decode_next(utf8_line, pos);
        const float w = measurer.measure_width(role, utf8_line.substr(s, pos - s));
        cps.push_back(CpInfo{s, pos, cp, w});
    }

    std::size_t idx = 0;
    while (idx < cps.size()) {
        if (!preserve_whitespace && !lines.empty()) {
            while (idx < cps.size() && (cps[idx].cp == U' ' || cps[idx].cp == U'\t')) {
                ++idx;
            }
            if (idx >= cps.size()) {
                break;
            }
        }

        const std::size_t line_start_idx = idx;
        float acc_w = 0.0f;
        std::size_t last_good_break = line_start_idx;
        bool has_good_break = false;

        while (idx < cps.size()) {
            const float next_w = acc_w + cps[idx].w;
            if (next_w > max_width_px && idx > line_start_idx) {
                break;
            }
            acc_w = next_w;
            const std::size_t after = idx + 1;
            const bool next_prohibited = (after < cps.size()) && is_line_start_prohibited(cps[after].cp);

            if (!next_prohibited) {
                if (cps[idx].cp == U' ' || cps[idx].cp == U'\t' || cps[idx].cp == U'-' ||
                    is_cjk_or_fullwidth(cps[idx].cp) ||
                    (after < cps.size() && is_cjk_or_fullwidth(cps[after].cp))) {
                    last_good_break = after;
                    has_good_break = true;
                }
            }
            ++idx;
        }

        std::size_t cut_idx = idx;
        if (idx < cps.size()) {
            // Kinsoku push-out: avoid starting the next line with a prohibited character
            if (has_good_break && last_good_break > line_start_idx) {
                cut_idx = last_good_break;
            } else if (is_line_start_prohibited(cps[idx].cp) && idx > line_start_idx + 1) {
                cut_idx = idx - 1;
            }
        }

        if (cut_idx <= line_start_idx) {
            cut_idx = line_start_idx + 1; // Always make forward progress
        }

        std::size_t visual_end_idx = cut_idx;
        if (!preserve_whitespace && cut_idx < cps.size()) {
            while (visual_end_idx > line_start_idx && cps[visual_end_idx - 1].cp == U' ') {
                --visual_end_idx;
            }
        }

        const auto byte_s = static_cast<std::uint32_t>(cps[line_start_idx].start);
        const auto byte_e = static_cast<std::uint32_t>(
            visual_end_idx > line_start_idx ? cps[visual_end_idx - 1].end : cps[line_start_idx].end);
        const float line_w = measurer.measure_width(role, utf8_line.substr(byte_s, byte_e - byte_s));
        lines.push_back(LineBreakSpan{byte_s, byte_e, line_w});

        idx = cut_idx;
    }

    return lines;
}

} // namespace xanadu::layout
