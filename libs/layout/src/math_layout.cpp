#include "math_layout.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace xanadu::layout::detail {

namespace {

constexpr std::uint32_t kColMathText   = 0xF0F6FCFF;
constexpr std::uint32_t kColMathOp     = 0x79C0FFFF;
constexpr std::uint32_t kColMathBar    = 0xC9D1D9FF;
constexpr std::uint32_t kColMathBg     = 0x161B22CC;
constexpr std::uint32_t kColMathBorder = 0x30363DFF;

constexpr int kMaxParseDepth = 16;
constexpr int kMaxNodes = 256;

std::string resolve_tex_command(std::string_view cmd) {
    static const std::unordered_map<std::string_view, std::string_view> kSymbols = {
        {"alpha", "\xCE\xB1"}, {"beta", "\xCE\xB2"}, {"gamma", "\xCE\xB3"},
        {"delta", "\xCE\xB4"}, {"epsilon", "\xCE\xB5"}, {"varepsilon", "\xCE\xB5"},
        {"zeta", "\xCE\xB6"}, {"eta", "\xCE\xB7"}, {"theta", "\xCE\xB8"},
        {"iota", "\xCE\xB9"}, {"kappa", "\xCE\xBA"}, {"lambda", "\xCE\xBB"},
        {"mu", "\xCE\xBC"}, {"nu", "\xCE\xBD"}, {"xi", "\xCE\xBE"},
        {"pi", "\xCF\x80"}, {"rho", "\xCF\x81"}, {"sigma", "\xCF\x83"},
        {"tau", "\xCF\x84"}, {"upsilon", "\xCF\x85"}, {"phi", "\xCF\x86"},
        {"chi", "\xCF\x87"}, {"psi", "\xCF\x88"}, {"omega", "\xCF\x89"},
        {"Gamma", "\xCE\x93"}, {"Delta", "\xCE\x94"}, {"Theta", "\xCE\x98"},
        {"Lambda", "\xCE\x9B"}, {"Pi", "\xCE\xA0"}, {"Sigma", "\xCE\xA3"},
        {"Phi", "\xCE\xA6"}, {"Psi", "\xCE\xA8"}, {"Omega", "\xCE\xA9"},
        {"sum", "\xE2\x88\x91"}, {"prod", "\xE2\x88\x8F"}, {"int", "\xE2\x88\xAB"},
        {"pm", "\xC2\xB1"}, {"mp", "\xE2\x88\x93"}, {"times", "\xC3\x97"},
        {"div", "\xC3\xB7"}, {"cdot", "\xC2\xB7"}, {"le", "\xE2\x89\xA4"},
        {"leq", "\xE2\x89\xA4"}, {"ge", "\xE2\x89\xA5"}, {"geq", "\xE2\x89\xA5"},
        {"ne", "\xE2\x89\xA0"}, {"neq", "\xE2\x89\xA0"}, {"approx", "\xE2\x89\x88"},
        {"equiv", "\xE2\x89\xA1"}, {"infty", "\xE2\x88\x9E"}, {"to", "\xE2\x86\x92"},
        {"rightarrow", "\xE2\x86\x92"}, {"leftarrow", "\xE2\x86\x90"},
        {"Rightarrow", "\xE2\x87\x92"}, {"partial", "\xE2\x88\x82"},
        {"nabla", "\xE2\x88\x87"}, {"in", "\xE2\x88\x88"}, {"notin", "\xE2\x88\x89"},
        {"forall", "\xE2\x88\x80"}, {"exists", "\xE2\x88\x83"},
        {"cup", "\xE2\x88\xAA"}, {"cap", "\xE2\x88\xA9"},
        {"subset", "\xE2\x8A\x82"}, {"subseteq", "\xE2\x8A\x86"},
        {"ldots", "\xE2\x80\xA6"}, {"cdots", "\xE2\x8B\xAF"},
        {"quad", "  "}, {"qquad", "    "}, {",", " "}, {";", " "}, {"!", ""},
        {"left", ""}, {"right", ""}
    };
    if (const auto it = kSymbols.find(cmd); it != kSymbols.end()) {
        return std::string(it->second);
    }
    return std::string(cmd);
}

enum class MathNodeKind : std::uint8_t {
    Atom,
    Row,
    Frac,
    Sqrt,
    Script
};

struct MathNode {
    MathNodeKind kind{MathNodeKind::Atom};
    std::string text;
    bool is_operator{false};
    std::vector<std::unique_ptr<MathNode>> children;
    std::unique_ptr<MathNode> num;
    std::unique_ptr<MathNode> den;
    std::unique_ptr<MathNode> base;
    std::unique_ptr<MathNode> sub;
    std::unique_ptr<MathNode> sup;

    // Computed layout metrics
    MathBoxMetrics metrics;
    FontRole font{FontRole::Italic};
};

class TexParser {
public:
    explicit TexParser(std::string_view input) : src_(input) {}

