#include "model/gltf.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <new>
#include <stdexcept>

#include "core/json.h"
#include "core/paths.h"
#include "model/names.h"

namespace wx::model {

void matIdentity(float m[16]) {
    for (int i = 0; i < 16; ++i) m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
}

void matMultiply(const float a[16], const float b[16], float out[16]) {
    float r[16];
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += double(a[k * 4 + row]) * double(b[c * 4 + k]);
            r[c * 4 + row] = float(s);
        }
    std::memcpy(out, r, sizeof r);
}

bool matInvert(const float m[16], float out[16]) {
    double a[16], inv[16];
    for (int i = 0; i < 16; ++i) a[i] = m[i];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    const double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (std::fabs(det) < 1e-30) return false;
    for (int i = 0; i < 16; ++i) out[i] = float(inv[i] / det);
    return true;
}

float matDet3(const float m[16]) {
    const double a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], i = m[10];
    return float(a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g));
}

void matPoint(const float m[16], const float p[3], float out[3]) {
    float r[3];
    for (int k = 0; k < 3; ++k) r[k] = float(double(m[k]) * p[0] + double(m[4 + k]) * p[1] + double(m[8 + k]) * p[2] + double(m[12 + k]));
    std::memcpy(out, r, sizeof r);
}

void matVector(const float m[16], const float v[3], float out[3]) {
    float r[3];
    for (int k = 0; k < 3; ++k) r[k] = float(double(m[k]) * v[0] + double(m[4 + k]) * v[1] + double(m[8 + k]) * v[2]);
    std::memcpy(out, r, sizeof r);
}

namespace {

constexpr uint32_t kGlbMagic = 0x46546C67u;   // "glTF"
constexpr uint32_t kChunkJson = 0x4E4F534Au;
constexpr uint32_t kChunkBin = 0x004E4942u;

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

bool supportedRequired(std::string_view ext) {
    return ext == "KHR_materials_emissive_strength" || ext == "KHR_materials_clearcoat" || ext == "KHR_texture_transform";
}
bool knownUsed(std::string_view ext) { return supportedRequired(ext) || ext == "KHR_lights_punctual"; }

int base64Value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

bool decodeBase64(std::string_view s, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(s.size() / 4 * 3);
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        if (c == '=') break;
        if (c == '\r' || c == '\n' || c == ' ') continue;
        const int v = base64Value(c);
        if (v < 0) return false;
        acc = (acc << 6) | uint32_t(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(uint8_t((acc >> bits) & 0xFF));
        }
    }
    return true;
}

bool percentDecode(std::string_view s, std::string& out) {
    out.clear();
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%') {
            out += s[i];
            continue;
        }
        if (i + 2 >= s.size()) return false;
        int v = 0;
        for (int k = 1; k <= 2; ++k) {
            const char c = s[i + size_t(k)];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        out += char(v);
        i += 2;
    }
    return true;
}

struct Accessor {
    const uint8_t* data = nullptr;   // nullptr: all zeros (no bufferView)
    size_t count = 0, stride = 0;
    int comps = 0, componentType = 0;
    bool normalized = false;
    bool sparse = false;
};

int componentSize(int type) {
    switch (type) {
    case 5120: case 5121: return 1;
    case 5122: case 5123: return 2;
    case 5125: case 5126: return 4;
    default: return 0;
    }
}
int typeComponents(std::string_view t) {
    if (t == "SCALAR") return 1;
    if (t == "VEC2") return 2;
    if (t == "VEC3") return 3;
    if (t == "VEC4") return 4;
    if (t == "MAT2") return 4;
    if (t == "MAT3") return 9;
    if (t == "MAT4") return 16;
    return 0;
}

class Reader {
public:
    Reader(GltfFile& out, std::vector<std::string>& warnings) : out_(out), warnings_(warnings) {}

