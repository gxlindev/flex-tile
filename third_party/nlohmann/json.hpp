#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <initializer_list>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace nlohmann {

class json {
public:
    enum class value_t {
        null,
        object,
        array,
        string,
        boolean,
        number_integer,
        number_float
    };

    using object_t = std::map<std::string, json>;
    using array_t = std::vector<json>;
    using string_t = std::string;
    using boolean_t = bool;
    using number_integer_t = int64_t;
    using number_float_t = double;

    class parse_error : public std::runtime_error {
    public:
        explicit parse_error(const std::string& msg) : std::runtime_error(msg) {}
    };

    class type_error : public std::runtime_error {
    public:
        explicit type_error(const std::string& msg) : std::runtime_error(msg) {}
    };

    json() : type_(value_t::null) {}
    json(std::nullptr_t) : type_(value_t::null) {}
    json(bool v) : type_(value_t::boolean), boolVal_(v) {}
    json(int v) : type_(value_t::number_integer), intVal_(v) {}
    json(int64_t v) : type_(value_t::number_integer), intVal_(v) {}
    json(uint32_t v) : type_(value_t::number_integer), intVal_(static_cast<int64_t>(v)) {}
    json(double v) : type_(value_t::number_float), floatVal_(v) {}
    json(float v) : type_(value_t::number_float), floatVal_(static_cast<double>(v)) {}
    json(const char* s) : type_(value_t::string), strVal_(s ? s : "") {}
    json(std::string s) : type_(value_t::string), strVal_(std::move(s)) {}
    json(object_t obj) : type_(value_t::object), objVal_(std::move(obj)) {}
    json(array_t arr) : type_(value_t::array), arrVal_(std::move(arr)) {}

    static json object() { return json(object_t{}); }
    static json array() { return json(array_t{}); }

    value_t type() const noexcept { return type_; }
    bool is_null() const noexcept { return type_ == value_t::null; }
    bool is_boolean() const noexcept { return type_ == value_t::boolean; }
    bool is_number_integer() const noexcept { return type_ == value_t::number_integer; }
    bool is_number_float() const noexcept { return type_ == value_t::number_float; }
    bool is_number() const noexcept { return is_number_integer() || is_number_float(); }
    bool is_string() const noexcept { return type_ == value_t::string; }
    bool is_array() const noexcept { return type_ == value_t::array; }
    bool is_object() const noexcept { return type_ == value_t::object; }

    size_t size() const noexcept {
        if (type_ == value_t::object) return objVal_.size();
        if (type_ == value_t::array) return arrVal_.size();
        if (type_ == value_t::null) return 0;
        return 1;
    }

    bool empty() const noexcept { return size() == 0; }

    bool contains(const std::string& key) const {
        return type_ == value_t::object && objVal_.find(key) != objVal_.end();
    }

    json& operator[](const std::string& key) {
        if (type_ == value_t::null) {
            type_ = value_t::object;
        }
        if (type_ != value_t::object) {
            throw type_error("json value is not an object");
        }
        return objVal_[key];
    }

    const json& operator[](const std::string& key) const {
        if (type_ != value_t::object) {
            throw type_error("json value is not an object");
        }
        auto it = objVal_.find(key);
        if (it == objVal_.end()) {
            static const json nullJson;
            return nullJson;
        }
        return it->second;
    }

    json& operator[](size_t idx) {
        if (type_ != value_t::array || idx >= arrVal_.size()) {
            throw type_error("json array index out of range");
        }
        return arrVal_[idx];
    }

    const json& operator[](size_t idx) const {
        if (type_ != value_t::array || idx >= arrVal_.size()) {
            throw type_error("json array index out of range");
        }
        return arrVal_[idx];
    }

    void push_back(const json& val) {
        if (type_ == value_t::null) {
            type_ = value_t::array;
        }
        if (type_ != value_t::array) {
            throw type_error("json value is not an array");
        }
        arrVal_.push_back(val);
    }

    void push_back(json&& val) {
        if (type_ == value_t::null) {
            type_ = value_t::array;
        }
        if (type_ != value_t::array) {
            throw type_error("json value is not an array");
        }
        arrVal_.push_back(std::move(val));
    }

    const array_t& items_array() const {
        if (type_ != value_t::array) throw type_error("not an array");
        return arrVal_;
    }

    array_t& items_array() {
        if (type_ != value_t::array) throw type_error("not an array");
        return arrVal_;
    }

    const object_t& items_object() const {
        if (type_ != value_t::object) throw type_error("not an object");
        return objVal_;
    }

