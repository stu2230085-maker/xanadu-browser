#include <xanadu/mcp/mini_json.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace xanadu::mcp {

namespace {

constexpr int kMaxJsonDepth = 64;

void append_utf8_codepoint(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | ((cp >> 6U) & 0x1FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | ((cp >> 12U) & 0x0FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0x10FFFFU) {
        out.push_back(static_cast<char>(0xF0U | ((cp >> 18U) & 0x07U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

void dump_escaped_string(std::string& out, std::string_view sv) {
    out.push_back('"');
    for (char ch : sv) {
        const auto uc = static_cast<unsigned char>(ch);
        switch (ch) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (uc < 0x20U) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(uc));
                    out += buf;
                } else {
                    out.push_back(ch);
                }
                break;
        }
    }
    out.push_back('"');
}

void dump_value_into(std::string& out, const JsonValue& v) {
    if (v.is_null()) {
        out += "null";
    } else if (v.is_bool()) {
        out += v.as_bool() ? "true" : "false";
    } else if (v.is_number()) {
        const double d = v.as_number();
        if (!std::isfinite(d)) {
            out += "null";
            return;
        }
        const double rounded = std::trunc(d);
        if (d == rounded && d >= -9007199254740992.0 && d <= 9007199254740992.0) {
            out += std::to_string(static_cast<std::int64_t>(rounded));
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.15g", d);
            out += buf;
        }
    } else if (v.is_string()) {
        dump_escaped_string(out, v.as_string());
    } else if (const auto* arr = v.as_array(); arr != nullptr) {
        out.push_back('[');
        for (std::size_t i = 0; i < arr->size(); ++i) {
            if (i > 0) out.push_back(',');
            dump_value_into(out, (*arr)[i]);
        }
        out.push_back(']');
    } else if (const auto* obj = v.as_object(); obj != nullptr) {
        out.push_back('{');
        for (std::size_t i = 0; i < obj->size(); ++i) {
            if (i > 0) out.push_back(',');
            dump_escaped_string(out, (*obj)[i].first);
            out.push_back(':');
            dump_value_into(out, (*obj)[i].second);
        }
        out.push_back('}');
    }
}

class Parser {
public:
    explicit Parser(std::string_view input) : src_(input) {}

    Result<JsonValue, JsonError> parse() {
        skip_ws();
        if (eof()) {
            return make_err(JsonError::EmptyInput);
        }
        auto val = parse_value(0);
        if (val.is_err()) {
            return val;
        }
        skip_ws();
        if (!eof()) {
            return make_err(JsonError::TrailingGarbage);
        }
        return val;
    }

private:
    [[nodiscard]] bool eof() const noexcept { return pos_ >= src_.size(); }
    [[nodiscard]] char peek() const noexcept { return eof() ? '\0' : src_[pos_]; }

    void skip_ws() noexcept {
        while (!eof()) {
            const char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parse_hex4(std::uint32_t& out) noexcept {
        if (pos_ + 4 > src_.size()) return false;
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = src_[pos_ + static_cast<std::size_t>(i)];
            v <<= 4U;
            if (c >= '0' && c <= '9') v |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<std::uint32_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') v |= static_cast<std::uint32_t>(10 + (c - 'A'));
            else return false;
        }
        pos_ += 4;
        out = v;
        return true;
    }

    Result<std::string, JsonError> parse_string() {
        if (peek() != '"') return make_err(JsonError::UnexpectedToken);
        ++pos_;
        std::string out;
        while (!eof()) {
            const char c = src_[pos_++];
            if (c == '"') {
                return out;
            }
            if (static_cast<unsigned char>(c) < 0x20U) {
                return make_err(JsonError::InvalidEscape);
            }
            if (c == '\\') {
                if (eof()) return make_err(JsonError::UnterminatedString);
                const char esc = src_[pos_++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        std::uint32_t cp = 0;
                        if (!parse_hex4(cp)) return make_err(JsonError::InvalidEscape);
                        if (cp >= 0xD800U && cp <= 0xDBFFU) {
                            if (pos_ + 2 <= src_.size() && src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                                pos_ += 2;
                                std::uint32_t low = 0;
                                if (!parse_hex4(low) || low < 0xDC00U || low > 0xDFFFU) {
                                    return make_err(JsonError::InvalidEscape);
                                }
                                cp = 0x10000U + (((cp - 0xD800U) << 10U) | (low - 0xDC00U));
                            } else {
                                return make_err(JsonError::InvalidEscape);
                            }
                        }
                        append_utf8_codepoint(out, cp);
                        break;
                    }
                    default:
                        return make_err(JsonError::InvalidEscape);
                }
            } else {
                out.push_back(c);
            }
        }
        return make_err(JsonError::UnterminatedString);
    }

    Result<JsonValue, JsonError> parse_number() {
        const std::size_t start = pos_;
        if (peek() == '-') ++pos_;
        if (eof()) return make_err(JsonError::InvalidNumber);
        if (peek() == '0') {
            ++pos_;
        } else if (peek() >= '1' && peek() <= '9') {
            while (!eof() && peek() >= '0' && peek() <= '9') ++pos_;
        } else {
            return make_err(JsonError::InvalidNumber);
        }
        if (!eof() && peek() == '.') {
            ++pos_;
            if (eof() || peek() < '0' || peek() > '9') return make_err(JsonError::InvalidNumber);
            while (!eof() && peek() >= '0' && peek() <= '9') ++pos_;
        }
        if (!eof() && (peek() == 'e' || peek() == 'E')) {
            ++pos_;
            if (!eof() && (peek() == '+' || peek() == '-')) ++pos_;
            if (eof() || peek() < '0' || peek() > '9') return make_err(JsonError::InvalidNumber);
            while (!eof() && peek() >= '0' && peek() <= '9') ++pos_;
        }
        const std::string token(src_.substr(start, pos_ - start));
        char* endptr = nullptr;
        const double val = std::strtod(token.c_str(), &endptr);
        if (endptr == nullptr || *endptr != '\0' || !std::isfinite(val)) {
            return make_err(JsonError::InvalidNumber);
        }
        return JsonValue(val);
    }

    Result<JsonValue, JsonError> parse_value(int depth) {
        if (depth > kMaxJsonDepth) {
            return make_err(JsonError::MaxDepthExceeded);
        }
        skip_ws();
        if (eof()) return make_err(JsonError::UnexpectedToken);

        const char c = peek();
        if (c == '"') {
            auto s = parse_string();
            if (s.is_err()) return make_err(s.error());
            return JsonValue(std::move(s.value()));
        }
        if (c == '{') {
            ++pos_;
            skip_ws();
            JsonObject obj;
            if (peek() == '}') {
                ++pos_;
                return JsonValue(std::move(obj));
            }
            while (true) {
                skip_ws();
                auto key = parse_string();
                if (key.is_err()) return make_err(key.error());
                skip_ws();
                if (peek() != ':') return make_err(JsonError::UnexpectedToken);
                ++pos_;
                auto val = parse_value(depth + 1);
                if (val.is_err()) return val;
                obj.emplace_back(std::move(key.value()), std::move(val.value()));
                skip_ws();
                if (peek() == ',') {
                    ++pos_;
                    continue;
                }
                if (peek() == '}') {
                    ++pos_;
                    return JsonValue(std::move(obj));
                }
                return make_err(JsonError::UnexpectedToken);
            }
        }
        if (c == '[') {
            ++pos_;
            skip_ws();
            JsonArray arr;
            if (peek() == ']') {
                ++pos_;
                return JsonValue(std::move(arr));
            }
            while (true) {
                auto val = parse_value(depth + 1);
                if (val.is_err()) return val;
                arr.push_back(std::move(val.value()));
                skip_ws();
                if (peek() == ',') {
                    ++pos_;
                    continue;
                }
                if (peek() == ']') {
                    ++pos_;
                    return JsonValue(std::move(arr));
                }
                return make_err(JsonError::UnexpectedToken);
            }
        }
        if (src_.substr(pos_).starts_with("true")) {
            pos_ += 4;
            return JsonValue(true);
        }
        if (src_.substr(pos_).starts_with("false")) {
            pos_ += 5;
            return JsonValue(false);
        }
        if (src_.substr(pos_).starts_with("null")) {
            pos_ += 4;
            return JsonValue(nullptr);
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parse_number();
        }
        return make_err(JsonError::UnexpectedToken);
    }

    std::string_view src_;
    std::size_t pos_{0};
};

} // namespace

const JsonValue* JsonValue::find(std::string_view key) const noexcept {
    const auto* obj = as_object();
    if (obj == nullptr) return nullptr;
    for (const auto& [k, v] : *obj) {
        if (k == key) return &v;
    }
    return nullptr;
}

std::string JsonValue::dump() const {
    std::string out;
    out.reserve(64);
    dump_value_into(out, *this);
    return out;
}

Result<JsonValue, JsonError> parse_json(std::string_view input) {
    Parser p(input);
    return p.parse();
}

} // namespace xanadu::mcp