    bool fromBytes(std::span<const uint8_t> bytes, const std::string& folder, bool haveFolder, std::string& error) {
        folder_ = folder;
        haveFolder_ = haveFolder;
        std::string_view jsonText;
        std::span<const uint8_t> bin;
        bool hasBin = false;
        if (bytes.size() >= 4 && le32(bytes.data()) == kGlbMagic) {
            if (bytes.size() < 20) return fail(error, "GLB: file too short");
            if (le32(bytes.data() + 4) != 2) return fail(error, "GLB: version " + std::to_string(le32(bytes.data() + 4)) + ", only 2 is read");
            const uint32_t total = le32(bytes.data() + 8);
            if (total > bytes.size() || total < 20) return fail(error, "GLB: declared length beyond the file");
            size_t at = 12;
            int chunk = 0;
            while (at + 8 <= total) {
                const uint32_t len = le32(bytes.data() + at), type = le32(bytes.data() + at + 4);
                if (len % 4 != 0) return fail(error, "GLB: chunk length not a multiple of 4");
                if (size_t(len) > total - at - 8) return fail(error, "GLB: chunk length beyond the file");
                const uint8_t* p = bytes.data() + at + 8;
                if (chunk == 0) {
                    if (type != kChunkJson) return fail(error, "GLB: first chunk is not JSON");
                    jsonText = std::string_view(reinterpret_cast<const char*>(p), len);
                } else if (chunk == 1 && type == kChunkBin) {
                    bin = std::span<const uint8_t>(p, len);
                    hasBin = true;
                }
                at += 8 + size_t(len);
                ++chunk;
            }
            if (chunk == 0) return fail(error, "GLB: no JSON chunk");
            // The JSON chunk is padded with spaces; some writers pad with zeros.
            while (!jsonText.empty() && (jsonText.back() == '\0' || jsonText.back() == ' ')) jsonText.remove_suffix(1);
        } else {
            jsonText = std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }
        std::string jsonError;
        if (!parseJson(jsonText, doc_, jsonError)) return fail(error, "JSON " + jsonError);
        if (!doc_.isObject()) return fail(error, "JSON is not an object");
        return read(hasBin ? &bin : nullptr, error);
    }

private:
    bool fail(std::string& error, const std::string& what) {
        error = what;
        return false;
    }
    void warn(const std::string& what) { warnings_.push_back(what); }

    // A file next to the .gltf named by a relative URI; never outside its folder.
    bool readUri(std::string_view uri, std::vector<uint8_t>& out, std::string& error) {
        if (uri.substr(0, 5) == "data:") {
            const size_t comma = uri.find(',');
            if (comma == std::string_view::npos || uri.substr(0, comma).find(";base64") == std::string_view::npos)
                return fail(error, "data URI is not base64");
            if (!decodeBase64(uri.substr(comma + 1), out)) return fail(error, "bad base64 in a data URI");
            return true;
        }
        std::string decoded;
        if (!percentDecode(uri, decoded)) return fail(error, "bad percent escape in URI '" + std::string(uri) + "'");
        // No scheme, no absolute path, no drive letter.
        const size_t colon = decoded.find(':');
        if (decoded.empty() || decoded[0] == '/' || decoded[0] == '\\' || (colon != std::string::npos && colon < decoded.find('/')))
            return fail(error, "URI '" + decoded + "' is absolute; only paths relative to the file are read");
        std::replace(decoded.begin(), decoded.end(), '\\', '/');
        const std::filesystem::path rel = fsPath(decoded).lexically_normal();
        if (rel.empty() || rel.is_absolute() || rel.has_root_name() || (rel.begin() != rel.end() && *rel.begin() == ".."))
            return fail(error, "URI '" + decoded + "' leaves the file's folder");
        if (!haveFolder_) return fail(error, "URI '" + decoded + "' needs a file on disk");
        std::string readError;
        if (!readWholeFile(utf8Path(fsPath(folder_) / rel), out, readError)) return fail(error, "'" + decoded + "': " + readError);
        return true;
    }