    template <typename T>
    T get() const {
        if constexpr (std::is_same_v<T, bool>) {
            if (type_ != value_t::boolean) throw type_error("not a boolean");
            return boolVal_;
        } else if constexpr (std::is_same_v<T, std::string>) {
            if (type_ != value_t::string) throw type_error("not a string");
            return strVal_;
        } else if constexpr (std::is_integral_v<T>) {
            if (type_ == value_t::number_integer) return static_cast<T>(intVal_);
            if (type_ == value_t::number_float) return static_cast<T>(floatVal_);
            throw type_error("not a number");
        } else if constexpr (std::is_floating_point_v<T>) {
            if (type_ == value_t::number_float) return static_cast<T>(floatVal_);
            if (type_ == value_t::number_integer) return static_cast<T>(intVal_);
            throw type_error("not a number");
        } else {
            static_assert(!sizeof(T), "Unsupported json::get<T>() type");
        }
    }

    template <typename T>
    T value(const std::string& key, const T& defaultVal) const {
        if (type_ != value_t::object) return defaultVal;
        auto it = objVal_.find(key);
        if (it == objVal_.end() || it->second.is_null()) return defaultVal;
        try {
            return it->second.get<T>();
        } catch (...) {
            return defaultVal;
        }
    }

    std::string value(const std::string& key, const char* defaultVal) const {
        return value<std::string>(key, std::string(defaultVal ? defaultVal : ""));
    }

    std::string dump(int indent = -1) const {
        std::string out;
        dumpImpl(out, indent, 0);
        return out;
    }

    static json parse(const std::string& input) {
        size_t pos = 0;
        // Skip UTF-8 BOM if present
        if (input.size() >= 3 &&
            static_cast<unsigned char>(input[0]) == 0xEF &&
            static_cast<unsigned char>(input[1]) == 0xBB &&
            static_cast<unsigned char>(input[2]) == 0xBF) {
            pos = 3;
        }
        skipWs(input, pos);
        json res = parseValue(input, pos, 0);
        skipWs(input, pos);
        if (pos != input.size()) {
            throw parse_error("Unexpected trailing characters in JSON");
        }
        return res;
    }

private:
    value_t type_ = value_t::null;
    bool boolVal_ = false;
    int64_t intVal_ = 0;
    double floatVal_ = 0.0;
    std::string strVal_;
    object_t objVal_;
    array_t arrVal_;

