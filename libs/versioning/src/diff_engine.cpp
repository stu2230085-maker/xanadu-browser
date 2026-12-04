#include <xanadu/versioning/diff_engine.hpp>

#include <xanadu/foundation/utf8.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <deque>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace xanadu::versioning {

namespace {

struct Paragraph {
    core::LogicalRange range;
    std::string text;
    std::uint64_t hash{0};
};

std::uint64_t fnv1a_64(std::string_view sv) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    for (char c : sv) {
        h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
        h *= 1099511628211ULL;
    }
    return h;
}

bool is_ascii_ws(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::vector<Paragraph> split_paragraphs(const std::string& full_text) {
    std::vector<Paragraph> out;
    std::size_t pos = 0;
    while (pos < full_text.size()) {
        std::size_t nl = full_text.find('\n', pos);
        const std::size_t line_end = (nl == std::string::npos) ? full_text.size() : nl;

        std::size_t s = pos;
        std::size_t e = line_end;
        while (s < e && is_ascii_ws(full_text[s])) ++s;
        while (e > s && is_ascii_ws(full_text[e - 1])) --e;

        if (e > s) {
            Paragraph p;
            p.range = core::LogicalRange{
                static_cast<std::uint32_t>(s),
                static_cast<std::uint32_t>(e)
            };
            p.text.assign(full_text.data() + s, e - s);
            p.hash = fnv1a_64(p.text);
            out.push_back(std::move(p));
        }

        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return out;
}

// Build sorted unique UTF-8 codepoint trigram hashes (falls back to unigrams for < 3 codepoints).
std::vector<std::uint64_t> build_trigrams(std::string_view utf8) {
    std::vector<std::uint32_t> cps;
    cps.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto cp = core::utf8::decode_next(utf8, i);
        if (cp <= 0x20U) continue; // Ignore whitespace for structural similarity
        cps.push_back(cp);
    }

    std::vector<std::uint64_t> grams;
    if (cps.empty()) {
        return grams;
    }
    if (cps.size() < 3) {
        grams.reserve(cps.size());
        for (std::uint32_t cp : cps) {
            grams.push_back(static_cast<std::uint64_t>(cp));
        }
    } else {
        grams.reserve(cps.size() - 2);
        for (std::size_t k = 0; k + 2 < cps.size(); ++k) {
            const std::uint64_t g =
                (static_cast<std::uint64_t>(cps[k]) << 42) ^
                (static_cast<std::uint64_t>(cps[k + 1]) << 21) ^
                static_cast<std::uint64_t>(cps[k + 2]);
            grams.push_back(g);
        }
    }
    std::sort(grams.begin(), grams.end());
    grams.erase(std::unique(grams.begin(), grams.end()), grams.end());
    return grams;
}

float jaccard_similarity(const std::vector<std::uint64_t>& a, const std::vector<std::uint64_t>& b) noexcept {
    if (a.empty() && b.empty()) return 1.0f;
    if (a.empty() || b.empty()) return 0.0f;

    std::size_t i = 0;
    std::size_t j = 0;
    std::size_t inter = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) {
            ++inter;
            ++i;
            ++j;
        } else if (a[i] < b[j]) {
            ++i;
        } else {
            ++j;
        }
    }
    const std::size_t uni = a.size() + b.size() - inter;
    return uni == 0 ? 0.0f : static_cast<float>(inter) / static_cast<float>(uni);
}