    bool read(const std::span<const uint8_t>* bin, std::string& error) {
        if (const Json* asset = doc_.find("asset")) {
            const std::string_view version = asset->find("version") ? asset->find("version")->string("") : "";
            if (!version.empty() && version.substr(0, 2) != "2.") return fail(error, "glTF version " + std::string(version) + ", only 2.x is read");
            if (const Json* g = asset->find("generator")) out_.generator = std::string(g->string(""));
        }
        if (const Json* req = doc_.find("extensionsRequired"))
            for (const Json& e : req->items)
                if (!supportedRequired(e.string(""))) return fail(error, "needs " + std::string(e.string("?")) + ", not supported");
        if (const Json* used = doc_.find("extensionsUsed"))
            for (const Json& e : used->items)
                if (!knownUsed(e.string(""))) warn("uses " + std::string(e.string("?")) + ", ignored");

        // Buffers.
        if (const Json* bufs = doc_.find("buffers"))
            for (size_t i = 0; i < bufs->size(); ++i) {
                const Json& b = (*bufs)[i];
                const int64_t length = b.find("byteLength") ? b.find("byteLength")->integer(-1) : -1;
                if (length < 0) return fail(error, "buffer " + std::to_string(i) + " has no byteLength");
                std::vector<uint8_t> data;
                const Json* uri = b.find("uri");
                if (!uri) {
                    if (i != 0 || !bin) return fail(error, "buffer " + std::to_string(i) + " has no data");
                    data.assign(bin->begin(), bin->end());
                } else {
                    std::string e;
                    if (!readUri(uri->string(""), data, e)) return fail(error, "buffer " + std::to_string(i) + ": " + e);
                }
                if (data.size() < size_t(length)) return fail(error, "buffer " + std::to_string(i) + " shorter than its byteLength");
                data.resize(size_t(length));
                buffers_.push_back(std::move(data));
            }
        // Buffer views.
        if (const Json* views = doc_.find("bufferViews"))
            for (size_t i = 0; i < views->size(); ++i) {
                const Json& v = (*views)[i];
                View view;
                const int64_t buffer = v.find("buffer") ? v.find("buffer")->integer(-1) : -1;
                const int64_t offset = v.find("byteOffset") ? v.find("byteOffset")->integer(-1) : 0;
                const int64_t length = v.find("byteLength") ? v.find("byteLength")->integer(-1) : -1;
                const int64_t stride = v.find("byteStride") ? v.find("byteStride")->integer(-1) : 0;
                if (buffer < 0 || size_t(buffer) >= buffers_.size() || offset < 0 || length < 0 || stride < 0)
                    return fail(error, "bufferView " + std::to_string(i) + " is malformed");
                if (uint64_t(offset) + uint64_t(length) > buffers_[size_t(buffer)].size())
                    return fail(error, "bufferView " + std::to_string(i) + " lies outside its buffer");
                if (stride != 0 && (stride < 4 || stride > 252 || stride % 4 != 0))
                    return fail(error, "bufferView " + std::to_string(i) + " has byteStride " + std::to_string(stride));
                view.data = buffers_[size_t(buffer)].data() + offset;
                view.length = size_t(length);
                view.stride = size_t(stride);
                views_.push_back(view);
            }
        // Accessors, all checked now: one that reads outside its view refuses the file.
        if (const Json* accs = doc_.find("accessors"))
            for (size_t i = 0; i < accs->size(); ++i) {
                const Json& a = (*accs)[i];
                Accessor acc;
                acc.componentType = int(a.find("componentType") ? a.find("componentType")->integer(0) : 0);
                acc.comps = typeComponents(a.find("type") ? a.find("type")->string("") : "");
                const int64_t count = a.find("count") ? a.find("count")->integer(-1) : -1;
                acc.normalized = a.find("normalized") && a.find("normalized")->boolean(false);
                acc.sparse = a.find("sparse") != nullptr;
                const int cs = componentSize(acc.componentType);
                if (cs == 0 || acc.comps == 0 || count < 1 || count > int64_t(1) << 28)
                    return fail(error, "accessor " + std::to_string(i) + " is malformed");
                acc.count = size_t(count);
                const size_t elem = size_t(cs) * size_t(acc.comps);
                if (const Json* bv = a.find("bufferView")) {
                    const int64_t vi = bv->integer(-1);
                    if (vi < 0 || size_t(vi) >= views_.size()) return fail(error, "accessor " + std::to_string(i) + " names no bufferView");
                    const View& view = views_[size_t(vi)];
                    const int64_t offset = a.find("byteOffset") ? a.find("byteOffset")->integer(-1) : 0;
                    if (offset < 0) return fail(error, "accessor " + std::to_string(i) + " is malformed");
                    acc.stride = view.stride ? view.stride : elem;
                    if (acc.stride < elem) return fail(error, "accessor " + std::to_string(i) + " has a stride smaller than its element");
                    if (uint64_t(offset) + uint64_t(acc.stride) * (acc.count - 1) + elem > view.length)
                        return fail(error, "accessor " + std::to_string(i) + " reads beyond its bufferView");
                    acc.data = view.data + offset;
                } else {
                    acc.stride = elem;
                }
                accessors_.push_back(acc);
            }
        readSamplersAndImages(error);
        if (!error.empty()) return false;
        readMaterials();
        if (!readMeshes(error)) return false;
        return readNodes(error);
    }

    struct View {
        const uint8_t* data = nullptr;
        size_t length = 0, stride = 0;
    };

