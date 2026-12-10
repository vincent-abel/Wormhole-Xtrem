#include "core/json.h"

#include <charconv>
#include <cmath>
#include <system_error>

namespace wx {

namespace {

const Json kNull;

class Parser {
public:
    explicit Parser(std::string_view text) : s_(text) {}

    bool document(Json& out, std::string& error) {
        if (s_.size() > kJsonMaxBytes) return fail(error, "document larger than 64 MB");
        if (s_.size() >= 3 && uint8_t(s_[0]) == 0xEF && uint8_t(s_[1]) == 0xBB && uint8_t(s_[2]) == 0xBF) pos_ = 3;
        skipSpace();
        if (!value(out, 0)) return fail(error, what_);
        skipSpace();
        if (pos_ != s_.size()) return fail(error, "unexpected characters after the document");
        return true;
    }

private:
    bool fail(std::string& error, const std::string& what) {
        size_t line = 1, column = 1;
        for (size_t i = 0; i < pos_ && i < s_.size(); ++i) {
            if (s_[i] == '\n') {
                ++line;
                column = 1;
            } else if ((uint8_t(s_[i]) & 0xC0) != 0x80) {
                ++column;
            }
        }
        error = "line " + std::to_string(line) + ", column " + std::to_string(column) + ": " + what;
        return false;
    }
    bool bad(const char* what) {
        if (what_.empty()) what_ = what;
        return false;
    }
    void skipSpace() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) ++pos_;
    }
    bool literal(std::string_view word) {
        if (s_.substr(pos_, word.size()) != word) return bad("invalid literal");
        pos_ += word.size();
        return true;
    }

    bool value(Json& out, size_t depth) {
        if (depth >= kJsonMaxDepth) return bad("nested deeper than 64 levels");
        if (pos_ >= s_.size()) return bad("unexpected end of the document");
        const char c = s_[pos_];
        switch (c) {
        case '{': return object(out, depth);
        case '[': return array(out, depth);
        case '"': out.type = Json::Type::String; return string(out.str);
        case 't': out.type = Json::Type::Bool; out.b = true; return literal("true");
        case 'f': out.type = Json::Type::Bool; out.b = false; return literal("false");
        case 'n': out.type = Json::Type::Null; return literal("null");
        default:
            if (c == '-' || (c >= '0' && c <= '9')) return number(out);
            return bad("unexpected character");
        }
    }

    bool object(Json& out, size_t depth) {
        out.type = Json::Type::Object;
        ++pos_;
        skipSpace();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return true;
        }
        for (;;) {
            skipSpace();
            if (pos_ >= s_.size() || s_[pos_] != '"') return bad(pos_ >= s_.size() ? "unexpected end of the document" : "expected a member name");
            std::pair<std::string, Json> member;
            if (!string(member.first)) return false;
            skipSpace();
            if (pos_ >= s_.size() || s_[pos_] != ':') return bad("expected ':'");
            ++pos_;
            skipSpace();
            if (!value(member.second, depth + 1)) return false;
            out.members.push_back(std::move(member));
            skipSpace();
            if (pos_ >= s_.size()) return bad("unexpected end of the document");
            if (s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return bad("expected ',' or '}'");
        }
    }

    bool array(Json& out, size_t depth) {
        out.type = Json::Type::Array;
        ++pos_;
        skipSpace();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return true;
        }
        for (;;) {
            skipSpace();
            out.items.emplace_back();
            if (!value(out.items.back(), depth + 1)) return false;
            skipSpace();
            if (pos_ >= s_.size()) return bad("unexpected end of the document");
            if (s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return bad("expected ',' or ']'");
        }
    }

    bool number(Json& out) {
        const size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        auto digits = [&] {
            const size_t from = pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
            return pos_ - from;
        };
        if (pos_ >= s_.size()) return bad("unexpected end of the document");
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (digits() == 0) {
            return bad("invalid number");
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (digits() == 0) return bad("invalid number");
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (digits() == 0) return bad("invalid number");
        }
        double v = 0.0;
        const auto r = std::from_chars(s_.data() + start, s_.data() + pos_, v);
        if (r.ec == std::errc::result_out_of_range) {
            // Underflow to zero is harmless; overflow to infinity is not.
            bool tiny = false;
            for (size_t i = start; i < pos_; ++i)
                if (s_[i] == 'e' || s_[i] == 'E') tiny = i + 1 < pos_ && s_[i + 1] == '-';
            if (!tiny) {
                pos_ = start;
                return bad("number out of range");
            }
            v = 0.0;
        } else if (r.ec != std::errc() || r.ptr != s_.data() + pos_ || !std::isfinite(v)) {
            pos_ = start;
            return bad("invalid number");
        }
        out.type = Json::Type::Number;
        out.num = v;
        return true;
    }

