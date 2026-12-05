#pragma once

#include <xanadu/foundation/result.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace xanadu::mcp {

struct JsonValue;

using JsonArray = std::vector<JsonValue>;
using JsonObject = std::vector<std::pair<std::string, JsonValue>>;

enum class JsonError : std::uint8_t {
    EmptyInput,
    UnexpectedToken,
    UnterminatedString,
    InvalidEscape,
    InvalidNumber,
    MaxDepthExceeded,
    TrailingGarbage
};

// Zero-dependency RFC 8259 JSON DOM value with deterministic serialization order.
struct JsonValue {
    using Storage = std::variant<std::monostate, bool, double, std::string, JsonArray, JsonObject>;
    Storage data{std::monostate{}};

    JsonValue() = default;
    JsonValue(std::nullptr_t) : data(std::monostate{}) {}
    JsonValue(bool b) : data(b) {}
    JsonValue(int n) : data(static_cast<double>(n)) {}
    JsonValue(std::int64_t n) : data(static_cast<double>(n)) {}
    JsonValue(std::uint32_t n) : data(static_cast<double>(n)) {}
    JsonValue(std::size_t n) : data(static_cast<double>(n)) {}
    JsonValue(double d) : data(d) {}
    JsonValue(const char* s) : data(std::string(s ? s : "")) {}
    JsonValue(std::string s) : data(std::move(s)) {}
    JsonValue(std::string_view sv) : data(std::string(sv)) {}
    JsonValue(JsonArray arr) : data(std::move(arr)) {}
    JsonValue(JsonObject obj) : data(std::move(obj)) {}

    [[nodiscard]] bool is_null() const noexcept { return std::holds_alternative<std::monostate>(data); }
    [[nodiscard]] bool is_bool() const noexcept { return std::holds_alternative<bool>(data); }
    [[nodiscard]] bool is_number() const noexcept { return std::holds_alternative<double>(data); }
    [[nodiscard]] bool is_string() const noexcept { return std::holds_alternative<std::string>(data); }
    [[nodiscard]] bool is_array() const noexcept { return std::holds_alternative<JsonArray>(data); }
    [[nodiscard]] bool is_object() const noexcept { return std::holds_alternative<JsonObject>(data); }

    [[nodiscard]] bool as_bool(bool fallback = false) const noexcept {
        return is_bool() ? std::get<bool>(data) : fallback;
    }
    [[nodiscard]] double as_number(double fallback = 0.0) const noexcept {
        return is_number() ? std::get<double>(data) : fallback;
    }
    [[nodiscard]] std::int64_t as_int64(std::int64_t fallback = 0) const noexcept {
        return is_number() ? static_cast<std::int64_t>(std::get<double>(data)) : fallback;
    }
    [[nodiscard]] std::string_view as_string(std::string_view fallback = {}) const noexcept {
        return is_string() ? std::string_view(std::get<std::string>(data)) : fallback;
    }
    [[nodiscard]] const JsonArray* as_array() const noexcept {
        return std::get_if<JsonArray>(&data);
    }
    [[nodiscard]] const JsonObject* as_object() const noexcept {
        return std::get_if<JsonObject>(&data);
    }

    [[nodiscard]] const JsonValue* find(std::string_view key) const noexcept;
    [[nodiscard]] std::string dump() const;

    static JsonValue make_object(JsonObject entries = {}) { return JsonValue(std::move(entries)); }
    static JsonValue make_array(JsonArray items = {}) { return JsonValue(std::move(items)); }
};

[[nodiscard]] Result<JsonValue, JsonError> parse_json(std::string_view input);

} // namespace xanadu::mcp
