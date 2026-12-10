#include "model/prefab_text.h"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace wx::model {

namespace {

constexpr const char* kShapeNames[kArchShapeCount] = {"BevelBox", "TaperBox", "SlantRoof", "GableRoof", "HipRoof", "Cone",
                                                      "Cylinder", "Dome", "Arch", "Sawtooth", "Foliage", "Brace",
                                                      "Crenel", "Dormer", "Spire", "Palisade", "FinRow"};
constexpr const char* kEraNames[5] = {"none", "prehistoric", "medieval", "industrial", "scifi"};

// Floats are read as floats (correctly rounded, whatever the locale), so the shortest text that
// names a float reads back to the very same bits.
bool toFloat(std::string_view s, float& out) {
    if (!s.empty() && s[0] == '+') s.remove_prefix(1);
    float v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc() || r.ptr != s.data() + s.size() || !std::isfinite(v)) return false;
    out = v;
    return true;
}
bool toInt(std::string_view s, long long& out) {
    const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
    return r.ec == std::errc() && r.ptr == s.data() + s.size();
}
float degToRad(float deg) { return float(double(deg) * (std::numbers::pi / 180.0)); }
double radToDeg(float rad) { return double(rad) * (180.0 / std::numbers::pi); }

// "#rrggbb" (alpha 255) or "#rrggbbaa", as 0xRRGGBBAA.
bool toColour(std::string_view s, uint32_t& out) {
    if (s.empty() || s[0] != '#' || (s.size() != 7 && s.size() != 9)) return false;
    uint32_t v = 0;
    for (size_t i = 1; i < s.size(); ++i) {
        const char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
        else if (c >= 'a' && c <= 'f') v |= uint32_t(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= uint32_t(c - 'A' + 10);
        else return false;
    }
    out = s.size() == 7 ? (v << 8) | 0xFFu : v;
    return true;
}

std::vector<std::string_view> tokens(std::string_view line) {
    std::vector<std::string_view> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
        if (i >= line.size()) break;
        size_t j = i;
        while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r') ++j;
        out.push_back(line.substr(i, j - i));
        i = j;
    }
    return out;
}

// The shortest text that reads back to the same float.
std::string shortFloat(double v) {
    char buf[40];
    const auto r = std::to_chars(buf, buf + sizeof buf, float(v));
    return std::string(buf, r.ptr);
}

}  // namespace

std::string prefabName(std::string_view written) {
    constexpr std::string_view kCity = "city:";
    std::string prefix;
    if (written.size() > kCity.size()) {
        std::string head(written.substr(0, kCity.size()));
        for (char& c : head)
            if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (head == kCity) {
            prefix = kCity;
            written.remove_prefix(kCity.size());
        }
    }
    std::string name = normName(written);
    if (prefix.empty() && name.size() > 3 && name.rfind("pf_", 0) == 0) name.erase(0, 3);
    return name.empty() ? name : prefix + name;
}

const char* archShapeName(ArchShape s) { return int(s) < kArchShapeCount ? kShapeNames[int(s)] : "BevelBox"; }

