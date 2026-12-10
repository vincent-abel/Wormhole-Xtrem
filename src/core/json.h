// A strict JSON reader, for the glTF files of the models. It keeps the order of an object's members,
// reads numbers the same way whatever the locale (std::from_chars), checks that strings are UTF-8 and
// says where a document is wrong ("line L, column C: what").
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wx {

struct Json {
    enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<Json> items;                                // an array's elements
    std::vector<std::pair<std::string, Json>> members;      // an object's members, in the order written

    bool isObject() const { return type == Type::Object; }
    bool isArray() const { return type == Type::Array; }
    bool isNumber() const { return type == Type::Number; }
    bool isString() const { return type == Type::String; }
    // The member of an object with that key (the first one), or nullptr when it is absent or this is
    // not an object.
    const Json* find(std::string_view key) const;
    double number(double def) const;            // def unless a number
    bool boolean(bool def) const;               // def unless true or false
    int64_t integer(int64_t def) const;         // def unless a number that is an exact integer in range
    std::string_view string(std::string_view def) const;
    size_t size() const;                        // elements of an array, members of an object, else 0
    const Json& operator[](size_t i) const;     // element i of an array; a Null when out of range
};

constexpr size_t kJsonMaxDepth = 64;
constexpr size_t kJsonMaxBytes = size_t(64) << 20;

// Parses a whole document; false with `error` set when it is not valid JSON or exceeds the limits.
bool parseJson(std::string_view text, Json& out, std::string& error);

}  // namespace wx