    std::unique_ptr<MathNode> parse() {
        return parse_sequence(false, 0);
    }

private:
    void skip_ws() {
        while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_])) != 0) {
            ++pos_;
        }
    }

    std::unique_ptr<MathNode> make_node(MathNodeKind k) {
        ++node_count_;
        auto n = std::make_unique<MathNode>();
        n->kind = k;
        return n;
    }

    std::unique_ptr<MathNode> parse_sequence(bool stop_at_rbrace, int depth) {
        auto row = make_node(MathNodeKind::Row);
        if (depth > kMaxParseDepth) {
            return row;
        }
        while (pos_ < src_.size() && node_count_ < kMaxNodes) {
            skip_ws();
            if (pos_ >= src_.size()) break;
            if (stop_at_rbrace && src_[pos_] == '}') {
                ++pos_;
                break;
            }
            auto atom = parse_scripted_atom(depth + 1);
            if (atom) {
                row->children.push_back(std::move(atom));
            } else {
                ++pos_;
            }
        }
        return row;
    }

    std::unique_ptr<MathNode> parse_scripted_atom(int depth) {
        auto base = parse_primary(depth);
        if (!base) return nullptr;

        std::unique_ptr<MathNode> sub;
        std::unique_ptr<MathNode> sup;

        while (pos_ < src_.size() && node_count_ < kMaxNodes) {
            skip_ws();
            if (pos_ >= src_.size()) break;
            if (src_[pos_] == '_' && !sub) {
                ++pos_;
                sub = parse_primary(depth + 1);
            } else if (src_[pos_] == '^' && !sup) {
                ++pos_;
                sup = parse_primary(depth + 1);
            } else {
                break;
            }
        }

        if (sub || sup) {
            auto sc = make_node(MathNodeKind::Script);
            sc->base = std::move(base);
            sc->sub = std::move(sub);
            sc->sup = std::move(sup);
            return sc;
        }
        return base;
    }

    std::unique_ptr<MathNode> parse_primary(int depth) {
        skip_ws();
        if (pos_ >= src_.size() || depth > kMaxParseDepth || node_count_ >= kMaxNodes) {
            return nullptr;
        }
        const char c = src_[pos_];
        if (c == '{') {
            ++pos_;
            return parse_sequence(true, depth + 1);
        }
        if (c == '}') {
            return nullptr;
        }
        if (c == '\\') {
            ++pos_;
            if (pos_ >= src_.size()) return nullptr;
            std::string cmd;
            if (std::isalpha(static_cast<unsigned char>(src_[pos_])) != 0) {
                while (pos_ < src_.size() && std::isalpha(static_cast<unsigned char>(src_[pos_])) != 0) {
                    cmd.push_back(src_[pos_++]);
                }
            } else {
                cmd.push_back(src_[pos_++]);
            }

            if (cmd == "frac" || cmd == "dfrac" || cmd == "tfrac") {
                auto fr = make_node(MathNodeKind::Frac);
                fr->num = parse_primary(depth + 1);
                fr->den = parse_primary(depth + 1);
                if (!fr->num) fr->num = make_node(MathNodeKind::Atom);
                if (!fr->den) fr->den = make_node(MathNodeKind::Atom);
                return fr;
            }
            if (cmd == "sqrt") {
                auto sq = make_node(MathNodeKind::Sqrt);
                sq->base = parse_primary(depth + 1);
                if (!sq->base) sq->base = make_node(MathNodeKind::Atom);
                return sq;
            }
            if (cmd == "text" || cmd == "mathrm" || cmd == "operatorname") {
                auto inner = parse_primary(depth + 1);
                if (inner) inner->font = FontRole::Body;
                return inner;
            }

            auto atom = make_node(MathNodeKind::Atom);
            atom->text = resolve_tex_command(cmd);
            atom->is_operator = (cmd == "sum" || cmd == "prod" || cmd == "int" ||
                                 cmd == "pm" || cmd == "times" || cmd == "le" || cmd == "ge" ||
                                 cmd == "ne" || cmd == "approx" || cmd == "to" || cmd == "rightarrow");
            atom->font = (cmd == "sum" || cmd == "prod" || cmd == "int") ? FontRole::Heading2 : FontRole::Body;
            return atom;
        }

        // Number literal
        if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
            auto atom = make_node(MathNodeKind::Atom);
            while (pos_ < src_.size() &&
                   (std::isdigit(static_cast<unsigned char>(src_[pos_])) != 0 || src_[pos_] == '.')) {
                atom->text.push_back(src_[pos_++]);
            }
            atom->font = FontRole::Body;
            return atom;
        }

        // Single ASCII variable or operator or full UTF-8 codepoint
        auto atom = make_node(MathNodeKind::Atom);
        if (c == '+' || c == '-' || c == '=' || c == '<' || c == '>' || c == '/' || c == ',') {
            atom->text = (c == ',') ? ", " : (std::string(" ") + c + " ");
            atom->is_operator = true;
            atom->font = FontRole::Body;
            ++pos_;
            return atom;
        }

        // Consume one UTF-8 codepoint
        std::size_t end = pos_ + 1;
        while (end < src_.size() && (static_cast<std::uint8_t>(src_[end]) & 0xC0) == 0x80) {
            ++end;
        }
        atom->text.assign(src_.substr(pos_, end - pos_));
        atom->font = (std::isalpha(static_cast<unsigned char>(c)) != 0) ? FontRole::Italic : FontRole::Body;
        pos_ = end;
        return atom;
    }

    std::string_view src_;
    std::size_t pos_{0};
    int node_count_{0};
};