    void readSamplersAndImages(std::string& error) {
        if (const Json* samplers = doc_.find("samplers"))
            for (const Json& s : samplers->items) {
                GltfSampler g;
                if (const Json* v = s.find("magFilter")) g.magFilter = int(v->integer(g.magFilter));
                if (const Json* v = s.find("minFilter")) g.minFilter = int(v->integer(g.minFilter));
                if (const Json* v = s.find("wrapS")) g.wrapS = int(v->integer(g.wrapS));
                if (const Json* v = s.find("wrapT")) g.wrapT = int(v->integer(g.wrapT));
                out_.samplers.push_back(g);
            }
        if (const Json* images = doc_.find("images"))
            for (size_t i = 0; i < images->size(); ++i) {
                const Json& im = (*images)[i];
                GltfImage g;
                g.name = std::string(im.find("name") ? im.find("name")->string("") : "");
                g.mime = std::string(im.find("mimeType") ? im.find("mimeType")->string("") : "");
                if (const Json* bv = im.find("bufferView")) {
                    const int64_t vi = bv->integer(-1);
                    if (vi < 0 || size_t(vi) >= views_.size()) {
                        error = "image " + std::to_string(i) + " names no bufferView";
                        return;
                    }
                    g.bytes.assign(views_[size_t(vi)].data, views_[size_t(vi)].data + views_[size_t(vi)].length);
                } else if (const Json* uri = im.find("uri")) {
                    std::string e;
                    if (!readUri(uri->string(""), g.bytes, e)) {
                        warn("image " + std::to_string(i) + ": " + e + "; the material keeps its factors");
                        g.bytes.clear();
                    }
                    if (g.mime.empty()) {
                        const std::string_view u = uri->string("");
                        if (u.size() >= 4 && (u.substr(u.size() - 4) == ".png" || u.substr(u.size() - 4) == ".PNG")) g.mime = "image/png";
                        else g.mime = "image/jpeg";
                    }
                }
                out_.images.push_back(std::move(g));
            }
        if (const Json* textures = doc_.find("textures"))
            for (const Json& t : textures->items) {
                Texture tex;
                tex.image = int(t.find("source") ? t.find("source")->integer(-1) : -1);
                tex.sampler = int(t.find("sampler") ? t.find("sampler")->integer(-1) : -1);
                if (tex.image >= int(out_.images.size())) tex.image = -1;
                if (tex.sampler >= int(out_.samplers.size())) tex.sampler = -1;
                textures_.push_back(tex);
            }
    }

    struct Texture {
        int image = -1, sampler = -1;
    };

    TexRef texRef(const Json* info) {
        TexRef r;
        if (!info) return r;
        const int64_t index = info->find("index") ? info->find("index")->integer(-1) : -1;
        if (index < 0 || size_t(index) >= textures_.size()) return r;
        r.image = textures_[size_t(index)].image;
        r.sampler = textures_[size_t(index)].sampler;
        r.uvSet = int(info->find("texCoord") ? info->find("texCoord")->integer(0) : 0);
        if (const Json* ext = info->find("extensions"))
            if (const Json* tt = ext->find("KHR_texture_transform")) {
                if (const Json* o = tt->find("offset")) {
                    r.offset[0] = float((*o)[0].number(0));
                    r.offset[1] = float((*o)[1].number(0));
                }
                if (const Json* s = tt->find("scale")) {
                    r.scale[0] = float((*s)[0].number(1));
                    r.scale[1] = float((*s)[1].number(1));
                }
                if (const Json* rot = tt->find("rotation")) r.rotation = float(rot->number(0));
                if (const Json* tc = tt->find("texCoord")) r.uvSet = int(tc->integer(r.uvSet));
            }
        if (r.uvSet != 0 && r.uvSet != 1) r.uvSet = 0;
        return r;
    }