bool parsePrefabText(std::string_view text, const std::string& origin, std::vector<Prefab>& out, std::vector<std::string>& warnings) {
    bool header = false;
    bool inBlock = false, blockBad = false;
    Prefab current;
    size_t lineNo = 0, pos = 0;
    auto where = [&] { return origin + ":" + std::to_string(lineNo) + ": "; };
    while (pos <= text.size()) {
        const size_t end = std::min(text.find('\n', pos), text.size());
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        ++lineNo;
        // '#' starts a comment, except as the first character of a colour (#rrggbb, #rrggbbaa).
        std::vector<std::string_view> t = tokens(line);
        for (size_t i = 0; i < t.size(); ++i) {
            uint32_t colour = 0;
            if (t[i][0] == '#' && !toColour(t[i], colour)) {
                t.resize(i);
                break;
            }
        }
        if (t.empty()) continue;
        if (!header) {
            long long major = 0;
            if (t.size() < 2 || t[0] != "wxprefab" || !toInt(t[1], major)) {
                warnings.push_back(where() + "first line is not 'wxprefab 1'; file skipped");
                return false;
            }
            if (major != 1) {
                warnings.push_back(where() + "version " + std::string(t[1]) + " is not read (only 1); file skipped");
                return false;
            }
            header = true;
            continue;
        }
        const std::string_view kw = t[0];
        auto bad = [&](const std::string& what) {
            warnings.push_back(where() + what);
            blockBad = true;
        };
        if (!inBlock) {
            if (kw == "prefab" && t.size() == 2) {
                inBlock = true;
                blockBad = false;
                current = Prefab();
                current.name = prefabName(t[1]);
                current.origin = origin + ":" + std::to_string(lineNo);
                if (current.name.empty()) bad("'" + std::string(t[1]) + "' is not a usable name (letters a to z, digits, '_' and '-')");
            } else {
                warnings.push_back(where() + "expected 'prefab <name>'; line skipped");
            }
            continue;
        }
        if (kw == "end") {
            inBlock = false;
            if (blockBad) {
                warnings.push_back(origin + ":" + std::to_string(lineNo) + ": prefab '" + current.name + "' dropped");
            } else if (current.refs.empty() && current.boxes.empty()) {
                warnings.push_back(where() + "prefab '" + current.name + "' has no part; dropped");
            } else {
                out.push_back(std::move(current));
            }
            continue;
        }
        float f[6];
        long long n = 0;
        if (kw == "use") {
            if (t.size() >= 3 && t[1] == "city") {
                current.use = Use::City;
                for (size_t i = 2; i < t.size(); ++i) {
                    int era = -1;
                    for (int e = 1; e < 5; ++e)
                        if (t[i] == kEraNames[e]) era = e;
                    if (era < 0) bad("unknown era '" + std::string(t[i]) + "'");
                    else current.eraMask = uint8_t(current.eraMask | (1u << era));
                }
            } else if (t.size() == 3 && t[1] == "build") {
                current.use = Use::Build;
                if (toInt(t[2], n)) current.buildId = int(n);
                else current.buildSlug = std::string(t[2]);
            } else if (t.size() == 2 && t[1] == "preview") {
                current.use = Use::Preview;
            } else {
                bad("bad 'use' line");
            }
        } else if (kw == "fit" && t.size() == 2 && (t[1] == "footprint" || t[1] == "none")) {
            current.fitFootprint = t[1] == "footprint";
        } else if (kw == "scale" && t.size() == 3 && toFloat(t[1], f[0]) && toFloat(t[2], f[1]) && f[0] > 0 && f[1] >= f[0]) {
            current.scaleMin = f[0];
            current.scaleMax = f[1];
        } else if (kw == "height" && t.size() == 3 && toFloat(t[1], f[0]) && toFloat(t[2], f[1]) && f[0] >= 0 && f[1] >= f[0]) {
            current.hRelMin = f[0];
            current.hRelMax = f[1];
        } else if (kw == "height-m" && t.size() == 3 && toFloat(t[1], f[0]) && toFloat(t[2], f[1]) && f[0] >= 0 && f[1] >= f[0]) {
            current.hAbsMin = f[0];
            current.hAbsMax = f[1];
        } else if (kw == "share" && t.size() == 2 && toInt(t[1], n) && n >= 0 && n <= 1000) {
            current.sharePermille = uint16_t(n);
        } else if (kw == "weight" && t.size() == 2 && toInt(t[1], n) && n >= 1 && n <= 16) {
            current.weight = uint8_t(n);
        } else if (kw == "mirror" && t.size() == 2 && (t[1] == "x" || t[1] == "none")) {
            current.mirror = t[1] == "x";
        } else if (kw == "facing" && t.size() == 2 && (t[1] == "gate" || t[1] == "fixed")) {
            current.facingGate = t[1] == "gate";
        } else if (kw == "part" && t.size() >= 2) {
            PrefabRef r;
            r.model = normName(t[1]);
            bool ok = !r.model.empty();
            for (size_t i = 2; ok && i < t.size(); ++i) {
                if (t[i] == "at" && i + 3 < t.size()) {
                    ok = toFloat(t[i + 1], r.at[0]) && toFloat(t[i + 2], r.at[1]) && toFloat(t[i + 3], r.at[2]);
                    i += 3;
                } else if (t[i] == "yaw" && i + 1 < t.size()) {
                    ok = toFloat(t[i + 1], f[0]);
                    r.yaw = degToRad(f[0]);
                    i += 1;
                } else if (t[i] == "scale" && i + 1 < t.size()) {
                    ok = toFloat(t[i + 1], r.scale) && r.scale > 0;
                    i += 1;
                } else if (t[i] == "mirror") {
                    r.mirrorX = true;
                } else if (t[i] == "optional" && i + 1 < t.size()) {
                    ok = toInt(t[i + 1], n) && n >= 0 && n <= 1000;
                    r.kind = PartKind::Optional;
                    r.chancePermille = uint16_t(n);
                    i += 1;
                } else if (t[i] == "group" && i + 1 < t.size()) {
                    r.kind = PartKind::OneOf;
                    r.group = normName(t[i + 1]);
                    i += 1;
                    if (i + 2 < t.size() && t[i + 1] == "weight") {
                        ok = toInt(t[i + 2], n) && n >= 1 && n <= 16;
                        r.weight = uint8_t(n);
                        i += 2;
                    }
                } else {
                    ok = false;
                }
            }
            if (ok) current.refs.push_back(r);
            else bad("bad 'part' line");
        } else if (kw == "tint" && t.size() >= 2) {
            for (size_t i = 1; i < t.size(); ++i) {
                uint32_t c = 0;
                if (toColour(t[i], c)) current.tints.push_back(c);
                else bad("bad colour '" + std::string(t[i]) + "'");
            }
        } else if (kw == "collide" && t.size() == 2 && t[1] == "auto") {
            current.collideAuto = true;
        } else if (kw == "collide" && t.size() == 7) {
            Box b;
            bool ok = true;
            for (int i = 0; i < 6; ++i) ok = ok && toFloat(t[size_t(i) + 1], f[i]);
            if (ok && f[3] > f[2] && f[4] > 0 && f[5] > 0) {
                b = {f[0], f[1], f[2], f[3], f[4], f[5]};
                current.colliders.push_back(b);
                current.collideAuto = false;
            } else {
                bad("bad 'collide' line");
            }
        } else if (kw == "socket" && (t.size() == 5 || (t.size() == 7 && t[5] == "yaw"))) {
            Socket s;
            s.name = normName(t[1]);
            bool ok = toFloat(t[2], s.x) && toFloat(t[3], s.y) && toFloat(t[4], s.z);
            if (t.size() == 7) {
                ok = ok && toFloat(t[6], f[0]);
                s.yaw = degToRad(f[0]);
            }
            if (ok) current.sockets.push_back(s);
            else bad("bad 'socket' line");
        } else if (kw == "id" && t.size() == 2 && toInt(t[1], n) && n >= 0 && n < 65536) {
            current.buildId = int(n);
            current.use = Use::Build;
            current.buildSlug = current.name;
        } else if (kw == "name" && t.size() == 2) {
            current.build.present = true;
            current.build.name = std::string(t[1]);
        } else if (kw == "category" && t.size() == 2) {
            current.build.present = true;
            current.build.category = std::string(t[1]);
        } else if (kw == "size" && t.size() == 4 && toFloat(t[1], f[0]) && toFloat(t[2], f[1]) && toFloat(t[3], f[2])) {
            current.build.present = true;
            current.build.halfW = f[0];
            current.build.halfD = f[1];
            current.build.height = f[2];
        } else if (kw == "material" && t.size() == 2 && toInt(t[1], n) && n >= 0 && n < kBuiltMaterialCount) {
            current.build.present = true;
            current.build.material = uint8_t(n);
        } else if (kw == "emissive" && t.size() == 2 && (t[1] == "0" || t[1] == "1")) {
            current.build.present = true;
            current.build.emissive = t[1] == "1";
        } else if (kw == "box" && t.size() == 13) {
            build::LocalBox b;
            int shape = -1;
            for (int s = 0; s < kArchShapeCount; ++s)
                if (t[1] == kShapeNames[s]) shape = s;
            bool ok = shape >= 0;
            float v[6];
            for (int i = 0; i < 6; ++i) ok = ok && toFloat(t[size_t(i) + 2], v[i]);
            long long material = 0, flags = 0, visual = 0;
            float yawDeg = 0;
            uint32_t colour = 0;
            ok = ok && toInt(t[8], material) && material >= 0 && material < kBuiltMaterialCount && toInt(t[9], flags) && flags >= 0 && flags < 256 &&
                 toFloat(t[10], yawDeg) && toColour(t[11], colour) && toInt(t[12], visual) && (visual == 0 || visual == 1);
            if (ok) {
                b.shape = ArchShape(shape);
                b.x = v[0];
                b.z = v[1];
                b.bottom = v[2];
                b.top = v[3];
                b.halfW = v[4];
                b.halfD = v[5];
                b.material = uint8_t(material);
                b.flags = uint8_t(flags);
                b.yaw = degToRad(yawDeg);
                b.tintRgba = colour;
                b.visualOnly = visual == 1;
                current.boxes.push_back(b);
            } else {
                bad("bad 'box' line");
            }
        } else if (kw == "prefab") {
            bad("'prefab' inside a prefab (missing 'end')");
        } else {
            static const char* const kKnown[] = {"use", "fit", "scale", "height", "height-m", "share", "weight", "mirror", "facing", "part",
                                                 "tint", "collide", "socket", "id", "name", "category", "size", "material", "emissive", "box"};
            bool known = false;
            for (const char* k : kKnown) known = known || kw == k;
            if (known) bad("bad '" + std::string(kw) + "' line");
            else warnings.push_back(where() + "unknown '" + std::string(kw) + "'");
        }
    }
    if (!header) {
        warnings.push_back(origin + ": empty; skipped");
        return false;
    }
    if (inBlock) warnings.push_back(origin + ": prefab '" + current.name + "' has no 'end'; dropped");
    return true;
}

