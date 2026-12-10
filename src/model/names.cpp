#include "model/names.h"

namespace wx::model {

namespace {

bool digitsOnly(std::string_view s) {
    if (s.empty()) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}
int toInt(std::string_view s) {
    int v = 0;
    for (char c : s) v = v * 10 + (c - '0');
    return v;
}
bool startsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }

// Without Blender's ".001": a dot and three digits at the end.
std::string_view withoutSuffix(std::string_view name) {
    if (name.size() >= 4 && name[name.size() - 4] == '.' && digitsOnly(name.substr(name.size() - 3))) name.remove_suffix(4);
    return name;
}

// Takes "_<letter><digits>" off the end of s when present, with digits within [lo, hi].
bool takeSuffix(std::string& s, char letter, int lo, int hi, int& value) {
    const size_t us = s.rfind('_');
    if (us == std::string::npos || us + 2 >= s.size() || s[us + 1] != letter) return false;
    const std::string_view digits = std::string_view(s).substr(us + 2);
    if (digits.size() > 3 || !digitsOnly(digits)) return false;
    const int v = toInt(digits);
    if (v < lo || v > hi) return false;
    value = v;
    s.resize(us);
    return true;
}

}  // namespace

std::string normName(std::string_view name) {
    name = withoutSuffix(name);
    std::string out;
    out.reserve(name.size());
    for (char c : name) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (c == ' ') c = '_';
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') out += c;
    }
    return out;
}

bool losesCharacters(std::string_view name) { return normName(name).size() != withoutSuffix(name).size(); }

uint64_t nameHash(std::string_view name) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (char c : normName(name)) h = (h ^ uint8_t(c)) * 0x100000001b3ull;
    return h;
}

void splitVariant(std::string_view n, std::string& family, std::string& variant) {
    const size_t dash = n.rfind('-');
    if (dash != std::string_view::npos && dash > 0 && n.size() - dash - 1 >= 1 && n.size() - dash - 1 <= 3) {
        bool ok = true;
        for (char c : n.substr(dash + 1)) ok = ok && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'));
        if (ok) {
            family = std::string(n.substr(0, dash));
            variant = std::string(n.substr(dash + 1));
            return;
        }
    }
    family = std::string(n);
    variant.clear();
}

NameTag parseNameTag(std::string_view normalised) {
    NameTag tag;
    std::string s(normalised);
    if (s.empty()) return tag;
    if (s[0] == '_' || startsWith(s, "preview")) {
        tag.role = NameTag::Role::Ignored;
        tag.base = s;
        return tag;
    }
    // Levels of detail, at the very end.
    for (int lod : {1, 2}) {
        const std::string suffix = "_lod" + std::to_string(lod);
        if (s.size() > suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0) {
            tag.lod = lod;
            s.resize(s.size() - suffix.size());
            break;
        }
    }
    for (;;) {
        if (startsWith(s, "opt_") && s.size() > 4) {
            s.erase(0, 4);
            tag.kind = PartKind::Optional;
            int p = 50;
            takeSuffix(s, 'p', 0, 100, p);
            tag.chancePermille = uint16_t(p * 10);
            continue;
        }
        if (startsWith(s, "one_") && s.size() > 4) {
            const size_t us = s.find('_', 4);
            if (us != std::string::npos && us > 4 && us + 1 < s.size()) {
                tag.kind = PartKind::OneOf;
                tag.group = s.substr(4, us - 4);
                s.erase(0, us + 1);
                int w = 1;
                takeSuffix(s, 'w', 1, 16, w);
                tag.weight = uint8_t(w);
                continue;
            }
        }
        if (startsWith(s, "col_") && s.size() > 4) {
            tag.role = NameTag::Role::Collider;
            s.erase(0, 4);
        } else if (startsWith(s, "sock_") && s.size() > 5) {
            tag.role = NameTag::Role::Socket;
            s.erase(0, 5);
        } else if (startsWith(s, "pf_") && s.size() > 3) {
            tag.role = NameTag::Role::Prefab;
            s.erase(0, 3);
        } else if (startsWith(s, "ref_") && s.size() > 4) {
            tag.role = NameTag::Role::Ref;
            s.erase(0, 4);
        }
        break;
    }
    tag.base = s;
    return tag;
}

int implicitCityEra(std::string_view n) {
    static constexpr std::string_view kEras[4] = {"prehistoric", "medieval", "industrial", "scifi"};
    size_t start = 0;
    for (size_t i = 0; i <= n.size(); ++i)
        if (i == n.size() || n[i] == '_' || n[i] == '-') {
            const std::string_view token = n.substr(start, i - start);
            for (int e = 0; e < 4; ++e)
                if (token == kEras[e]) return e + 1;
            start = i + 1;
        }
    return 0;
}

}  // namespace wx::model