constexpr float kFracGap = 3.0f;
constexpr float kFracPadX = 4.0f;
constexpr float kSqrtPadTop = 3.0f;
constexpr float kScriptGapX = 1.5f;

MathBoxMetrics measure_node(MathNode& node, const TextMeasurer& measurer, bool is_script_size) {
    switch (node.kind) {
        case MathNodeKind::Atom: {
            const FontRole role = is_script_size ? FontRole::Monospace : node.font;
            node.font = role;
            const FontMetrics fm = measurer.font_metrics(role);
            const float w = node.text.empty() ? 0.0f : measurer.measure_width(role, node.text);
            const float h = fm.line_height_px;
            node.metrics = MathBoxMetrics{w, h * 0.72f, h * 0.28f};
            return node.metrics;
        }
        case MathNodeKind::Row: {
            float total_w = 0.0f;
            float max_asc = 0.0f;
            float max_desc = 0.0f;
            for (auto& ch : node.children) {
                const auto m = measure_node(*ch, measurer, is_script_size);
                total_w += m.width;
                max_asc = std::max(max_asc, m.ascent);
                max_desc = std::max(max_desc, m.descent);
            }
            if (max_asc == 0.0f && max_desc == 0.0f) {
                const float h = measurer.font_metrics(FontRole::Body).line_height_px;
                max_asc = h * 0.72f;
                max_desc = h * 0.28f;
            }
            node.metrics = MathBoxMetrics{total_w, max_asc, max_desc};
            return node.metrics;
        }
        case MathNodeKind::Frac: {
            const auto nm = measure_node(*node.num, measurer, true);
            const auto dm = measure_node(*node.den, measurer, true);
            const float axis_offset = measurer.font_metrics(FontRole::Body).line_height_px * 0.28f;
            const float w = std::max(nm.width, dm.width) + 2.0f * kFracPadX;
            const float asc = axis_offset + kFracGap + nm.height();
            const float desc = std::max(0.0f, kFracGap + dm.height() - axis_offset);
            node.metrics = MathBoxMetrics{w, asc, desc};
            return node.metrics;
        }
        case MathNodeKind::Sqrt: {
            const auto bm = measure_node(*node.base, measurer, is_script_size);
            const float rad_w = measurer.measure_width(FontRole::Body, "\xE2\x88\x9A") + 2.0f;
            node.metrics = MathBoxMetrics{
                rad_w + bm.width + 4.0f,
                bm.ascent + kSqrtPadTop + 2.0f,
                bm.descent
            };
            return node.metrics;
        }
        case MathNodeKind::Script: {
            const auto bm = measure_node(*node.base, measurer, is_script_size);
            float script_w = 0.0f;
            float asc = bm.ascent;
            float desc = bm.descent;
            if (node.sup) {
                const auto sm = measure_node(*node.sup, measurer, true);
                script_w = std::max(script_w, sm.width);
                asc = std::max(asc, bm.ascent * 0.55f + sm.height());
            }
            if (node.sub) {
                const auto sm = measure_node(*node.sub, measurer, true);
                script_w = std::max(script_w, sm.width);
                desc = std::max(desc, bm.descent + sm.height() * 0.65f);
            }
            node.metrics = MathBoxMetrics{bm.width + kScriptGapX + script_w, asc, desc};
            return node.metrics;
        }
    }
    return {};
}

