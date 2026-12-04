#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::privacy {

// Compact flat-arena domain suffix matcher (zero heap allocations during is_blocked queries).
// Supports hosts-file lines ("0.0.0.0 host"), plain domain lists, and Adblock domain rules ("||host^").
class TrackerBlocker {
public:
    TrackerBlocker() = default;

    void load_builtin_defaults();
    void load_rules_text(std::string_view rules_text);
    [[nodiscard]] bool load_rules_file(const std::filesystem::path& path);
    void clear() noexcept;

    [[nodiscard]] bool is_enabled() const noexcept { return enabled_; }
    void set_enabled(bool enabled) noexcept { enabled_ = enabled; }

    // Returns true if host matches any blocked domain or is a subdomain of one.
    [[nodiscard]] bool is_blocked(std::string_view host) const noexcept;
    [[nodiscard]] std::size_t rule_count() const noexcept { return slices_.size(); }

private:
    struct DomainSlice {
        std::uint32_t offset{0};
        std::uint32_t length{0};
    };

    void rebuild_index(std::vector<std::string>& raw_domains);
    [[nodiscard]] std::string_view slice_view(DomainSlice s) const noexcept {
        return std::string_view(arena_.data() + s.offset, s.length);
    }

    bool enabled_{true};
    std::string arena_;
    std::vector<DomainSlice> slices_;
};

} // namespace xanadu::privacy