    void readMaterials() {
        const Json* mats = doc_.find("materials");
        if (!mats) return;
        for (const Json& m : mats->items) {
            ModelMaterial mat;
            mat.name = std::string(m.find("name") ? m.find("name")->string("") : "");
            if (const Json* pbr = m.find("pbrMetallicRoughness")) {
                if (const Json* c = pbr->find("baseColorFactor"))
                    for (int k = 0; k < 4; ++k) mat.baseColor[k] = float((*c)[size_t(k)].number(1));
                if (const Json* v = pbr->find("metallicFactor")) mat.metallic = float(v->number(1));
                if (const Json* v = pbr->find("roughnessFactor")) mat.roughness = float(v->number(1));
                mat.base = texRef(pbr->find("baseColorTexture"));
                mat.metalRough = texRef(pbr->find("metallicRoughnessTexture"));
            }
            if (const Json* n = m.find("normalTexture")) {
                mat.normal = texRef(n);
                if (const Json* s = n->find("scale")) mat.normalScale = float(s->number(1));
            }
            if (const Json* o = m.find("occlusionTexture")) {
                mat.occlusion = texRef(o);
                if (const Json* s = o->find("strength")) mat.occlusionStrength = float(s->number(1));
            }
            mat.emissiveTex = texRef(m.find("emissiveTexture"));
            if (const Json* e = m.find("emissiveFactor"))
                for (int k = 0; k < 3; ++k) mat.emissive[k] = float((*e)[size_t(k)].number(0));
            const std::string_view alpha = m.find("alphaMode") ? m.find("alphaMode")->string("OPAQUE") : "OPAQUE";
            mat.alpha = alpha == "BLEND" ? AlphaMode::Blend : alpha == "MASK" ? AlphaMode::Mask : AlphaMode::Opaque;
            if (const Json* c = m.find("alphaCutoff")) mat.alphaCutoff = float(c->number(0.5));
            mat.doubleSided = m.find("doubleSided") && m.find("doubleSided")->boolean(false);
            if (const Json* ext = m.find("extensions")) {
                if (const Json* es = ext->find("KHR_materials_emissive_strength"))
                    if (const Json* v = es->find("emissiveStrength")) mat.emissiveStrength = float(v->number(1));
                if (const Json* cc = ext->find("KHR_materials_clearcoat")) {
                    if (const Json* v = cc->find("clearcoatFactor")) mat.clearcoat = float(v->number(0));
                    if (const Json* v = cc->find("clearcoatRoughnessFactor")) mat.clearcoatRoughness = float(v->number(0));
                }
            }
            std::string n = normName(mat.name);
            mat.dark = n.rfind("dark_", 0) == 0;
            if (mat.dark) n = n.substr(5);
            mat.tint = n.rfind("tint_", 0) == 0;
            mat.built = n.rfind("built_", 0) == 0;
            out_.materials.push_back(std::move(mat));
        }
    }

    // Reads an accessor as floats, `want` components per element (missing ones from `fill`).
    void floats(const Accessor& a, int want, std::vector<float>& out, float fill = 0.0f) {
        out.assign(a.count * size_t(want), fill);
        if (!a.data) {
            for (size_t i = 0; i < a.count; ++i)
                for (int k = 0; k < std::min(want, a.comps); ++k) out[i * size_t(want) + size_t(k)] = 0.0f;
            return;
        }
        const int cs = componentSize(a.componentType);
        for (size_t i = 0; i < a.count; ++i) {
            const uint8_t* e = a.data + i * a.stride;
            for (int k = 0; k < std::min(want, a.comps); ++k) {
                const uint8_t* c = e + size_t(k * cs);
                float v = 0.0f;
                switch (a.componentType) {
                case 5126: std::memcpy(&v, c, 4); break;
                case 5120: { const int8_t x = int8_t(c[0]); v = a.normalized ? std::max(float(x) / 127.0f, -1.0f) : float(x); break; }
                case 5121: v = a.normalized ? float(c[0]) / 255.0f : float(c[0]); break;
                case 5122: { int16_t x; std::memcpy(&x, c, 2); v = a.normalized ? std::max(float(x) / 32767.0f, -1.0f) : float(x); break; }
                case 5123: { uint16_t x; std::memcpy(&x, c, 2); v = a.normalized ? float(x) / 65535.0f : float(x); break; }
                case 5125: { uint32_t x; std::memcpy(&x, c, 4); v = float(x); break; }
                default: break;
                }
                out[i * size_t(want) + size_t(k)] = v;
            }
        }
    }

    bool indices(const Accessor& a, std::vector<uint32_t>& out) {
        if (a.comps != 1 || (a.componentType != 5121 && a.componentType != 5123 && a.componentType != 5125)) return false;
        out.resize(a.count);
        for (size_t i = 0; i < a.count; ++i) {
            const uint8_t* c = a.data ? a.data + i * a.stride : nullptr;
            uint32_t v = 0;
            if (c) {
                if (a.componentType == 5121) v = c[0];
                else if (a.componentType == 5123) { uint16_t x; std::memcpy(&x, c, 2); v = x; }
                else std::memcpy(&v, c, 4);
            }
            out[i] = v;
        }
        return true;
    }

    const Accessor* accessor(const Json* ref) {
        if (!ref) return nullptr;
        const int64_t i = ref->integer(-1);
        return i >= 0 && size_t(i) < accessors_.size() ? &accessors_[size_t(i)] : nullptr;
    }

