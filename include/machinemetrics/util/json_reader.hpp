#pragma once

#include <cctype>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace mm::util {

struct JsonValue {
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;

    Storage data = nullptr;

    [[nodiscard]] bool is_null() const noexcept { return std::holds_alternative<std::nullptr_t>(data); }
    [[nodiscard]] bool is_bool() const noexcept { return std::holds_alternative<bool>(data); }
    [[nodiscard]] bool is_number() const noexcept { return std::holds_alternative<double>(data); }
    [[nodiscard]] bool is_string() const noexcept { return std::holds_alternative<std::string>(data); }
    [[nodiscard]] bool is_array() const noexcept { return std::holds_alternative<Array>(data); }
    [[nodiscard]] bool is_object() const noexcept { return std::holds_alternative<Object>(data); }

    [[nodiscard]] bool as_bool(bool fallback = false) const noexcept {
        return is_bool() ? std::get<bool>(data) : fallback;
    }
    [[nodiscard]] double as_number(double fallback = 0.0) const noexcept {
        return is_number() ? std::get<double>(data) : fallback;
    }
    [[nodiscard]] int64_t as_int(int64_t fallback = 0) const noexcept {
        return is_number() ? static_cast<int64_t>(std::get<double>(data)) : fallback;
    }
    [[nodiscard]] const std::string& as_string() const {
        static const std::string kEmpty;
        return is_string() ? std::get<std::string>(data) : kEmpty;
    }
    [[nodiscard]] std::string as_string_or(const std::string& fallback) const {
        return is_string() ? std::get<std::string>(data) : fallback;
    }
    [[nodiscard]] const Array& as_array() const {
        static const Array kEmpty;
        return is_array() ? std::get<Array>(data) : kEmpty;
    }
    [[nodiscard]] const Object& as_object() const {
        static const Object kEmpty;
        return is_object() ? std::get<Object>(data) : kEmpty;
    }

    [[nodiscard]] const JsonValue* find(const std::string& key) const {
        if (!is_object()) return nullptr;
        const auto& obj = std::get<Object>(data);
        auto it = obj.find(key);
        return it != obj.end() ? &it->second : nullptr;
    }

    [[nodiscard]] std::string get_string(const std::string& key, const std::string& fallback = {}) const {
        const auto* v = find(key);
        return (v && v->is_string()) ? v->as_string() : fallback;
    }

    [[nodiscard]] double get_number(const std::string& key, double fallback = 0.0) const {
        const auto* v = find(key);
        return (v && v->is_number()) ? v->as_number() : fallback;
    }

    [[nodiscard]] int64_t get_int(const std::string& key, int64_t fallback = 0) const {
        const auto* v = find(key);
        return (v && v->is_number()) ? v->as_int() : fallback;
    }

    [[nodiscard]] bool get_bool(const std::string& key, bool fallback = false) const {
        const auto* v = find(key);
        return (v && v->is_bool()) ? v->as_bool() : fallback;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view input) : src_(input) {}

    std::optional<JsonValue> parse() {
        skip_ws();
        auto val = parse_value();
        if (!val) return std::nullopt;
        skip_ws();
        if (pos_ != src_.size()) return std::nullopt;
        return val;
    }

private:
    void skip_ws() {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\n' || src_[pos_] == '\r')) {
            ++pos_;
        }
    }

    std::optional<JsonValue> parse_value() {
        skip_ws();
        if (pos_ >= src_.size()) return std::nullopt;
        const char c = src_[pos_];
        if (c == '{') return parse_object();
        if (c == '[') return parse_array();
        if (c == '"') {
            auto s = parse_string();
            if (!s) return std::nullopt;
            return JsonValue{std::move(*s)};
        }
        if (c == 't') return parse_literal("true", JsonValue{true});
        if (c == 'f') return parse_literal("false", JsonValue{false});
        if (c == 'n') return parse_literal("null", JsonValue{nullptr});
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
        return std::nullopt;
    }

    std::optional<JsonValue> parse_literal(std::string_view lit, JsonValue val) {
        if (src_.substr(pos_, lit.size()) != lit) return std::nullopt;
        pos_ += lit.size();
        return val;
    }

    std::optional<std::string> parse_string() {
        if (pos_ >= src_.size() || src_[pos_] != '"') return std::nullopt;
        ++pos_;
        std::string out;
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') return out;
            if (c == '\\') {
                if (pos_ >= src_.size()) return std::nullopt;
                char esc = src_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > src_.size()) return std::nullopt;
                        const std::string hex(src_.substr(pos_, 4));
                        pos_ += 4;
                        unsigned long cp = std::strtoul(hex.c_str(), nullptr, 16);
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default:
                        return std::nullopt;
                }
            } else {
                out.push_back(c);
            }
        }
        return std::nullopt;
    }

    std::optional<JsonValue> parse_number() {
        const std::size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
            return std::nullopt;
        }
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                return std::nullopt;
            }
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                return std::nullopt;
            }
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        const std::string num_str(src_.substr(start, pos_ - start));
        char* endp = nullptr;
        const double val = std::strtod(num_str.c_str(), &endp);
        if (endp == num_str.c_str()) return std::nullopt;
        return JsonValue{val};
    }

    std::optional<JsonValue> parse_array() {
        ++pos_;  // '['
        JsonValue::Array arr;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return JsonValue{std::move(arr)};
        }
        while (pos_ < src_.size()) {
            auto elem = parse_value();
            if (!elem) return std::nullopt;
            arr.push_back(std::move(*elem));
            skip_ws();
            if (pos_ >= src_.size()) return std::nullopt;
            if (src_[pos_] == ']') {
                ++pos_;
                return JsonValue{std::move(arr)};
            }
            if (src_[pos_] != ',') return std::nullopt;
            ++pos_;
        }
        return std::nullopt;
    }

    std::optional<JsonValue> parse_object() {
        ++pos_;  // '{'
        JsonValue::Object obj;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return JsonValue{std::move(obj)};
        }
        while (pos_ < src_.size()) {
            skip_ws();
            auto key = parse_string();
            if (!key) return std::nullopt;
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') return std::nullopt;
            ++pos_;
            auto val = parse_value();
            if (!val) return std::nullopt;
            obj.emplace(std::move(*key), std::move(*val));
            skip_ws();
            if (pos_ >= src_.size()) return std::nullopt;
            if (src_[pos_] == '}') {
                ++pos_;
                return JsonValue{std::move(obj)};
            }
            if (src_[pos_] != ',') return std::nullopt;
            ++pos_;
        }
        return std::nullopt;
    }

    std::string_view src_;
    std::size_t pos_ = 0;
};

inline std::optional<JsonValue> parse_json(std::string_view input) {
    return JsonParser(input).parse();
}

}  // namespace mm::util