std::string formatPrefab(const Prefab& p) {
    std::string s = "prefab " + p.name + "\n";
    if (p.buildId >= 0) s += "  id " + std::to_string(p.buildId) + "\n";
    switch (p.use) {
    case Use::Preview: s += "  use preview\n"; break;
    case Use::City:
        s += "  use city";
        for (int e = 1; e < 5; ++e)
            if (p.eraMask & (1u << e)) s += std::string(" ") + kEraNames[e];
        s += "\n";
        break;
    case Use::Build: s += "  use build " + (p.buildId >= 0 ? std::to_string(p.buildId) : p.buildSlug) + "\n"; break;
    }
    if (p.build.present) {
        s += "  name " + p.build.name + "\n  category " + p.build.category + "\n";
        s += "  size " + shortFloat(p.build.halfW) + " " + shortFloat(p.build.halfD) + " " + shortFloat(p.build.height) + "\n";
        s += "  material " + std::to_string(p.build.material) + "\n  emissive " + (p.build.emissive ? "1" : "0") + "\n";
    }
    s += std::string("  fit ") + (p.fitFootprint ? "footprint" : "none") + "\n";
    s += "  scale " + shortFloat(p.scaleMin) + " " + shortFloat(p.scaleMax) + "\n";
    s += "  height " + shortFloat(p.hRelMin) + " " + shortFloat(p.hRelMax) + "\n";
    if (p.hAbsMin > 0 || p.hAbsMax < 1e9f) s += "  height-m " + shortFloat(p.hAbsMin) + " " + shortFloat(p.hAbsMax) + "\n";
    s += "  share " + std::to_string(p.sharePermille) + "\n  weight " + std::to_string(p.weight) + "\n";
    s += std::string("  mirror ") + (p.mirror ? "x" : "none") + "\n";
    s += std::string("  facing ") + (p.facingGate ? "gate" : "fixed") + "\n";
    auto chosen = [](PartKind kind, int chance, const std::string& group, int weight) {
        if (kind == PartKind::Optional) return " optional " + std::to_string(chance);
        if (kind == PartKind::OneOf) return " group " + group + " weight " + std::to_string(weight);
        return std::string();
    };
    auto collide = [](const Box& b) {
        return "collide " + shortFloat(b.cx) + " " + shortFloat(b.cz) + " " + shortFloat(b.bottom) + " " + shortFloat(b.top) + " " + shortFloat(b.halfW) + " " +
               shortFloat(b.halfD) + "\n";
    };
    auto socket = [](const Socket& k) {
        return "socket " + k.name + " " + shortFloat(k.x) + " " + shortFloat(k.y) + " " + shortFloat(k.z) + " yaw " + shortFloat(radToDeg(k.yaw)) + "\n";
    };
    for (size_t n = 0; n < p.nests.size(); ++n) {
        const PrefabNest& nest = p.nests[n];
        s += "  # (" + std::to_string(n) + ") " + nest.name + chosen(nest.kind, nest.chancePermille, nest.group, nest.weight) + ", part " + std::to_string(nest.slot);
        if (nest.parent >= 0) s += " of (" + std::to_string(nest.parent) + ")";
        s += "\n";
        for (const Box& b : nest.colliders) s += "  #   " + collide(b);
        for (const Socket& k : nest.sockets) s += "  #   " + socket(k);
    }
    for (const PrefabRef& r : p.refs) {
        s += "  part " + r.model + " at " + shortFloat(r.at[0]) + " " + shortFloat(r.at[1]) + " " + shortFloat(r.at[2]) + " yaw " + shortFloat(radToDeg(r.yaw)) + " scale " + shortFloat(r.scale);
        if (r.mirrorX) s += " mirror";
        s += chosen(r.kind, r.chancePermille, r.group, r.weight);
        if (r.nest >= 0) s += "   # part " + std::to_string(r.slot) + " of (" + std::to_string(r.nest) + ")";
        s += "\n";
    }
    if (!p.tints.empty()) {
        s += "  tint";
        for (uint32_t c : p.tints) {
            char buf[16];
            std::snprintf(buf, sizeof buf, " #%08x", c);
            s += buf;
        }
        s += "\n";
    }
    if (p.collideAuto) s += "  collide auto\n";
    for (const Box& b : p.colliders) s += "  " + collide(b);
    for (const Socket& k : p.sockets) s += "  " + socket(k);
    for (const build::LocalBox& b : p.boxes) {
        char buf[64];
        std::snprintf(buf, sizeof buf, " #%08x", b.tintRgba);
        s += std::string("  box ") + archShapeName(b.shape) + " " + shortFloat(b.x) + " " + shortFloat(b.z) + " " + shortFloat(b.bottom) + " " + shortFloat(b.top) + " " + shortFloat(b.halfW) +
             " " + shortFloat(b.halfD) + " " + std::to_string(b.material) + " " + std::to_string(b.flags) + " " + shortFloat(radToDeg(b.yaw)) + buf + " " +
             (b.visualOnly ? "1" : "0") + "\n";
    }
    s += "end\n";
    return s;
}

}  // namespace wx::model