    bool readMeshes(std::string& error) {
        const Json* meshes = doc_.find("meshes");
        if (!meshes) return true;
        size_t vertices = 0, indexCount = 0;
        for (size_t mi = 0; mi < meshes->size(); ++mi) {
            const Json& m = (*meshes)[mi];
            const std::string meshName = "mesh " + std::to_string(mi) + (m.find("name") ? " '" + std::string(m.find("name")->string("")) + "'" : "");
            std::vector<GltfPrimitive> prims;
            const Json* list = m.find("primitives");
            for (size_t pi = 0; list && pi < list->size(); ++pi) {
                const Json& p = (*list)[pi];
                const std::string where = meshName + " primitive " + std::to_string(pi);
                const int64_t mode = p.find("mode") ? p.find("mode")->integer(-1) : 4;
                if (mode != 4) {
                    warn(where + ": mode " + std::to_string(mode) + " is not triangles; skipped");
                    continue;
                }
                const Json* attrs = p.find("attributes");
                const Accessor* pos = attrs ? accessor(attrs->find("POSITION")) : nullptr;
                if (!pos || pos->comps != 3) {
                    warn(where + ": no POSITION; skipped");
                    continue;
                }
                const Accessor* attrList[] = {pos, accessor(attrs->find("NORMAL")), accessor(attrs->find("TANGENT")),
                                              accessor(attrs->find("TEXCOORD_0")), accessor(attrs->find("TEXCOORD_1")),
                                              accessor(attrs->find("COLOR_0")), accessor(p.find("indices"))};
                bool sparse = false, mismatch = false;
                for (int k = 0; k < 7; ++k)
                    if (attrList[k]) {
                        sparse = sparse || attrList[k]->sparse;
                        if (k < 6 && attrList[k]->count != pos->count) mismatch = true;
                    }
                if (sparse) {
                    warn(where + ": sparse accessors are not read; skipped");
                    continue;
                }
                if (mismatch) {
                    warn(where + ": attributes of different lengths; skipped");
                    continue;
                }
                // Before anything is allocated: an accessor without data may claim any length.
                const size_t drawn = attrList[6] ? attrList[6]->count : pos->count;
                const size_t made = attrList[1] && attrList[1]->comps == 3 ? pos->count : std::max(pos->count, drawn);   // flat normals: three a triangle
                if (made > kGltfMaxVertices - vertices) return fail(error, "more than 4M vertices");
                if (drawn > kGltfMaxIndices - indexCount) return fail(error, "more than 8M triangles");
                GltfPrimitive prim;
                floats(*pos, 3, prim.pos);
                bool finite = true;
                for (float v : prim.pos) finite = finite && std::isfinite(v);
                if (!finite) {
                    warn(where + ": POSITION holds NaN or infinity; skipped");
                    continue;
                }
                if (const Accessor* n = attrList[1]; n && n->comps == 3) floats(*n, 3, prim.nrm);
                if (const Accessor* t = attrList[2]; t && t->comps == 4) floats(*t, 4, prim.tan);
                if (const Accessor* u = attrList[3]; u && u->comps == 2) floats(*u, 2, prim.uv0);
                if (const Accessor* u = attrList[4]; u && u->comps == 2) floats(*u, 2, prim.uv1);
                if (const Accessor* c = attrList[5]; c && (c->comps == 3 || c->comps == 4)) {
                    std::vector<float> rgba;
                    floats(*c, 4, rgba, 1.0f);
                    // Integer colours are always normalized in glTF, even when the flag is left out.
                    if (c->componentType == 5121 && !c->normalized) for (float& v : rgba) v = v > 1.0f ? v / 255.0f : v;
                    if (c->componentType == 5123 && !c->normalized) for (float& v : rgba) v = v > 1.0f ? v / 65535.0f : v;
                    prim.col.resize(rgba.size());
                    for (size_t i = 0; i < rgba.size(); ++i) prim.col[i] = uint8_t(std::lround(std::clamp(rgba[i], 0.0f, 1.0f) * 255.0f));
                }
                if (const Accessor* ix = attrList[6]) {
                    if (!indices(*ix, prim.idx)) {
                        warn(where + ": indices of an unusable type; skipped");
                        continue;
                    }
                } else {
                    prim.idx.resize(pos->count);
                    for (size_t i = 0; i < pos->count; ++i) prim.idx[i] = uint32_t(i);
                }
                prim.idx.resize(prim.idx.size() / 3 * 3);
                bool inRange = true;
                for (uint32_t i : prim.idx) inRange = inRange && i < pos->count;
                if (!inRange) {
                    warn(where + ": an index beyond its vertices; skipped");
                    continue;
                }
                if (prim.idx.empty()) {
                    warn(where + ": no triangle; skipped");
                    continue;
                }
                const int64_t material = p.find("material") ? p.find("material")->integer(-1) : -1;
                prim.material = material >= 0 && size_t(material) < out_.materials.size() ? int(material) : -1;
                if (prim.nrm.empty()) flatNormals(prim);
                vertices += prim.vertexCount();
                indexCount += prim.idx.size();
                prims.push_back(std::move(prim));
            }
            out_.meshes.push_back(std::move(prims));
        }
        return true;
    }

