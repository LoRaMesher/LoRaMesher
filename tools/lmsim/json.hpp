/**
 * @file json.hpp
 * @brief Minimal JSON reader and writer for lmsim scenario and result files
 *
 * Reads RFC 8259 JSON into a tree of Value objects (objects keep their keys
 * sorted) and writes compact JSON with a fixed number format, so that equal
 * results always produce byte-identical lines.
 */
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace loramesher {
namespace lmsim {
namespace json {

/**
 * @brief Raised for malformed JSON and for values of an unexpected type
 */
class Error : public std::runtime_error {
   public:
    explicit Error(const std::string& message) : std::runtime_error(message) {}
};

class Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value>;

/**
 * @brief One JSON value: null, boolean, number, string, array or object
 */
class Value {
   public:
    Value() = default;

    Value(std::nullptr_t) {}

    Value(bool b) : data_(b) {}

    Value(double d) : data_(d) {}

    Value(int i) : data_(static_cast<double>(i)) {}

    Value(std::string s) : data_(std::move(s)) {}

    Value(const char* s) : data_(std::string(s)) {}

    Value(Array a) : data_(std::make_shared<Array>(std::move(a))) {}

    Value(Object o) : data_(std::make_shared<Object>(std::move(o))) {}

    bool IsNull() const { return data_.index() == 0; }

    bool IsBool() const { return data_.index() == 1; }

    bool IsNumber() const { return data_.index() == 2; }

    bool IsString() const { return data_.index() == 3; }

    bool IsArray() const { return data_.index() == 4; }

    bool IsObject() const { return data_.index() == 5; }

    bool AsBool(const std::string& what) const {
        if (!IsBool()) {
            throw Error(what + ": expected true or false");
        }
        return std::get<bool>(data_);
    }

    double AsNumber(const std::string& what) const {
        if (!IsNumber()) {
            throw Error(what + ": expected a number");
        }
        return std::get<double>(data_);
    }

    const std::string& AsString(const std::string& what) const {
        if (!IsString()) {
            throw Error(what + ": expected a string");
        }
        return std::get<std::string>(data_);
    }

    const Array& AsArray(const std::string& what) const {
        if (!IsArray()) {
            throw Error(what + ": expected an array");
        }
        return *std::get<std::shared_ptr<Array>>(data_);
    }

    const Object& AsObject(const std::string& what) const {
        if (!IsObject()) {
            throw Error(what + ": expected an object");
        }
        return *std::get<std::shared_ptr<Object>>(data_);
    }

    /**
     * @brief Mutable object access; turns a null value into an empty object
     */
    Object& MutableObject(const std::string& what) {
        if (IsNull()) {
            data_ = std::make_shared<Object>();
        }
        if (!IsObject()) {
            throw Error(what + ": expected an object");
        }
        auto& ptr = std::get<std::shared_ptr<Object>>(data_);
        if (ptr.use_count() > 1) {
            ptr = std::make_shared<Object>(*ptr);
        }
        return *ptr;
    }

   private:
    std::variant<std::monostate, bool, double, std::string,
                 std::shared_ptr<Array>, std::shared_ptr<Object>>
        data_;
};

/**
 * @brief Recursive-descent parser over one JSON text
 */
class Parser {
   public:
    explicit Parser(const std::string& text) : text_(text) {}

    Value ParseDocument() {
        Value v = ParseValue(0);
        SkipSpace();
        if (pos_ != text_.size()) {
            Fail("unexpected text after the JSON value");
        }
        return v;
    }

   private:
    static constexpr int kMaxDepth = 64;

    [[noreturn]] void Fail(const std::string& message) const {
        size_t line = 1;
        size_t column = 1;
        for (size_t i = 0; i < pos_ && i < text_.size(); i++) {
            if (text_[i] == '\n') {
                line++;
                column = 1;
            } else {
                column++;
            }
        }
        throw Error("JSON line " + std::to_string(line) + " column " +
                    std::to_string(column) + ": " + message);
    }

    void SkipSpace() {
        while (pos_ < text_.size() &&
               (text_[pos_] == ' ' || text_[pos_] == '\t' ||
                text_[pos_] == '\n' || text_[pos_] == '\r')) {
            pos_++;
        }
    }

    bool Consume(char c) {
        SkipSpace();
        if (pos_ < text_.size() && text_[pos_] == c) {
            pos_++;
            return true;
        }
        return false;
    }

    void Expect(char c) {
        if (!Consume(c)) {
            Fail(std::string("expected '") + c + "'");
        }
    }

    bool ConsumeWord(const char* word) {
        std::string w(word);
        if (text_.compare(pos_, w.size(), w) == 0) {
            pos_ += w.size();
            return true;
        }
        return false;
    }

    Value ParseValue(int depth) {
        if (depth > kMaxDepth) {
            Fail("nesting too deep");
        }
        SkipSpace();
        if (pos_ >= text_.size()) {
            Fail("unexpected end of input");
        }
        char c = text_[pos_];
        if (c == '{') {
            return ParseObject(depth);
        }
        if (c == '[') {
            return ParseArray(depth);
        }
        if (c == '"') {
            return Value(ParseString());
        }
        if (ConsumeWord("true")) {
            return Value(true);
        }
        if (ConsumeWord("false")) {
            return Value(false);
        }
        if (ConsumeWord("null")) {
            return Value(nullptr);
        }
        return Value(ParseNumber());
    }

    Value ParseObject(int depth) {
        Expect('{');
        Object obj;
        if (Consume('}')) {
            return Value(std::move(obj));
        }
        do {
            SkipSpace();
            if (pos_ >= text_.size() || text_[pos_] != '"') {
                Fail("expected a key string");
            }
            std::string key = ParseString();
            Expect(':');
            if (obj.count(key) != 0) {
                Fail("duplicate key '" + key + "'");
            }
            obj.emplace(std::move(key), ParseValue(depth + 1));
        } while (Consume(','));
        Expect('}');
        return Value(std::move(obj));
    }

    Value ParseArray(int depth) {
        Expect('[');
        Array arr;
        if (Consume(']')) {
            return Value(std::move(arr));
        }
        do {
            arr.push_back(ParseValue(depth + 1));
        } while (Consume(','));
        Expect(']');
        return Value(std::move(arr));
    }

    double ParseNumber() {
        size_t start = pos_;
        if (pos_ < text_.size() && text_[pos_] == '-') {
            pos_++;
        }
        auto digits = [this]() {
            size_t begin = pos_;
            while (pos_ < text_.size() && text_[pos_] >= '0' &&
                   text_[pos_] <= '9') {
                pos_++;
            }
            return pos_ > begin;
        };
        if (!digits()) {
            Fail("invalid value");
        }
        if (pos_ < text_.size() && text_[pos_] == '.') {
            pos_++;
            if (!digits()) {
                Fail("invalid number");
            }
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            pos_++;
            if (pos_ < text_.size() &&
                (text_[pos_] == '+' || text_[pos_] == '-')) {
                pos_++;
            }
            if (!digits()) {
                Fail("invalid number");
            }
        }
        return std::strtod(text_.substr(start, pos_ - start).c_str(), nullptr);
    }

    unsigned ParseHex4() {
        if (pos_ + 4 > text_.size()) {
            Fail("truncated \\u escape");
        }
        unsigned code = 0;
        for (int i = 0; i < 4; i++) {
            char h = text_[pos_++];
            code <<= 4;
            if (h >= '0' && h <= '9') {
                code |= static_cast<unsigned>(h - '0');
            } else if (h >= 'a' && h <= 'f') {
                code |= static_cast<unsigned>(h - 'a' + 10);
            } else if (h >= 'A' && h <= 'F') {
                code |= static_cast<unsigned>(h - 'A' + 10);
            } else {
                Fail("invalid \\u escape");
            }
        }
        return code;
    }

    static void AppendUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    std::string ParseString() {
        pos_++;  // opening quote
        std::string out;
        while (true) {
            if (pos_ >= text_.size()) {
                Fail("unterminated string");
            }
            char c = text_[pos_++];
            if (c == '"') {
                return out;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                Fail("control character in string");
            }
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= text_.size()) {
                Fail("unterminated escape");
            }
            char e = text_[pos_++];
            switch (e) {
                case '"':
                case '\\':
                case '/':
                    out += e;
                    break;
                case 'b':
                    out += '\b';
                    break;
                case 'f':
                    out += '\f';
                    break;
                case 'n':
                    out += '\n';
                    break;
                case 'r':
                    out += '\r';
                    break;
                case 't':
                    out += '\t';
                    break;
                case 'u': {
                    unsigned cp = ParseHex4();
                    if (cp >= 0xD800 && cp <= 0xDBFF &&
                        text_.compare(pos_, 2, "\\u") == 0) {
                        pos_ += 2;
                        unsigned low = ParseHex4();
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default:
                    Fail("invalid escape");
            }
        }
    }

    const std::string& text_;
    size_t pos_ = 0;
};

/**
 * @brief Parse a JSON text
 * @throws Error with the line and column of the first problem
 */
inline Value Parse(const std::string& text) {
    return Parser(text).ParseDocument();
}

/**
 * @brief Quote and escape a string for JSON output
 */
inline std::string Quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out + "\"";
}

/**
 * @brief Format a number: integers without a fraction, others with 6
 *        significant digits, non-finite values as null
 */
inline std::string FormatNumber(double d) {
    if (!std::isfinite(d)) {
        return "null";
    }
    if (d == std::floor(d) && std::fabs(d) < 1e15) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(d));
        return buf;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.6g", d);
    return buf;
}

/**
 * @brief Streaming writer for one compact JSON document
 *
 * Keys are written in call order. Commas are inserted automatically.
 */
class Writer {
   public:
    Writer& BeginObject() {
        Separator();
        out_ += '{';
        first_.push_back(true);
        return *this;
    }

    Writer& EndObject() {
        out_ += '}';
        first_.pop_back();
        return *this;
    }

    Writer& BeginArray() {
        Separator();
        out_ += '[';
        first_.push_back(true);
        return *this;
    }

    Writer& EndArray() {
        out_ += ']';
        first_.pop_back();
        return *this;
    }

    /// Write a key; the next value call writes its value
    Writer& Key(const std::string& key) {
        Separator();
        out_ += Quote(key);
        out_ += ':';
        after_key_ = true;
        return *this;
    }

    Writer& Number(double d) {
        Separator();
        out_ += FormatNumber(d);
        return *this;
    }

    Writer& String(const std::string& s) {
        Separator();
        out_ += Quote(s);
        return *this;
    }

    Writer& Bool(bool b) {
        Separator();
        out_ += b ? "true" : "false";
        return *this;
    }

    Writer& Null() {
        Separator();
        out_ += "null";
        return *this;
    }

    /// Write an already formatted JSON fragment as a value
    Writer& Raw(const std::string& fragment) {
        Separator();
        out_ += fragment;
        return *this;
    }

    template <typename T,
              std::enable_if_t<
                  std::is_arithmetic_v<T> && !std::is_same_v<T, bool>, int> = 0>
    Writer& Field(const std::string& key, T number) {
        return Key(key).Number(static_cast<double>(number));
    }

    Writer& Field(const std::string& key, const std::string& s) {
        return Key(key).String(s);
    }

    Writer& Field(const std::string& key, const char* s) {
        return Key(key).String(s);
    }

    Writer& Field(const std::string& key, bool b) { return Key(key).Bool(b); }

    template <typename T>
    Writer& NumberArray(const std::string& key, const std::vector<T>& values) {
        Key(key).BeginArray();
        for (const T& v : values) {
            Number(static_cast<double>(v));
        }
        return EndArray();
    }

    const std::string& str() const { return out_; }

   private:
    void Separator() {
        if (after_key_) {
            after_key_ = false;
            return;
        }
        if (!first_.empty()) {
            if (!first_.back()) {
                out_ += ',';
            }
            first_.back() = false;
        }
    }

    std::string out_;
    std::vector<bool> first_;
    bool after_key_ = false;
};

/**
 * @brief Write a parsed value back as compact JSON
 */
inline void WriteValue(Writer& w, const Value& v) {
    if (v.IsNull()) {
        w.Null();
    } else if (v.IsBool()) {
        w.Bool(v.AsBool(""));
    } else if (v.IsNumber()) {
        w.Number(v.AsNumber(""));
    } else if (v.IsString()) {
        w.String(v.AsString(""));
    } else if (v.IsArray()) {
        w.BeginArray();
        for (const Value& item : v.AsArray("")) {
            WriteValue(w, item);
        }
        w.EndArray();
    } else {
        w.BeginObject();
        for (const auto& [key, item] : v.AsObject("")) {
            w.Key(key);
            WriteValue(w, item);
        }
        w.EndObject();
    }
}

}  // namespace json
}  // namespace lmsim
}  // namespace loramesher
