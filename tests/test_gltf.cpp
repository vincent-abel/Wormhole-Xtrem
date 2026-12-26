// Checks of the glTF reader: a GLB made in memory read back (hierarchy, strides, materials, embedded
// picture), the files it must refuse, the URIs it must not follow, a .gltf with its files on a path
// that is not ASCII, the generated tangents, and the fixtures made with Blender. When the SciFi tower
// is in assets/models, it is read and its pictures decoded too.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <png.h>

#include "core/paths.h"
#include "image/image_decode.h"
#include "model/gltf.h"
#include "model/tangents.h"
#include "test_dirs.h"

using namespace wx;
using namespace wx::model;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

struct Bin {
    std::vector<uint8_t> bytes;
    template <typename T>
    size_t put(std::initializer_list<T> values) {
        while (bytes.size() % 4) bytes.push_back(0);
        const size_t at = bytes.size();
        for (T v : values) {
            const auto* p = reinterpret_cast<const uint8_t*>(&v);
            bytes.insert(bytes.end(), p, p + sizeof(T));
        }
        return at;
    }
};

std::vector<uint8_t> glb(const std::string& json, const std::vector<uint8_t>& bin, uint32_t version = 2, uint32_t magic = 0x46546C67u) {
    std::string text = json;
    while (text.size() % 4) text += ' ';
    std::vector<uint8_t> b = bin;
    while (b.size() % 4) b.push_back(0);
    std::vector<uint8_t> out;
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i))); };
    const uint32_t total = uint32_t(12 + 8 + text.size() + (b.empty() ? 0 : 8 + b.size()));
    u32(magic);
    u32(version);
    u32(total);
    u32(uint32_t(text.size()));
    u32(0x4E4F534Au);
    out.insert(out.end(), text.begin(), text.end());
    if (!b.empty()) {
        u32(uint32_t(b.size()));
        u32(0x004E4942u);
        out.insert(out.end(), b.begin(), b.end());
    }
    return out;
}

std::vector<uint8_t> tinyPng() {
    png_image image;
    std::memset(&image, 0, sizeof image);
    image.version = PNG_IMAGE_VERSION;
    image.width = 2;
    image.height = 1;
    image.format = PNG_FORMAT_RGBA;
    const uint8_t pixels[8] = {255, 0, 0, 255, 0, 0, 255, 255};
    png_alloc_size_t size = 0;
    png_image_write_to_memory(&image, nullptr, &size, 0, pixels, 0, nullptr);
    std::vector<uint8_t> out(size);
    image.version = PNG_IMAGE_VERSION;
    image.width = 2;
    image.height = 1;
    image.format = PNG_FORMAT_RGBA;
    png_image_write_to_memory(&image, out.data(), &size, 0, pixels, 0, nullptr);
    out.resize(size);
    return out;
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

}  // namespace