    // Without normals: every triangle its own three vertices, with the triangle's normal.
    static void flatNormals(GltfPrimitive& p) {
        GltfPrimitive f;
        f.material = p.material;
        const size_t n = p.idx.size();
        f.pos.reserve(n * 3);
        f.nrm.reserve(n * 3);
        auto copy = [](const std::vector<float>& from, std::vector<float>& to, uint32_t i, int k) {
            if (!from.empty()) to.insert(to.end(), from.begin() + std::ptrdiff_t(i) * k, from.begin() + std::ptrdiff_t(i) * k + k);
        };
        for (size_t t = 0; t + 2 < n; t += 3) {
            const float* a = &p.pos[p.idx[t] * 3];
            const float* b = &p.pos[p.idx[t + 1] * 3];
            const float* c = &p.pos[p.idx[t + 2] * 3];
            const double e1[3] = {double(b[0]) - a[0], double(b[1]) - a[1], double(b[2]) - a[2]};
            const double e2[3] = {double(c[0]) - a[0], double(c[1]) - a[1], double(c[2]) - a[2]};
            double nx = e1[1] * e2[2] - e1[2] * e2[1], ny = e1[2] * e2[0] - e1[0] * e2[2], nz = e1[0] * e2[1] - e1[1] * e2[0];
            const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (len > 1e-20) { nx /= len; ny /= len; nz /= len; }
            else { nx = 0; ny = 1; nz = 0; }
            for (int k = 0; k < 3; ++k) {
                const uint32_t i = p.idx[t + size_t(k)];
                copy(p.pos, f.pos, i, 3);
                copy(p.tan, f.tan, i, 4);
                copy(p.uv0, f.uv0, i, 2);
                copy(p.uv1, f.uv1, i, 2);
                if (!p.col.empty()) f.col.insert(f.col.end(), p.col.begin() + std::ptrdiff_t(i) * 4, p.col.begin() + std::ptrdiff_t(i) * 4 + 4);
                f.nrm.push_back(float(nx));
                f.nrm.push_back(float(ny));
                f.nrm.push_back(float(nz));
                f.idx.push_back(uint32_t(f.idx.size()));
            }
        }
        p = std::move(f);
    }