    bool hex4(uint32_t& v) {
        if (pos_ + 4 > s_.size()) return bad("unexpected end of the document");
        v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
            else if (c >= 'a' && c <= 'f') v |= uint32_t(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= uint32_t(c - 'A' + 10);
            else return bad("invalid \\u escape");
        }
        return true;
    }

    static void putUtf8(std::string& out, uint32_t cp) {
        if (cp < 0x80) {
            out += char(cp);
        } else if (cp < 0x800) {
            out += char(0xC0 | (cp >> 6));
            out += char(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += char(0xE0 | (cp >> 12));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        } else {
            out += char(0xF0 | (cp >> 18));
            out += char(0x80 | ((cp >> 12) & 0x3F));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        }
    }

    // One UTF-8 sequence starting at pos_, checked (no overlong forms, no surrogates, at most U+10FFFF).
    bool utf8Sequence(std::string& out) {
        const uint8_t c0 = uint8_t(s_[pos_]);
        int extra = 0;
        uint32_t cp = 0, min = 0;
        if (c0 >= 0xC2 && c0 <= 0xDF) { extra = 1; cp = c0 & 0x1F; min = 0x80; }
        else if (c0 >= 0xE0 && c0 <= 0xEF) { extra = 2; cp = c0 & 0x0F; min = 0x800; }
        else if (c0 >= 0xF0 && c0 <= 0xF4) { extra = 3; cp = c0 & 0x07; min = 0x10000; }
        else return bad("invalid UTF-8");
        if (pos_ + size_t(extra) >= s_.size()) return bad("invalid UTF-8");
        for (int i = 1; i <= extra; ++i) {
            const uint8_t c = uint8_t(s_[pos_ + size_t(i)]);
            if ((c & 0xC0) != 0x80) return bad("invalid UTF-8");
            cp = (cp << 6) | (c & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return bad("invalid UTF-8");
        out.append(s_.substr(pos_, size_t(extra) + 1));
        pos_ += size_t(extra) + 1;
        return true;
    }

    bool string(std::string& out) {
        ++pos_;   // the opening quote
        for (;;) {
            if (pos_ >= s_.size()) return bad("unterminated string");
            const uint8_t c = uint8_t(s_[pos_]);
            if (c == '"') {
                ++pos_;
                return true;
            }
            if (c < 0x20) return bad("control character in a string");
            if (c >= 0x80) {
                if (!utf8Sequence(out)) return false;
                continue;
            }
            if (c != '\\') {
                out += char(c);
                ++pos_;
                continue;
            }
            ++pos_;
            if (pos_ >= s_.size()) return bad("unterminated string");
            const char e = s_[pos_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t cp = 0;
                if (!hex4(cp)) return false;
                if (cp >= 0xDC00 && cp <= 0xDFFF) return bad("lone low surrogate");
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    uint32_t low = 0;
                    if (pos_ + 2 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') return bad("lone high surrogate");
                    pos_ += 2;
                    if (!hex4(low)) return false;
                    if (low < 0xDC00 || low > 0xDFFF) return bad("lone high surrogate");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                }
                putUtf8(out, cp);
                break;
            }
            default: --pos_; return bad("invalid escape");
            }
        }
    }

    std::string_view s_;
    size_t pos_ = 0;
    std::string what_;
};

}  // namespace

const Json* Json::find(std::string_view key) const {
    if (type != Type::Object) return nullptr;
    for (const auto& m : members)
        if (m.first == key) return &m.second;
    return nullptr;
}

double Json::number(double def) const { return type == Type::Number ? num : def; }
bool Json::boolean(bool def) const { return type == Type::Bool ? b : def; }

int64_t Json::integer(int64_t def) const {
    if (type != Type::Number) return def;
    // 2^63 is exactly representable; anything at or beyond it does not fit.
    if (!(num >= -9223372036854775808.0 && num < 9223372036854775808.0)) return def;
    const int64_t i = int64_t(num);
    return double(i) == num ? i : def;
}

std::string_view Json::string(std::string_view def) const { return type == Type::String ? std::string_view(str) : def; }

size_t Json::size() const {
    if (type == Type::Array) return items.size();
    if (type == Type::Object) return members.size();
    return 0;
}

const Json& Json::operator[](size_t i) const { return type == Type::Array && i < items.size() ? items[i] : kNull; }

bool parseJson(std::string_view text, Json& out, std::string& error) {
    out = Json();
    Parser parser(text);
    if (parser.document(out, error)) return true;
    out = Json();
    return false;
}

}  // namespace wx