int main() {
    // One buffer: a strided POSITION + NORMAL view, a TEXCOORD_0, u16 indices, and a PNG.
    Bin b;
    // position (3 floats) then normal (3 floats), stride 24: a triangle in the x-y plane.
    const size_t vb = b.put<float>({0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1});
    const size_t uv = b.put<float>({0, 0, 1, 0, 0, 1});
    const size_t ix = b.put<uint16_t>({0, 1, 2});
    const size_t bad = b.put<uint16_t>({0, 1, 9});
    const std::vector<uint8_t> png = tinyPng();
    while (b.bytes.size() % 4) b.bytes.push_back(0);
    const size_t pic = b.bytes.size();
    b.bytes.insert(b.bytes.end(), png.begin(), png.end());

    auto json = [&](const std::string& extra, const std::string& prims) {
        return std::string(R"({"asset":{"version":"2.0","generator":"test"},"buffers":[{"byteLength":)") + std::to_string(b.bytes.size()) + R"(}],
"bufferViews":[{"buffer":0,"byteOffset":)" + std::to_string(vb) + R"(,"byteLength":72,"byteStride":24},
{"buffer":0,"byteOffset":)" + std::to_string(uv) + R"(,"byteLength":24},{"buffer":0,"byteOffset":)" + std::to_string(ix) + R"(,"byteLength":6},
{"buffer":0,"byteOffset":)" + std::to_string(bad) + R"(,"byteLength":6},{"buffer":0,"byteOffset":)" + std::to_string(pic) + R"(,"byteLength":)" +
               std::to_string(png.size()) + R"(}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":0,"byteOffset":12,"componentType":5126,"count":3,"type":"VEC3"},
{"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"},{"bufferView":2,"componentType":5123,"count":3,"type":"SCALAR"},
{"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}],
"images":[{"bufferView":4,"mimeType":"image/png","name":"pic"}],"samplers":[{"magFilter":9728}],"textures":[{"source":0,"sampler":0}],
"materials":[{"name":"plain","pbrMetallicRoughness":{"baseColorFactor":[0.5,0.25,1,1],"metallicFactor":0.1,"roughnessFactor":0.9}},
{"name":"tint_x","pbrMetallicRoughness":{"baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[0.5,0.25],"scale":[2,3],"rotation":0.5}}}},
 "normalTexture":{"index":0,"scale":0.5},"alphaMode":"MASK","alphaCutoff":0.25}],
"meshes":[{"primitives":[)" + prims + R"(]}],
"nodes":[{"name":"root","translation":[1,2,3],"children":[1]},{"name":"child","rotation":[0,0.7071067811865476,0,0.7071067811865476],"scale":[2,2,2],"mesh":0}],
"scenes":[{"nodes":[0]}],"scene":0)" + extra + "}";
    };
    const std::string good = R"({"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":1},{"attributes":{"POSITION":0},"material":0})";

    {
        GltfFile f;
        std::string error;
        std::vector<std::string> warnings;
        CHECK(readGltfMemory(glb(json("", good), b.bytes), f, error, warnings));
        if (!error.empty()) std::printf("  %s\n", error.c_str());
        CHECK(warnings.empty());
        CHECK(f.generator == "test" && f.nodes.size() == 2 && f.roots.size() == 1 && f.roots[0] == 0);
        CHECK(f.nodes[1].parent == 0 && f.nodes[1].mesh == 0);
        // child world = T(1,2,3) * R(90 deg about +Y) * S(2): its +X axis points along -Z, twice as long.
        const float* w = f.nodes[1].world;
        CHECK(near(w[12], 1) && near(w[13], 2) && near(w[14], 3));
        CHECK(near(w[0], 0) && near(w[2], -2) && near(w[8], 2) && near(w[5], 2));
        CHECK(f.meshes.size() == 1 && f.meshes[0].size() == 2);
        if (f.meshes.size() == 1 && f.meshes[0].size() == 2) {
            const GltfPrimitive& p = f.meshes[0][0];
            CHECK(p.vertexCount() == 3 && p.idx.size() == 3 && p.idx[2] == 2);
            CHECK(near(p.pos[3], 1) && near(p.pos[7], 1));     // strided positions
            CHECK(near(p.nrm[2], 1) && near(p.nrm[0], 0));     // strided normals
            CHECK(near(p.uv0[2], 1) && near(p.uv0[5], 1));
            CHECK(p.material == 1);
            const GltfPrimitive& q = f.meshes[0][1];           // no indices, no normals: flat ones made
            CHECK(q.vertexCount() == 3 && q.idx.size() == 3 && near(q.nrm[2], 1) && q.uv0.empty());
        }
        CHECK(f.materials.size() == 2 && f.images.size() == 1 && f.samplers.size() == 1);
        if (f.materials.size() == 2) {
            CHECK(near(f.materials[0].baseColor[1], 0.25f) && near(f.materials[0].metallic, 0.1f) && near(f.materials[0].roughness, 0.9f));
            const ModelMaterial& m = f.materials[1];
            CHECK(m.tint && !m.built && m.alpha == AlphaMode::Mask && near(m.alphaCutoff, 0.25f) && near(m.normalScale, 0.5f));
            CHECK(m.base.image == 0 && m.base.sampler == 0 && near(m.base.offset[0], 0.5f) && near(m.base.scale[1], 3) && near(m.base.rotation, 0.5f));
            CHECK(m.metallic == 1.0f && m.roughness == 1.0f);   // glTF defaults
        }
        CHECK(f.samplers.empty() || f.samplers[0].magFilter == 9728);
        Image im;
        CHECK(!f.images.empty() && decodeImage(f.images[0].bytes, f.images[0].mime, im, error) && im.width == 2 && im.rgba[4] == 0 && im.rgba[6] == 255);
    }
    // Which materials get rooms lit at night: opaque glazing without a light of its own, unless told not to.
    {
        ModelMaterial m;
        CHECK(!hasNightRooms(m));                    // no clear coat: not glazing
        m.clearcoat = 0.8f;
        CHECK(hasNightRooms(m));
        ModelMaterial matt = m, clear = m, glowing = m, pictured = m, dark = m;
        matt.clearcoatRoughness = 0.5f;
        clear.alpha = AlphaMode::Blend;
        glowing.emissive[1] = 0.2f;
        pictured.emissiveTex.image = 0;
        dark.dark = true;
        CHECK(!hasNightRooms(matt) && !hasNightRooms(clear) && !hasNightRooms(glowing) && !hasNightRooms(pictured) && !hasNightRooms(dark));
        glowing.emissiveStrength = 0.0f;             // Blender's way of writing no emission
        CHECK(hasNightRooms(glowing));

        GltfFile f;
        std::string error;
        std::vector<std::string> warnings;
        const std::string text = R"({"asset":{"version":"2.0"},"materials":[{"name":"Dark_Tint_Glass"},{"name":"Darkish"}]})";
        CHECK(readGltfMemory(std::vector<uint8_t>(text.begin(), text.end()), f, error, warnings) && f.materials.size() == 2);
        if (f.materials.size() == 2) CHECK(f.materials[0].dark && f.materials[0].tint && !f.materials[1].dark);
    }
    // What is skipped inside a good file, with a warning.
    {
        GltfFile f;
        std::string error;
        std::vector<std::string> warnings;
        CHECK(readGltfMemory(glb(json("", R"({"attributes":{"POSITION":0},"indices":4},{"attributes":{"POSITION":0},"mode":1},)" + good), b.bytes), f, error, warnings));
        CHECK(f.meshes.size() == 1 && f.meshes[0].size() == 2);
        CHECK(warnings.size() == 2 && warnings[0].find("index beyond") != std::string::npos && warnings[1].find("mode 1") != std::string::npos);
        warnings.clear();
        CHECK(readGltfMemory(glb(json(R"(,"extensionsUsed":["KHR_materials_transmission","KHR_materials_clearcoat"])", good), b.bytes), f, error, warnings));
        CHECK(warnings.size() == 1 && warnings[0].find("KHR_materials_transmission") != std::string::npos);
    }
    // What is refused.
    auto refused = [&](const std::vector<uint8_t>& bytes, const char* what) {
        GltfFile f;
        std::string error;
        std::vector<std::string> warnings;
        const bool ok = readGltfMemory(bytes, f, error, warnings);
        if (ok || error.find(what) == std::string::npos) std::printf("  expected '%s', got %s '%s'\n", what, ok ? "success" : "error", error.c_str());
        return !ok && error.find(what) != std::string::npos && f.nodes.empty();
    };
    const std::vector<uint8_t> ok = glb(json("", good), b.bytes);
    CHECK(refused(glb(json("", good), b.bytes, 1), "version 1"));
    CHECK(refused(glb(json("", good), b.bytes, 2, 0x12345678u), "JSON"));   // not a GLB: read as JSON, which it is not
    {
        std::vector<uint8_t> longer = ok;
        longer[12] = uint8_t(0xFC);   // JSON chunk length beyond the file
        longer[13] = 0xFF;
        CHECK(refused(longer, "beyond the file"));
        std::vector<uint8_t> cut(ok.begin(), ok.begin() + 40);
        CHECK(refused(cut, "GLB"));
        std::vector<uint8_t> odd = ok;
        odd[12] = uint8_t(odd[12] + 1);
        CHECK(refused(odd, "multiple of 4"));
    }
    {
        std::string beyond = json("", good);
        const size_t at = beyond.find("\"byteLength\":72");
        beyond.replace(at, 15, "\"byteLength\":60");   // the strided accessor now reads past its view
        CHECK(refused(glb(beyond, b.bytes), "beyond its bufferView"));
    }
    CHECK(refused(glb(json(R"(,"extensionsRequired":["KHR_draco_mesh_compression"])", good), b.bytes), "KHR_draco_mesh_compression"));
    CHECK(refused({'{', '"', 'a'}, "JSON line 1"));
    {
        // Small files that would fill the memory or the stack.
        auto text = [](const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); };
        auto claims = [&](const std::string& count, const std::string& attributes, const std::string& more, size_t objects) {
            std::string s = R"({"asset":{"version":"2.0"},"accessors":[{"componentType":5126,"type":"VEC3","count":)" + count +
                            R"(},{"componentType":5125,"type":"SCALAR","count":100000000}],"meshes":[{"primitives":[{"attributes":{)" + attributes + "}" + more + "}]}],\"nodes\":[";
            for (size_t i = 0; i < objects; ++i) s += std::string(i ? "," : "") + R"({"mesh":0})";
            return text(s + "]}");
        };
        CHECK(refused(claims("268435456", R"("POSITION":0)", "", 1), "more than 4M vertices"));
        CHECK(refused(claims("3", R"("POSITION":0)", R"(,"indices":1)", 1), "more than 4M vertices"));                  // flat normals
        CHECK(refused(claims("3", R"("POSITION":0,"NORMAL":0)", R"(,"indices":1)", 1), "more than 8M triangles"));
        CHECK(refused(claims("300000", R"("POSITION":0,"NORMAL":0)", "", 20), "for each object"));
        auto chain = [&](int deep) {
            std::string s = R"({"asset":{"version":"2.0"},"nodes":[)";
            for (int i = 0; i + 1 < deep; ++i) s += R"({"name":"n","children":[)" + std::to_string(i + 1) + "]},";
            return text(s + R"({"name":"n"}]})");
        };
        CHECK(refused(chain(20000), "deep") && refused(chain(257), "nested more than 256 deep"));
        GltfFile f;
        std::string error;
        std::vector<std::string> warnings;
        CHECK(readGltfMemory(chain(256), f, error, warnings) && f.nodes.size() == 256);
    }
    {
        // Buffers by URI: data: works, absolute paths and paths leaving the folder do not.
        const std::string head = R"({"asset":{"version":"2.0"},"nodes":[],"buffers":[{"byteLength":4,"uri":")";
        auto text = [](const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); };
        GltfFile f;
        std::string error;
        std::vector<std::string> warnings;
        CHECK(readGltfMemory(text(head + "data:application/octet-stream;base64,AAECAw==\"}]}"), f, error, warnings));
        CHECK(refused(text(head + "../x.bin\"}]}"), "leaves the file's folder"));
        CHECK(refused(text(head + "a/../../x.bin\"}]}"), "leaves the file's folder"));
        CHECK(refused(text(head + "/abs.bin\"}]}"), "absolute"));
        CHECK(refused(text(head + "C:/abs.bin\"}]}"), "absolute"));
        CHECK(refused(text(head + "https://example.com/x.bin\"}]}"), "absolute"));
    }
    // A .gltf with its .bin and its picture, in a folder whose name is not ASCII, one URI percent-encoded.
    {
        const std::filesystem::path dir = testDirectory("wx_test_models-José-ж");
        std::filesystem::create_directories(dir);
        auto write = [&](const std::string& name, const std::vector<uint8_t>& bytes) {
            std::ofstream(dir / fsPath(name), std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        };
        std::string j = json("", good);
        j.replace(j.find(R"({"byteLength":)"), 14, R"({"uri":"b%20in.bin","byteLength":)");
        const size_t im = j.find(R"({"bufferView":4,"mimeType":"image/png","name":"pic"})");
        j.replace(im, std::strlen(R"({"bufferView":4,"mimeType":"image/png","name":"pic"})"), R"({"uri":"pic.png"})");
        write("b in.bin", b.bytes);
        write("pic.png", png);
        write("model.gltf", std::vector<uint8_t>(j.begin(), j.end()));
        GltfFile f;
        std::string error;
        std::vector<std::string> warnings;
        const std::string path = utf8Path(dir / "model.gltf");
        CHECK(readGltf(path, f, error, warnings));
        if (!error.empty()) std::printf("  %s\n", error.c_str());
        CHECK(f.images.size() == 1 && f.images[0].bytes == png && f.images[0].mime == "image/png");
        CHECK(f.meshes.size() == 1 && f.meshes[0].size() == 2);
        CHECK(!readGltf(utf8Path(dir / "missing.glb"), f, error, warnings) && error == "cannot open");
        std::filesystem::remove_all(dir);
    }
    // Tangents: along +U, w (n x t) up the picture, that is against V, as Blender's exporter writes
    // them (a plane facing +z whose V grows downwards has w = 1); mirrored UVs turn w over.
    {
        GltfPrimitive p;
        p.pos = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
        p.nrm = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        p.uv0 = {0, 1, 1, 1, 1, 0, 0, 0};
        p.idx = {0, 1, 2, 0, 2, 3};
        generateTangents(p);
        CHECK(p.tan.size() == 16 && near(p.tan[0], 1) && near(p.tan[1], 0) && p.tan[3] == 1.0f);
        GltfPrimitive q = p;
        for (size_t i = 0; i < 4; ++i) q.uv0[i * 2] = 1 - q.uv0[i * 2];   // u mirrored
        generateTangents(q);
        CHECK(near(q.tan[0], -1) && q.tan[3] == -1.0f);
    }
    // The fixtures made with Blender: every factor exactly as authored.
    {
        const std::string dir = WX_FIXTURES_DIR;
        GltfFile f;
        std::string error;
        std::vector<std::string> warnings;
        CHECK(readGltf(dir + "/tri_basic.glb", f, error, warnings) && warnings.empty());
        CHECK(f.nodes.size() == 1 && f.meshes.size() == 1 && f.materials.size() == 1);
        if (f.materials.size() == 1) {
            const ModelMaterial& m = f.materials[0];
            CHECK(m.baseColor[0] == 0.5f && m.baseColor[1] == 0.25f && m.baseColor[2] == 0.125f && m.metallic == 0.0f && m.roughness == 0.75f && m.doubleSided);
        }
        CHECK(readGltf(dir + "/materials.glb", f, error, warnings) && warnings.empty());
        auto find = [&](const char* name) -> const ModelMaterial* {
            for (const ModelMaterial& m : f.materials)
                if (m.name == name) return &m;
            return nullptr;
        };
        const ModelMaterial *coat = find("Fixture_Clearcoat"), *glow = find("Fixture_Glow"), *blend = find("Fixture_Blend"), *mask = find("Fixture_Mask"),
                            *tint = find("tint_fixture"), *tex = find("Fixture_Textured");
        CHECK(coat && glow && blend && mask && tint && tex);
        if (coat) CHECK(coat->clearcoat == 0.8f && coat->clearcoatRoughness == 0.1f && coat->metallic == 0.5f);
        if (glow) CHECK(glow->emissiveStrength == 3.5f && glow->emissive[1] == 0.5f && glow->emissive[2] == 0.25f);
        if (blend) CHECK(blend->alpha == AlphaMode::Blend && blend->baseColor[3] == 0.55f);
        if (mask) CHECK(mask->alpha == AlphaMode::Mask && mask->alphaCutoff == 0.3f);
        if (tint) CHECK(tint->tint && tint->alpha == AlphaMode::Opaque);
        if (tex) {
            CHECK(tex->base.present() && tex->normal.present() && tex->normalScale == 0.5f);
            for (const TexRef* t : {&tex->base, &tex->normal}) {
                Image im;
                CHECK(t->present() && decodeImage(f.images[size_t(t->image)].bytes, f.images[size_t(t->image)].mime, im, error) && im.width == 16);
            }
        }
        CHECK(readGltf(dir + "/hierarchy.gltf", f, error, warnings) && warnings.empty());
        CHECK(f.images.size() == 1 && !f.images[0].bytes.empty());
        for (const GltfNode& n : f.nodes)
            if (n.name == "opt_lamp_p25") {
                // hierarchy (5, 0, -3) * arm (2, 1, 0) turned 90 degrees and twice as long in x * lamp (1, 0.5, 0)
                CHECK(near(n.world[12], 7.0f) && near(n.world[13], 1.5f) && near(n.world[14], -5.0f));
            }
    }
    // The SciFi tower, when its folder is linked into assets/models.
    {
        const std::string path = std::string(WX_ASSETS_DIR) + "/models/scifi-building/scifi_tower.glb";
        std::error_code ec;
        if (std::filesystem::exists(fsPath(path), ec)) {
            GltfFile f;
            std::string error;
            std::vector<std::string> warnings;
            CHECK(readGltf(path, f, error, warnings) && warnings.empty());
            CHECK(!f.meshes.empty() && !f.meshes[0].empty() && !f.materials.empty() && !f.images.empty());
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
            for (const auto& mesh : f.meshes)
                for (const GltfPrimitive& p : mesh)
                    for (size_t i = 0; i < p.pos.size(); ++i) {
                        lo[i % 3] = std::min(lo[i % 3], p.pos[i]);
                        hi[i % 3] = std::max(hi[i % 3], p.pos[i]);
                    }
            CHECK(std::fabs(lo[1]) < 0.05f && hi[1] > 40.0f);
            CHECK((hi[0] - lo[0]) > 20.0f && (hi[2] - lo[2]) > 20.0f);
            for (const ModelMaterial& m : f.materials) {
                if (m.name == "Glass_CurtainWall_HD") CHECK(m.clearcoat == 0.8f);
                if (m.name == "Accent_WarmLED") CHECK(m.emissiveStrength == 3.5f);
                if (m.name == "Glass_Balustrade") CHECK(m.alpha == AlphaMode::Blend && m.baseColor[3] == 0.55f);
                if (m.name == "scifi_glass_curtain") CHECK(m.clearcoat >= 0.8f);
                if (m.name == "scifi_cyan_trim") CHECK(m.emissiveStrength >= 1.5f);
            }
            for (const GltfImage& im : f.images) {
                Image decoded;
                CHECK(decodeImage(im.bytes, im.mime, decoded, error) && decoded.width >= 512 && decoded.height >= 512);
            }
            std::printf("scifi tower read: %zu meshes, %zu primitives, %zu materials, %zu pictures\n",
                        f.meshes.size(), f.meshes.empty() ? size_t(0) : f.meshes[0].size(),
                        f.materials.size(), f.images.size());
        } else {
            std::printf("(assets/models/scifi-building is not there: the tower is not checked)\n");
        }
    }
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all gltf tests passed\n");
    return 0;
}