    static void skipWs(const std::string& s, size_t& pos) {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
            ++pos;
        }
    }

    static json parseValue(const std::string& s, size_t& pos, int depth) {
        if (depth > 128) throw parse_error("JSON nesting too deep");
        skipWs(s, pos);
        if (pos >= s.size()) throw parse_error("Unexpected end of JSON");

        char c = s[pos];
        if (c == '{') return parseObject(s, pos, depth + 1);
        if (c == '[') return parseArray(s, pos, depth + 1);
        if (c == '"') return json(parseString(s, pos));
        if (c == 't') {
            if (s.compare(pos, 4, "true") == 0) { pos += 4; return json(true); }
            throw parse_error("Invalid literal");
        }
        if (c == 'f') {
            if (s.compare(pos, 5, "false") == 0) { pos += 5; return json(false); }
            throw parse_error("Invalid literal");
        }
        if (c == 'n') {
            if (s.compare(pos, 4, "null") == 0) { pos += 4; return json(nullptr); }
            throw parse_error("Invalid literal");
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parseNumber(s, pos);
        }
        throw parse_error("Unexpected character in JSON");
    }

    static json parseObject(const std::string& s, size_t& pos, int depth) {
        ++pos; // '{'
        object_t obj;
        skipWs(s, pos);
        if (pos < s.size() && s[pos] == '}') {
            ++pos;
            return json(std::move(obj));
        }
        while (true) {
            skipWs(s, pos);
            if (pos >= s.size() || s[pos] != '"') throw parse_error("Expected string key in object");
            std::string key = parseString(s, pos);
            skipWs(s, pos);
            if (pos >= s.size() || s[pos] != ':') throw parse_error("Expected ':' in object");
            ++pos;
            obj[std::move(key)] = parseValue(s, pos, depth);
            skipWs(s, pos);
            if (pos >= s.size()) throw parse_error("Unterminated object");
            if (s[pos] == '}') { ++pos; break; }
            if (s[pos] != ',') throw parse_error("Expected ',' or '}' in object");
            ++pos;
        }
        return json(std::move(obj));
    }

    static json parseArray(const std::string& s, size_t& pos, int depth) {
        ++pos; // '['
        array_t arr;
        skipWs(s, pos);
        if (pos < s.size() && s[pos] == ']') {
            ++pos;
            return json(std::move(arr));
        }
        while (true) {
            arr.push_back(parseValue(s, pos, depth));
            skipWs(s, pos);
            if (pos >= s.size()) throw parse_error("Unterminated array");
            if (s[pos] == ']') { ++pos; break; }
            if (s[pos] != ',') throw parse_error("Expected ',' or ']' in array");
            ++pos;
        }
        return json(std::move(arr));
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    static uint32_t parseHex4(const std::string& s, size_t& pos) {
        if (pos + 4 > s.size()) throw parse_error("Incomplete unicode escape");
        uint32_t val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s[pos++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= (c - '0');
            else if (c >= 'a' && c <= 'f') val |= (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') val |= (c - 'A' + 10);
            else throw parse_error("Invalid hex in unicode escape");
        }
        return val;
    }

    static std::string parseString(const std::string& s, size_t& pos) {
        ++pos; // '"'
        std::string out;
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20) throw parse_error("Unescaped control char in string");
            if (c == '\\') {
                if (pos >= s.size()) throw parse_error("Unterminated escape");
                char e = s[pos++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = parseHex4(s, pos);
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (pos + 2 <= s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
                                pos += 2;
                                uint32_t low = parseHex4(s, pos);
                                if (low >= 0xDC00 && low <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                }
                            }
                        }
                        appendUtf8(out, cp);
                        break;
                    }
                    default: throw parse_error("Invalid escape sequence");
                }
            } else {
                out.push_back(c);
            }
        }
        throw parse_error("Unterminated string");
    }

    static json parseNumber(const std::string& s, size_t& pos) {
        size_t start = pos;
        bool isFloat = false;
        if (s[pos] == '-') ++pos;
        if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos]))) {
            throw parse_error("Invalid number");
        }
        while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) ++pos;
        if (pos < s.size() && s[pos] == '.') {
            isFloat = true;
            ++pos;
            if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos]))) {
                throw parse_error("Invalid fraction in number");
            }
            while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) ++pos;
        }
        if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E')) {
            isFloat = true;
            ++pos;
            if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) ++pos;
            if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos]))) {
                throw parse_error("Invalid exponent in number");
            }
            while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) ++pos;
        }
        std::string numStr = s.substr(start, pos - start);
        if (isFloat) {
            return json(std::stod(numStr));
        }
        return json(static_cast<int64_t>(std::stoll(numStr)));
    }

    static void escapeString(const std::string& in, std::string& out) {
        out.push_back('"');
        for (unsigned char c : in) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                        out += buf;
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
        out.push_back('"');
    }

    void dumpImpl(std::string& out, int indent, int level) const {
        switch (type_) {
            case value_t::null: out += "null"; break;
            case value_t::boolean: out += (boolVal_ ? "true" : "false"); break;
            case value_t::number_integer: out += std::to_string(intVal_); break;
            case value_t::number_float: {
                if (std::isnan(floatVal_) || std::isinf(floatVal_)) {
                    out += "null";
                } else {
                    std::ostringstream oss;
                    oss << std::setprecision(10) << floatVal_;
                    out += oss.str();
                }
                break;
            }
            case value_t::string: escapeString(strVal_, out); break;
            case value_t::array: {
                if (arrVal_.empty()) { out += "[]"; break; }
                out.push_back('[');
                for (size_t i = 0; i < arrVal_.size(); ++i) {
                    if (i > 0) out.push_back(',');
                    if (indent >= 0) {
                        out.push_back('\n');
                        out.append((level + 1) * indent, ' ');
                    }
                    arrVal_[i].dumpImpl(out, indent, level + 1);
                }
                if (indent >= 0) {
                    out.push_back('\n');
                    out.append(level * indent, ' ');
                }
                out.push_back(']');
                break;
            }
            case value_t::object: {
                if (objVal_.empty()) { out += "{}"; break; }
                out.push_back('{');
                size_t idx = 0;
                for (const auto& kv : objVal_) {
                    if (idx++ > 0) out.push_back(',');
                    if (indent >= 0) {
                        out.push_back('\n');
                        out.append((level + 1) * indent, ' ');
                    }
                    escapeString(kv.first, out);
                    out += (indent >= 0 ? ": " : ":");
                    kv.second.dumpImpl(out, indent, level + 1);
                }
                if (indent >= 0) {
                    out.push_back('\n');
                    out.append(level * indent, ' ');
                }
                out.push_back('}');
                break;
            }
        }
    }
};

} // namespace nlohmann
