#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace xanadu::foundation {

// Lightweight key=value configuration store (no JSON/YAML external dependency required).
class ConfigStore {
public:
    void set(std::string key, std::string value);
    void set_bool(std::string key, bool value);
    void set_int(std::string key, std::int64_t value);

    [[nodiscard]] std::optional<std::string_view> get(std::string_view key) const noexcept;
    [[nodiscard]] std::string get_string(std::string_view key, std::string_view fallback = {}) const;
    [[nodiscard]] bool get_bool(std::string_view key, bool fallback = false) const noexcept;
    [[nodiscard]] std::int64_t get_int(std::string_view key, std::int64_t fallback = 0) const noexcept;

    [[nodiscard]] bool load_from_file(const std::filesystem::path& path);
    [[nodiscard]] bool save_to_file(const std::filesystem::path& path) const;

    void parse_text(std::string_view text);
    [[nodiscard]] std::string serialize_text() const;

private:
    std::map<std::string, std::string, std::less<>> entries_;
};

} // namespace xanadu::foundation