    bool readNodes(std::string& error) {
        const Json* nodes = doc_.find("nodes");
        const size_t count = nodes ? nodes->size() : 0;
        out_.nodes.resize(count);
        for (size_t i = 0; i < count; ++i) {
            const Json& n = (*nodes)[i];
            GltfNode& g = out_.nodes[i];
            g.name = std::string(n.find("name") ? n.find("name")->string("") : "");
            const int64_t mesh = n.find("mesh") ? n.find("mesh")->integer(-1) : -1;
            g.mesh = mesh >= 0 && size_t(mesh) < out_.meshes.size() ? int(mesh) : -1;
            g.camera = n.find("camera") != nullptr;
            if (const Json* ext = n.find("extensions")) g.light = ext->find("KHR_lights_punctual") != nullptr;
            if (const Json* m = n.find("matrix"); m && m->size() == 16) {
                for (int k = 0; k < 16; ++k) g.local[k] = float((*m)[size_t(k)].number(0));
            } else {
                float t[3] = {0, 0, 0}, r[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1};
                if (const Json* v = n.find("translation")) for (int k = 0; k < 3; ++k) t[k] = float((*v)[size_t(k)].number(0));
                if (const Json* v = n.find("rotation")) for (int k = 0; k < 4; ++k) r[k] = float((*v)[size_t(k)].number(k == 3 ? 1 : 0));
                if (const Json* v = n.find("scale")) for (int k = 0; k < 3; ++k) s[k] = float((*v)[size_t(k)].number(1));
                const double x = r[0], y = r[1], z = r[2], w = r[3];
                const double rot[9] = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w),
                                       2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w),
                                       2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)};
                for (int c = 0; c < 3; ++c)
                    for (int row = 0; row < 3; ++row) g.local[c * 4 + row] = float(rot[c * 3 + row] * s[c]);
                g.local[3] = g.local[7] = g.local[11] = 0.0f;
                g.local[12] = t[0];
                g.local[13] = t[1];
                g.local[14] = t[2];
                g.local[15] = 1.0f;
            }
            for (float v : g.local)
                if (!std::isfinite(v)) return fail(error, "node " + std::to_string(i) + " has a transform that is not finite");
            if (const Json* ch = n.find("children"))
                for (const Json& c : ch->items) {
                    const int64_t ci = c.integer(-1);
                    if (ci < 0 || size_t(ci) >= count || size_t(ci) == i) return fail(error, "node " + std::to_string(i) + " has a bad child");
                    g.children.push_back(int(ci));
                }
        }
        for (size_t i = 0; i < count; ++i)
            for (int c : out_.nodes[i].children) {
                if (out_.nodes[size_t(c)].parent >= 0) return fail(error, "node " + std::to_string(c) + " has two parents");
                out_.nodes[size_t(c)].parent = int(i);
            }
        // The scene's roots; without scenes, every node without a parent.
        const Json* scenes = doc_.find("scenes");
        const int64_t scene = doc_.find("scene") ? doc_.find("scene")->integer(0) : 0;
        if (scenes && scene >= 0 && size_t(scene) < scenes->size()) {
            if (const Json* list = (*scenes)[size_t(scene)].find("nodes"))
                for (const Json& r : list->items) {
                    const int64_t ri = r.integer(-1);
                    if (ri < 0 || size_t(ri) >= count || out_.nodes[size_t(ri)].parent >= 0) return fail(error, "scene names a node that is not a root");
                    out_.roots.push_back(int(ri));
                }
        } else {
            for (size_t i = 0; i < count; ++i)
                if (out_.nodes[i].parent < 0) out_.roots.push_back(int(i));
        }
        // World matrices, from every parentless node down (a cycle would leave a node unvisited).
        std::vector<int> stack;
        std::vector<int> depth(count, 1);
        std::vector<uint8_t> seen(count, 0);
        for (size_t i = 0; i < count; ++i)
            if (out_.nodes[i].parent < 0) {
                std::memcpy(out_.nodes[i].world, out_.nodes[i].local, sizeof(float) * 16);
                stack.push_back(int(i));
            }
        while (!stack.empty()) {
            const int i = stack.back();
            stack.pop_back();
            if (seen[size_t(i)]) return fail(error, "the node tree has a cycle");
            seen[size_t(i)] = 1;
            for (int c : out_.nodes[size_t(i)].children) {
                matMultiply(out_.nodes[size_t(i)].world, out_.nodes[size_t(c)].local, out_.nodes[size_t(c)].world);
                // What is made of the tree walks it by recursion.
                depth[size_t(c)] = depth[size_t(i)] + 1;
                if (depth[size_t(c)] > kGltfMaxDepth) return fail(error, "objects nested more than " + std::to_string(kGltfMaxDepth) + " deep");
                stack.push_back(c);
            }
        }
        for (size_t i = 0; i < count; ++i)
            if (!seen[i]) return fail(error, "the node tree has a cycle");
        // Every object gets its own copy of its mesh.
        size_t placed = 0;
        for (const GltfNode& n : out_.nodes) {
            if (n.mesh < 0) continue;
            for (const GltfPrimitive& p : out_.meshes[size_t(n.mesh)]) placed += p.vertexCount();
            if (placed > kGltfMaxVertices) return fail(error, "more than 4M vertices, counting a mesh for each object that uses it");
        }
        return true;
    }

    GltfFile& out_;
    std::vector<std::string>& warnings_;
    Json doc_;
    std::string folder_;
    bool haveFolder_ = false;
    std::vector<std::vector<uint8_t>> buffers_;
    std::vector<View> views_;
    std::vector<Accessor> accessors_;
    std::vector<Texture> textures_;
};

// Reads `bytes` into `out`; whatever goes wrong, `out` is left empty and no exception comes out.
bool readBytes(std::span<const uint8_t> bytes, const std::string& folder, bool haveFolder, GltfFile& out, std::string& error, std::vector<std::string>& warnings) {
    bool ok = false;
    try {
        Reader reader(out, warnings);
        ok = reader.fromBytes(bytes, folder, haveFolder, error);
    } catch (const std::bad_alloc&) {
        error = "not enough memory to read it";
    } catch (const std::length_error&) {
        error = "not enough memory to read it";
    }
    if (!ok) out = GltfFile();
    return ok;
}

}  // namespace

bool readGltf(const std::string& path, GltfFile& out, std::string& error, std::vector<std::string>& warnings) {
    out = GltfFile();
    std::vector<uint8_t> bytes;
    std::string readError;
    if (!readWholeFile(path, bytes, readError)) {
        error = readError;
        return false;
    }
    return readBytes(bytes, utf8Path(fsPath(path).parent_path()), true, out, error, warnings);
}

bool readGltfMemory(std::span<const uint8_t> bytes, GltfFile& out, std::string& error, std::vector<std::string>& warnings) {
    out = GltfFile();
    return readBytes(bytes, std::string(), false, out, error, warnings);
}

}  // namespace wx::model