// Returns a boolean mask marking elements belonging to a Longest Increasing Subsequence of seq.
std::vector<bool> compute_lis_mask(const std::vector<std::size_t>& seq) {
    const std::size_t n = seq.size();
    std::vector<bool> in_lis(n, false);
    if (n == 0) return in_lis;

    std::vector<std::size_t> tails;       // indices into seq
    std::vector<std::size_t> prev(n, std::numeric_limits<std::size_t>::max());

    for (std::size_t i = 0; i < n; ++i) {
        auto it = std::lower_bound(tails.begin(), tails.end(), seq[i],
                                   [&](std::size_t idx, std::size_t val) {
                                       return seq[idx] < val;
                                   });
        const auto pos = static_cast<std::size_t>(it - tails.begin());
        if (pos > 0) {
            prev[i] = tails[pos - 1];
        }
        if (it == tails.end()) {
            tails.push_back(i);
        } else {
            *it = i;
        }
    }

    std::size_t cur = tails.back();
    while (cur != std::numeric_limits<std::size_t>::max()) {
        in_lis[cur] = true;
        cur = prev[cur];
    }
    return in_lis;
}

} // namespace

DocumentDiffResult compute_document_diff(
    const core::XanaduDocument& old_doc,
    const core::XanaduDocument& new_doc,
    float modify_threshold) {

    DocumentDiffResult res;
    res.old_doc_id = old_doc.id();
    res.new_doc_id = new_doc.id();

    const std::string old_text = old_doc.text_all();
    const std::string new_text = new_doc.text_all();
    const auto old_paras = split_paragraphs(old_text);
    const auto new_paras = split_paragraphs(new_text);

    std::vector<bool> old_matched(old_paras.size(), false);
    std::vector<bool> new_matched(new_paras.size(), false);

    // Stage 1: Exact hash + text matching
    std::unordered_map<std::uint64_t, std::deque<std::size_t>> new_by_hash;
    for (std::size_t j = 0; j < new_paras.size(); ++j) {
        new_by_hash[new_paras[j].hash].push_back(j);
    }

    struct MatchedPair {
        std::size_t old_idx{0};
        std::size_t new_idx{0};
        bool exact{true};
        float similarity{1.0f};
    };
    std::vector<MatchedPair> matched_pairs;

    for (std::size_t i = 0; i < old_paras.size(); ++i) {
        auto it = new_by_hash.find(old_paras[i].hash);
        if (it == new_by_hash.end()) continue;
        auto& q = it->second;
        for (auto qit = q.begin(); qit != q.end(); ++qit) {
            if (new_paras[*qit].text == old_paras[i].text) {
                const std::size_t j = *qit;
                q.erase(qit);
                old_matched[i] = true;
                new_matched[j] = true;
                matched_pairs.push_back(MatchedPair{i, j, true, 1.0f});
                break;
            }
        }
    }

    // Stage 2: Fuzzy Modify detection via UTF-8 codepoint trigram Jaccard similarity
    std::vector<std::size_t> rem_old;
    std::vector<std::size_t> rem_new;
    for (std::size_t i = 0; i < old_paras.size(); ++i) {
        if (!old_matched[i]) rem_old.push_back(i);
    }
    for (std::size_t j = 0; j < new_paras.size(); ++j) {
        if (!new_matched[j]) rem_new.push_back(j);
    }

    if (!rem_old.empty() && !rem_new.empty()) {
        std::vector<std::vector<std::uint64_t>> old_grams;
        old_grams.reserve(rem_old.size());
        for (std::size_t oi : rem_old) {
            old_grams.push_back(build_trigrams(old_paras[oi].text));
        }

        std::vector<std::vector<std::uint64_t>> new_grams;
        new_grams.reserve(rem_new.size());
        for (std::size_t nj : rem_new) {
            new_grams.push_back(build_trigrams(new_paras[nj].text));
        }

        struct Candidate {
            std::size_t old_idx{0};
            std::size_t new_idx{0};
            float sim{0.0f};
        };
        std::vector<Candidate> cands;
        for (std::size_t a = 0; a < rem_old.size(); ++a) {
            for (std::size_t b = 0; b < rem_new.size(); ++b) {
                const float sim = jaccard_similarity(old_grams[a], new_grams[b]);
                if (sim >= modify_threshold) {
                    cands.push_back(Candidate{rem_old[a], rem_new[b], sim});
                }
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Candidate& lhs, const Candidate& rhs) {
            if (lhs.sim != rhs.sim) return lhs.sim > rhs.sim;
            if (lhs.old_idx != rhs.old_idx) return lhs.old_idx < rhs.old_idx;
            return lhs.new_idx < rhs.new_idx;
        });

        for (const auto& c : cands) {
            if (old_matched[c.old_idx] || new_matched[c.new_idx]) continue;
            old_matched[c.old_idx] = true;
            new_matched[c.new_idx] = true;
            matched_pairs.push_back(MatchedPair{c.old_idx, c.new_idx, false, c.sim});
        }
    }

    // LIS on ALL matched anchors (sorted by old_idx) accurately detects paragraphs moved past
    // either Unchanged or Modified neighbors!
    std::sort(matched_pairs.begin(), matched_pairs.end(), [](const MatchedPair& a, const MatchedPair& b) {
        return a.old_idx < b.old_idx;
    });
    std::vector<std::size_t> new_seq;
    new_seq.reserve(matched_pairs.size());
    for (const auto& mp : matched_pairs) {
        new_seq.push_back(mp.new_idx);
    }
    const auto lis_mask = compute_lis_mask(new_seq);

    for (std::size_t k = 0; k < matched_pairs.size(); ++k) {
        const auto& mp = matched_pairs[k];
        DiffRibbonLink link;
        if (!mp.exact) {
            link.kind = DiffKind::Modified;
            ++res.modified_count;
        } else if (lis_mask[k]) {
            link.kind = DiffKind::Unchanged;
            ++res.unchanged_count;
        } else {
            link.kind = DiffKind::Moved;
            ++res.moved_count;
        }
        link.old_span = core::SpanRef{
            old_doc.id(), old_paras[mp.old_idx].range.start_byte, old_paras[mp.old_idx].range.length()};
        link.new_span = core::SpanRef{
            new_doc.id(), new_paras[mp.new_idx].range.start_byte, new_paras[mp.new_idx].range.length()};
        link.similarity = mp.similarity;
        res.links.push_back(std::move(link));
    }

    // Stage 3: Remaining unmatched paragraphs -> Deleted / Inserted
    for (std::size_t i = 0; i < old_paras.size(); ++i) {
        if (old_matched[i]) continue;
        DiffRibbonLink link;
        link.kind = DiffKind::Deleted;
        link.old_span = core::SpanRef{
            old_doc.id(), old_paras[i].range.start_byte, old_paras[i].range.length()};
        link.similarity = 0.0f;
        ++res.deleted_count;
        res.links.push_back(std::move(link));
    }
    for (std::size_t j = 0; j < new_paras.size(); ++j) {
        if (new_matched[j]) continue;
        DiffRibbonLink link;
        link.kind = DiffKind::Inserted;
        link.new_span = core::SpanRef{
            new_doc.id(), new_paras[j].range.start_byte, new_paras[j].range.length()};
        link.similarity = 0.0f;
        ++res.inserted_count;
        res.links.push_back(std::move(link));
    }

    std::sort(res.links.begin(), res.links.end(), [](const DiffRibbonLink& a, const DiffRibbonLink& b) {
        const std::uint32_t ao = a.old_span.has_value() ? a.old_span->byte_offset : std::numeric_limits<std::uint32_t>::max();
        const std::uint32_t bo = b.old_span.has_value() ? b.old_span->byte_offset : std::numeric_limits<std::uint32_t>::max();
        if (ao != bo) return ao < bo;
        const std::uint32_t an = a.new_span.has_value() ? a.new_span->byte_offset : std::numeric_limits<std::uint32_t>::max();
        const std::uint32_t bn = b.new_span.has_value() ? b.new_span->byte_offset : std::numeric_limits<std::uint32_t>::max();
        return an < bn;
    });

    return res;
}

} // namespace xanadu::versioning