void emit_node(
    const MathNode& node,
    float x,
    float baseline_y,
    core::LogicalRange logical_range,
    const TextMeasurer& measurer,
    LayoutOutput& out) {

    switch (node.kind) {
        case MathNodeKind::Atom: {
            if (node.text.empty()) return;
            TextRunItem run;
            run.doc_rect = Rect{x, baseline_y - node.metrics.ascent, node.metrics.width, node.metrics.height()};
            run.logical_range = logical_range;
            run.text = node.text;
            run.font_role = node.font;
            run.rgba_color = node.is_operator ? kColMathOp : kColMathText;
            run.is_marker = true; // Sub-glyphs of math share the outer SpanRectMap entry
            out.text_runs.push_back(std::move(run));
            return;
        }
        case MathNodeKind::Row: {
            float cur_x = x;
            for (const auto& ch : node.children) {
                emit_node(*ch, cur_x, baseline_y, logical_range, measurer, out);
                cur_x += ch->metrics.width;
            }
            return;
        }
        case MathNodeKind::Frac: {
            const float axis_y = baseline_y - measurer.font_metrics(FontRole::Body).line_height_px * 0.28f;
            const float bar_w = node.metrics.width;

            // Horizontal fraction bar
            out.decorations.push_back(DecorationItem{
                Rect{x + 2.0f, axis_y - 0.75f, std::max(4.0f, bar_w - 4.0f), 1.5f},
                kColMathBar, 0, 0.0f, false
            });

            // Center numerator above bar
            const float num_x = x + (bar_w - node.num->metrics.width) * 0.5f;
            const float num_baseline = axis_y - kFracGap - node.num->metrics.descent;
            emit_node(*node.num, num_x, num_baseline, logical_range, measurer, out);

            // Center denominator below bar
            const float den_x = x + (bar_w - node.den->metrics.width) * 0.5f;
            const float den_baseline = axis_y + kFracGap + node.den->metrics.ascent;
            emit_node(*node.den, den_x, den_baseline, logical_range, measurer, out);
            return;
        }
        case MathNodeKind::Sqrt: {
            const float rad_w = measurer.measure_width(FontRole::Body, "\xE2\x88\x9A");
            const float top_y = baseline_y - node.metrics.ascent;

            // Radical symbol '√'
            TextRunItem rad;
            rad.doc_rect = Rect{x, top_y, rad_w, node.metrics.height()};
            rad.logical_range = logical_range;
            rad.text = "\xE2\x88\x9A";
            rad.font_role = FontRole::Body;
            rad.rgba_color = kColMathOp;
            rad.is_marker = true;
            out.text_runs.push_back(std::move(rad));

            // Vinculum overbar above inner expression
            out.decorations.push_back(DecorationItem{
                Rect{x + rad_w, top_y + 1.5f, node.base->metrics.width + 4.0f, 1.5f},
                kColMathBar, 0, 0.0f, false
            });

            emit_node(*node.base, x + rad_w + 2.0f, baseline_y, logical_range, measurer, out);
            return;
        }
        case MathNodeKind::Script: {
            emit_node(*node.base, x, baseline_y, logical_range, measurer, out);
            const float sx = x + node.base->metrics.width + kScriptGapX;
            if (node.sup) {
                const float sup_baseline = baseline_y - node.base->metrics.ascent * 0.55f - node.sup->metrics.descent;
                emit_node(*node.sup, sx, sup_baseline, logical_range, measurer, out);
            }
            if (node.sub) {
                const float sub_baseline = baseline_y + node.base->metrics.descent * 0.6f + node.sub->metrics.ascent * 0.45f;
                emit_node(*node.sub, sx, sub_baseline, logical_range, measurer, out);
            }
            return;
        }
    }
}

} // namespace

MathBoxMetrics layout_math_expression(
    std::string_view tex,
    core::LogicalRange logical_range,
    float origin_x,
    float top_y,
    float max_width,
    const TextMeasurer& measurer,
    LayoutOutput& out,
    bool is_block) {

    TexParser parser(tex);
    auto root = parser.parse();
    const MathBoxMetrics m = measure_node(*root, measurer, false);

    const float pad_x = is_block ? 12.0f : 4.0f;
    const float pad_y = is_block ? 8.0f : 2.0f;
    const float box_w = is_block ? std::max(m.width + 2.0f * pad_x, std::min(max_width, m.width + 2.0f * pad_x)) : m.width;
    const float box_h = m.height() + 2.0f * pad_y;
    const float draw_x = is_block && max_width > box_w
        ? origin_x + (max_width - box_w) * 0.5f
        : origin_x;

    if (is_block) {
        out.decorations.push_back(DecorationItem{
            Rect{draw_x, top_y, box_w, box_h},
            kColMathBg, kColMathBorder, 1.0f, false
        });
    }

    const float expr_x = draw_x + pad_x;
    const float baseline_y = top_y + pad_y + m.ascent;
    emit_node(*root, expr_x, baseline_y, logical_range, measurer, out);

    // Register whole math expression in SpanRectMap so selection & Xanadu links work on formulas
    out.span_rects.add_entry(SpanRectMap::Entry{
        logical_range,
        Rect{draw_x, top_y, std::max(8.0f, box_w), std::max(14.0f, box_h)},
        FontRole::Body,
        std::string(tex)
    });

    return MathBoxMetrics{box_w, m.ascent + pad_y, m.descent + pad_y};
}

} // namespace xanadu::layout::detail
