#include "model/model_catalog.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <new>
#include <numbers>
#include <set>
#include <thread>

#include "core/disk_cache.h"
#include "core/hash.h"
#include "core/jobs.h"
#include "core/paths.h"
#include "model/build_catalog.h"
#include "model/coarser.h"
#include "model/tangents.h"
#include "model/turn.h"

namespace wx::model {

namespace {

// Turns glTF's x over: model space has the site's handedness.
const float kFlip[16] = {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

void translation(const float m[16], float t[3]) {
    t[0] = m[12];
    t[1] = m[13];
    t[2] = m[14];
}
void translate(float m[16], const float t[3], float sign) {
    // m = T(sign * t) * m
    m[12] += sign * t[0];
    m[13] += sign * t[1];
    m[14] += sign * t[2];
}

bool subtreeHasMesh(const GltfFile& f, int node) {
    if (f.nodes[size_t(node)].mesh >= 0) return true;
    for (int c : f.nodes[size_t(node)].children)
        if (subtreeHasMesh(f, c)) return true;
    return false;
}

struct Builder {
    Builder(const GltfFile& file, const std::string& from, ModelCatalog& into, std::vector<std::string>& warn)
        : f(file), origin(from), cat(into), warnings(warn) {}
    const GltfFile& f;
    const std::string& origin;
    ModelCatalog& cat;
    std::vector<std::string>& warnings;
    int materialBase = 0, imageBase = 0, samplerBase = 0;

    void warn(const std::string& what) { warnings.push_back("models: " + origin + ": " + what); }

    void boxOfSubtree(int node, const float base[16], bool& any, float lo[3], float hi[3]) {
        const GltfNode& n = f.nodes[size_t(node)];
        float m[16];
        matMultiply(base, n.world, m);
        if (n.mesh >= 0)
            for (const GltfPrimitive& p : f.meshes[size_t(n.mesh)])
                for (size_t i = 0; i < p.vertexCount(); ++i) {
                    float q[3];
                    matPoint(m, &p.pos[i * 3], q);
                    for (int k = 0; k < 3; ++k) {
                        lo[k] = any ? std::min(lo[k], q[k]) : q[k];
                        hi[k] = any ? std::max(hi[k], q[k]) : q[k];
                    }
                    any = true;
                }
        for (int c : n.children) boxOfSubtree(c, base, any, lo, hi);
    }

    // A col_ object: the box round its mesh, or round the unit cube of an empty (Blender's cube empty).
    Box colliderBox(int node, const float base[16]) {
        Box b;
        bool any = false;
        float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
        boxOfSubtree(node, base, any, lo, hi);
        if (!any) {
            float m[16];
            matMultiply(base, f.nodes[size_t(node)].world, m);
            for (int corner = 0; corner < 8; ++corner) {
                const float p[3] = {corner & 1 ? 1.0f : -1.0f, corner & 2 ? 1.0f : -1.0f, corner & 4 ? 1.0f : -1.0f};
                float q[3];
                matPoint(m, p, q);
                for (int k = 0; k < 3; ++k) {
                    lo[k] = corner ? std::min(lo[k], q[k]) : q[k];
                    hi[k] = corner ? std::max(hi[k], q[k]) : q[k];
                }
            }
        }
        b.cx = 0.5f * (lo[0] + hi[0]);
        b.cz = 0.5f * (lo[2] + hi[2]);
        b.halfW = 0.5f * (hi[0] - lo[0]);
        b.halfD = 0.5f * (hi[2] - lo[2]);
        b.bottom = lo[1];
        b.top = hi[1];
        return b;
    }

    Socket socketAt(int node, const float base[16], const std::string& name) {
        float m[16];
        matMultiply(base, f.nodes[size_t(node)].world, m);
        Socket s;
        s.name = name;
        s.x = m[12];
        s.y = m[13];
        s.z = m[14];
        s.yaw = float(std::atan2(double(m[8]), double(m[10])));
        return s;
    }

    void addPrims(Model& model, int part, int meshIndex, const float m[16]) {
        float inv[16], nm[16];
        if (!matInvert(m, inv)) {
            warn("model '" + model.name + "': a mesh with a flat transform; skipped");
            return;
        }
        // Normal matrix: the inverse's transpose.
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) nm[c * 4 + r] = inv[r * 4 + c];
        const bool flipped = matDet3(m) < 0.0f;
        for (const GltfPrimitive& p : f.meshes[size_t(meshIndex)]) {
            ModelPrim q;
            const size_t n = p.vertexCount();
            q.pos.resize(n * 3);
            q.nrm.resize(n * 3);
            for (size_t i = 0; i < n; ++i) {
                matPoint(m, &p.pos[i * 3], &q.pos[i * 3]);
                float v[3];
                matVector(nm, &p.nrm[i * 3], v);
                const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                for (int k = 0; k < 3; ++k) q.nrm[i * 3 + size_t(k)] = len > 1e-20f ? v[k] / len : (k == 1 ? 1.0f : 0.0f);
            }
            if (p.tan.size() == n * 4) {
                q.tan.resize(n * 4);
                for (size_t i = 0; i < n; ++i) {
                    float v[3];
                    matVector(m, &p.tan[i * 4], v);
                    const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                    for (int k = 0; k < 3; ++k) q.tan[i * 4 + size_t(k)] = len > 1e-20f ? v[k] / len : (k == 0 ? 1.0f : 0.0f);
                    q.tan[i * 4 + 3] = (p.tan[i * 4 + 3] < 0 ? -1.0f : 1.0f) * (flipped ? -1.0f : 1.0f);
                }
            }
            q.uv0 = p.uv0;
            q.uv1 = p.uv1;
            q.col = p.col;
            q.idx = p.idx;
            if (flipped)
                for (size_t t = 0; t + 2 < q.idx.size(); t += 3) std::swap(q.idx[t + 1], q.idx[t + 2]);
            q.material = p.material >= 0 ? p.material + materialBase : -1;
            if (q.tan.empty() && q.material >= 0 && cat.materials[size_t(q.material)].normal.present() && !q.uv0.empty()) {
                GltfPrimitive g;
                g.pos = q.pos;
                g.nrm = q.nrm;
                g.uv0 = q.uv0;
                g.idx = q.idx;
                generateTangents(g);
                q.tan = std::move(g.tan);
            }
            model.parts[size_t(part)].prims.push_back(int(model.prims.size()));
            model.prims.push_back(std::move(q));
        }
    }

    // The scope of what stands in a part.
    static std::string scopeInside(const ModelPart& p) {
        if (p.parent < 0) return std::string();
        const std::string own = p.group.empty() ? p.name : p.group + "-" + p.name;
        return p.scope.empty() ? own : p.scope + "/" + own;
    }

    // `paired`: a plain child with a coarser version beside it, or that version.
    void walk(Model& model, int node, int part, const float base[16], bool isRoot, bool paired) {
        const GltfNode& n = f.nodes[size_t(node)];
        const std::string norm = normName(n.name);
        const NameTag tag = parseNameTag(norm);
        if (!isRoot) {
            if (tag.role == NameTag::Role::Ignored || ((n.camera || n.light) && n.mesh < 0)) return;
            if (tag.role == NameTag::Role::Collider) {
                model.colliders.push_back(colliderBox(node, base));
                return;
            }
            if (tag.role == NameTag::Role::Socket) {
                model.sockets.push_back(socketAt(node, base, tag.base));
                return;
            }
            if (tag.role == NameTag::Role::Ref || tag.role == NameTag::Role::Prefab) {
                warn("'" + n.name + "' inside model '" + model.name + "': references and prefabs belong to a pf_ empty; ignored");
                return;
            }
            if (tag.kind != PartKind::Always || tag.lod > 0 || paired) {
                const ModelPart in = model.parts[size_t(part)];
                const bool named = tag.kind != PartKind::Always || paired;
                if (!named && tag.base != in.name) {
                    warn("'" + n.name + "' in model '" + model.name + "' is a coarser version of no object beside it; ignored");
                    return;
                }
                ModelPart p;
                if (!named || (tag.lod > 0 && tag.kind == in.kind && tag.group == in.group && tag.base == in.name)) {
                    p = in;   // a coarser version of the part it is in: drawn or not as that one is
                    p.prims.clear();
                } else {
                    p.name = tag.base;
                    p.parent = part;
                    p.scope = scopeInside(in);
                    p.kind = tag.kind;
                    p.group = tag.group;
                    p.chancePermille = tag.kind == PartKind::Optional ? tag.chancePermille : 1000;
                    p.weight = tag.weight;
                }
                p.lod = std::max(tag.lod, in.lod);
                part = int(model.parts.size());
                model.parts.push_back(p);
                model.lodCount = std::max(model.lodCount, p.lod + 1);
            }
        }
        if (n.mesh >= 0) {
            float m[16];
            matMultiply(base, n.world, m);
            addPrims(model, part, n.mesh, m);
        }
        // Plain children that come in several levels of detail: `window` and `window_lod1`.
        std::map<std::string, int> levels;   // 1: the full one is there, 2: a coarser one is
        auto plain = [&](int c, NameTag& tag) {
            tag = parseNameTag(normName(f.nodes[size_t(c)].name));
            return tag.role == NameTag::Role::Plain && tag.kind == PartKind::Always && !tag.base.empty();
        };
        NameTag tagOf;
        for (int c : n.children)
            if (plain(c, tagOf)) levels[tagOf.base] |= tagOf.lod > 0 ? 2 : 1;
        for (int c : n.children) walk(model, c, part, base, false, plain(c, tagOf) && levels[tagOf.base] == 3);
    }

    // Builds a model from a node and its subtree; `base` takes the file's world space to model space, and
    // `object` is the name that its coarser versions go by (<object>_lod1).
    bool buildModel(Model& model, int node, const float base[16], const std::string& object) {
        ModelPart body;
        body.name = object;
        body.kind = PartKind::Always;
        body.chancePermille = 1000;
        model.parts.push_back(body);
        walk(model, node, 0, base, true, false);
        bool any = false;
        for (const ModelPart& part : model.parts) {
            if (part.lod != 0) continue;
            for (int pi : part.prims) {
                const std::vector<float>& pos = model.prims[size_t(pi)].pos;
                for (size_t i = 0; i < pos.size(); i += 3) {
                    for (int k = 0; k < 3; ++k) {
                        model.lo[k] = any ? std::min(model.lo[k], pos[i + size_t(k)]) : pos[i + size_t(k)];
                        model.hi[k] = any ? std::max(model.hi[k], pos[i + size_t(k)]) : pos[i + size_t(k)];
                    }
                    any = true;
                }
            }
        }
        if (!any) {
            warn("model '" + model.name + "' has no triangle at full detail; skipped");
            return false;
        }
        if (model.ofPrefab) model.family = model.name;
        else splitVariant(model.name, model.family, model.variant);
        model.file = origin;
        return true;
    }

    // A pf_ empty: its children are references (ref_), models of their own (meshes), colliders and sockets.
    void buildPrefab(int node, const std::string& name) {
        const GltfNode& p = f.nodes[size_t(node)];
        float inv[16];
        if (!matInvert(p.world, inv)) {
            warn("prefab '" + name + "' has a flat transform; skipped");
            return;
        }
        float pre[16];   // file world -> prefab space (turned over like model space)
        matMultiply(kFlip, inv, pre);
        Prefab pf;
        pf.name = name;
        pf.origin = origin;
        pf.use = Use::Preview;
        pf.fitFootprint = false;
        pf.scaleMin = pf.scaleMax = 1.0f;
        std::map<std::string, int> meshes;   // how many of its own meshes go by each name
        for (int c : p.children) {
            const GltfNode& n = f.nodes[size_t(c)];
            const NameTag tag = parseNameTag(normName(n.name));
            if (tag.role == NameTag::Role::Ignored || ((n.camera || n.light) && n.mesh < 0)) continue;
            float rel[16];
            matMultiply(pre, n.world, rel);   // child space -> prefab space
            if (tag.role == NameTag::Role::Collider) {
                pf.colliders.push_back(colliderBox(c, pre));
                pf.collideAuto = false;
                continue;
            }
            if (tag.role == NameTag::Role::Socket) {
                pf.sockets.push_back(socketAt(c, pre, tag.base));
                continue;
            }
            PrefabRef r;
            r.kind = tag.kind;
            r.group = tag.group;
            r.chancePermille = tag.kind == PartKind::Optional ? tag.chancePermille : 1000;
            r.weight = tag.weight;
            if (tag.role == NameTag::Role::Ref) {
                // The child's frame, turned over like everything else: mirror, scale, yaw, place.
                float local[16];
                matMultiply(rel, kFlip, local);
                const float det = matDet3(local);
                r.mirrorX = det < 0.0f;
                if (r.mirrorX)
                    for (int k = 0; k < 3; ++k) local[k] = -local[k];
                r.scale = float(std::cbrt(std::fabs(double(det))));
                if (r.scale <= 0.0f) {
                    warn("reference '" + n.name + "' has a flat transform; skipped");
                    continue;
                }
                const float sy = std::sqrt(local[4] * local[4] + local[5] * local[5] + local[6] * local[6]);
                if (std::fabs(local[5] / r.scale - 1.0f) > 1e-3f || std::fabs(sy / r.scale - 1.0f) > 1e-3f)
                    warn("reference '" + n.name + "' is tilted or scaled unevenly; only its turn about the vertical and its mean scale are kept");
                r.yaw = float(std::atan2(double(local[8]), double(local[10])));
                r.at[0] = local[12];
                r.at[1] = local[13];
                r.at[2] = local[14];
                r.model = tag.base;
                pf.refs.push_back(r);
                continue;
            }
            if (tag.role == NameTag::Role::Prefab) {
                warn("prefab '" + n.name + "' inside prefab '" + name + "': refer to it with ref_pf_...; ignored");
                continue;
            }
            if (!subtreeHasMesh(f, c)) continue;
            if (tag.lod > 0) {
                warn("'" + n.name + "' in prefab '" + name + "': levels of detail are read on models and their children only; ignored");
                continue;
            }
            // A mesh of the prefab, placed where it stands: a model that only this prefab shows, so that its
            // name may be used again elsewhere (`post` and its duplicate `post.001`, or the `post` of another).
            float t[3];
            translation(rel, t);
            float base[16];
            std::memcpy(base, pre, sizeof base);
            translate(base, t, -1.0f);
            Model m;
            const std::string object = tag.base.empty() ? "mesh" : tag.base;
            const int before = meshes[object]++;
            m.name = name + "/" + object + (before > 0 ? "~" + std::to_string(before + 1) : std::string());
            m.ofPrefab = true;
            if (!buildModel(m, c, base, object)) continue;
            r.model = m.name;
            r.exact = true;
            r.at[0] = t[0];
            r.at[1] = t[1];
            r.at[2] = t[2];
            models_.push_back(std::move(m));
            pf.refs.push_back(r);
        }
        if (pf.refs.empty()) {
            warn("prefab '" + name + "' has no reference and no model; skipped");
            return;
        }
        prefabs_.push_back(std::move(pf));
    }

    void run() {
        materialBase = int(cat.materials.size());
        imageBase = int(cat.images.size());
        samplerBase = int(cat.samplers.size());
        for (ModelMaterial m : f.materials) {
            for (TexRef* t : {&m.base, &m.metalRough, &m.normal, &m.occlusion, &m.emissiveTex}) {
                if (t->image >= 0) t->image += imageBase;
                if (t->sampler >= 0) t->sampler += samplerBase;
            }
            cat.materials.push_back(std::move(m));
        }
        for (const GltfImage& im : f.images) {
            cat.images.push_back(im);
            cat.images.back().digest = checksum(im.bytes.data(), im.bytes.size());
        }
        for (const GltfSampler& s : f.samplers) cat.samplers.push_back(s);

        std::vector<Model> lods;
        for (int root : f.roots) {
            const GltfNode& n = f.nodes[size_t(root)];
            std::string norm = normName(n.name);
            const NameTag tag = parseNameTag(norm);
            if (tag.role == NameTag::Role::Ignored || ((n.camera || n.light) && n.mesh < 0)) continue;
            if (!norm.empty() && losesCharacters(n.name))
                warn("'" + n.name + "' is read as '" + norm + "': names keep only letters a to z, digits, '_' and '-'");
            if (tag.role == NameTag::Role::Prefab) {
                buildPrefab(root, tag.base);
                continue;
            }
            if (!subtreeHasMesh(f, root)) continue;
            if (tag.role != NameTag::Role::Plain || tag.kind != PartKind::Always) {
                warn("'" + n.name + "': prefixes mean nothing on a top-level object; read as a plain model");
            }
            if (norm.empty()) {
                // No usable name: the file's.
                norm = normName(utf8Path(fsPath(origin).stem()));
                if (norm.empty()) {
                    warn("object '" + n.name + "' has no usable name, nor has the file; skipped");
                    continue;
                }
                if (unnamed_++ > 0) norm += "_" + std::to_string(unnamed_);
                warn("object '" + n.name + "' has no usable name (letters a to z, digits, '_' and '-'); read as '" + norm + "'");
            }
            float base[16];
            std::memcpy(base, kFlip, sizeof base);
            float t[3], ft[3];
            translation(n.world, t);
            matVector(kFlip, t, ft);
            translate(base, ft, -1.0f);   // the object's origin at the model's origin; its turn and scale kept
            Model m;
            m.name = tag.lod > 0 && tag.role == NameTag::Role::Plain && tag.kind == PartKind::Always ? tag.base : norm;
            if (!buildModel(m, root, base, m.name)) continue;
            if (tag.lod > 0 && m.name == tag.base) {
                for (ModelPart& part : m.parts) part.lod = std::max(part.lod, tag.lod);
                m.lodCount = tag.lod + 1;
                lods.push_back(std::move(m));
            } else {
                models_.push_back(std::move(m));
            }
        }
        for (Model& lod : lods) {
            Model* target = nullptr;
            for (Model& m : models_)
                if (m.name == lod.name) target = &m;
            if (!target) {
                warn("'" + lod.name + "_lod" + std::to_string(lod.lodCount - 1) + "' has no model '" + lod.name + "' beside it; skipped");
                continue;
            }
            const int primBase = int(target->prims.size()), partBase = int(target->parts.size());
            for (ModelPrim& p : lod.prims) target->prims.push_back(std::move(p));
            for (ModelPart part : lod.parts) {
                for (int& pi : part.prims) pi += primBase;
                if (part.parent >= 0) part.parent += partBase;
                target->parts.push_back(std::move(part));
            }
            target->lodCount = std::max(target->lodCount, lod.lodCount);
        }
        for (Model& m : models_) {
            m.autoColliders = autoColliders(m, cat.materials);
            addCoarserLevels(m);
            if (cat.modelIndex(m.name) >= 0) {
                warn("model '" + m.name + "' already comes from " + cat.find(m.name)->file + "; this one is skipped");
                continue;
            }
            cat.models.push_back(std::move(m));
        }
        for (Prefab& p : prefabs_) cat.prefabs.push_back(std::move(p));
    }

    std::vector<Model> models_;
    std::vector<Prefab> prefabs_;
    int unnamed_ = 0;   // top-level objects without a usable name so far
};

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

void scanFolder(const std::filesystem::path& dir, const std::string& rel, int depth, std::set<std::string>& visited,
                std::vector<std::pair<std::string, std::string>>& files, std::vector<std::string>& warnings) {
    std::error_code ec;
    const std::filesystem::path canon = std::filesystem::canonical(dir, ec);
    if (ec) return;
    if (!visited.insert(utf8Path(canon)).second) {
        warnings.push_back("models: " + (rel.empty() ? std::string(".") : rel) + ": folder already read (a link loops); skipped");
        return;
    }
    if (depth > 8) {
        warnings.push_back("models: " + rel + ": deeper than 8 folders; skipped");
        return;
    }
    std::vector<std::pair<std::string, bool>> entries;   // name, is folder
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        const bool isDir = it->is_directory(e2);
        const bool isFile = !isDir && it->is_regular_file(e2);
        if (isDir || isFile) entries.emplace_back(utf8Path(it->path().filename()), isDir);
    }
    std::sort(entries.begin(), entries.end());
    for (const auto& [name, isDir] : entries) {
        const std::string childRel = rel.empty() ? name : rel + "/" + name;
        if (isDir) {
            if (name.empty() || name[0] == '.' || name[0] == '_') continue;
            scanFolder(dir / fsPath(name), childRel, depth + 1, visited, files, warnings);
            continue;
        }
        const std::string ext = lower(utf8Path(fsPath(name).extension()));
        if (ext == ".glb" || ext == ".gltf" || ext == ".wxprefab") files.emplace_back(childRel, utf8Path(dir / fsPath(name)));
    }
}

void resolveBuildUse(ModelCatalog& cat, Prefab& p, bool& keep) {
    if (p.use != Use::Build) return;
    if (p.buildId < 0) p.buildId = buildIdForSlug(p.buildSlug);
    const build::PrefabDesc* desc = p.buildId >= 0 ? build::getPrefab(uint16_t(p.buildId)) : nullptr;
    if (!desc) {
        cat.warnings.push_back("models: prefab '" + p.name + "' (" + p.origin + "): no construction piece '" +
                               (p.buildSlug.empty() ? std::to_string(p.buildId) : p.buildSlug) + "'; dropped");
        keep = false;
        return;
    }
    // Everything it may show must stay within the piece's box (10% to spare).
    for (const PrefabRef& r : p.refs) {
        double c = 1, s = 0;
        cosSin(r.yaw, c, s);
        for (int mi : cat.candidates(r)) {
            const Model& m = cat.models[size_t(mi)];
            for (int corner = 0; corner < 8; ++corner) {
                double x = corner & 1 ? m.hi[0] : m.lo[0];
                const double y = corner & 2 ? m.hi[1] : m.lo[1];
                const double z = corner & 4 ? m.hi[2] : m.lo[2];
                if (r.mirrorX) x = -x;
                const double px = r.at[0] + r.scale * (c * x + s * z), pz = r.at[2] + r.scale * (-s * x + c * z), py = r.at[1] + r.scale * y;
                if (std::fabs(px) > desc->halfW * 1.1 || std::fabs(pz) > desc->halfD * 1.1 || py > desc->height * 1.1) {
                    char buf[200];
                    std::snprintf(buf, sizeof buf, "models: prefab '%s' (%s): model '%s' reaches beyond the %s piece (%.1f x %.1f x %.1f m); dropped",
                                  p.name.c_str(), p.origin.c_str(), m.name.c_str(), desc->name, 2.0 * desc->halfW, 2.0 * desc->halfD, double(desc->height));
                    cat.warnings.push_back(buf);
                    keep = false;
                    return;
                }
            }
        }
    }
}

constexpr size_t kMaxPrefabParts = 4096;   // once its nested prefabs are in

// Fills `out` with the references, boxes and sockets of a prefab; a reference to another prefab
// ("pf_<name>") becomes a nest, and that prefab's own references, boxes and sockets are placed in it.
bool flattenPrefab(const ModelCatalog& cat, const Prefab& p, Prefab& out, int depth, std::string& error) {
    if (depth > 4) {
        error = "prefabs nested more than 4 deep";
        return false;
    }
    for (size_t slot = 0; slot < p.refs.size(); ++slot) {
        const PrefabRef& r = p.refs[slot];
        if (r.model.rfind("pf_", 0) != 0) {
            out.refs.push_back(r);
            out.refs.back().slot = int(slot);
            continue;
        }
        const Prefab* inner = cat.prefab(r.model.substr(3));
        if (!inner) {
            error = "no prefab '" + r.model.substr(3) + "'";
            return false;
        }
        Prefab in;
        if (!flattenPrefab(cat, *inner, in, depth + 1, error)) return false;
        double c = 1, s = 0;
        cosSin(r.yaw, c, s);
        auto place = [&](double x, double y, double z, double to[3]) {
            if (r.mirrorX) x = -x;
            to[0] = r.at[0] + r.scale * (c * x + s * z);
            to[1] = r.at[1] + r.scale * y;
            to[2] = r.at[2] + r.scale * (-s * x + c * z);
        };
        auto placeAll = [&](std::vector<Box>& boxes, std::vector<Socket>& sockets) {
            for (Box& b : boxes) {
                double lo[2] = {1e30, 1e30}, hi[2] = {-1e30, -1e30};
                for (int corner = 0; corner < 4; ++corner) {
                    double q[3];
                    place(b.cx + (corner & 1 ? b.halfW : -b.halfW), 0.0, b.cz + (corner & 2 ? b.halfD : -b.halfD), q);
                    lo[0] = std::min(lo[0], q[0]);
                    hi[0] = std::max(hi[0], q[0]);
                    lo[1] = std::min(lo[1], q[2]);
                    hi[1] = std::max(hi[1], q[2]);
                }
                b = {float(0.5 * (lo[0] + hi[0])), float(0.5 * (lo[1] + hi[1])), r.at[1] + r.scale * b.bottom, r.at[1] + r.scale * b.top,
                     float(0.5 * (hi[0] - lo[0])), float(0.5 * (hi[1] - lo[1]))};
            }
            for (Socket& k : sockets) {
                double q[3];
                place(k.x, k.y, k.z, q);
                k.x = float(q[0]);
                k.y = float(q[1]);
                k.z = float(q[2]);
                k.yaw = r.yaw + (r.mirrorX ? -k.yaw : k.yaw);
            }
        };
        const int self = int(out.nests.size());
        PrefabNest nest;
        nest.name = r.model;
        nest.slot = int(slot);
        nest.kind = r.kind;
        nest.group = r.group;
        nest.chancePermille = r.chancePermille;
        nest.weight = r.weight;
        nest.colliders = std::move(in.colliders);
        nest.sockets = std::move(in.sockets);
        placeAll(nest.colliders, nest.sockets);
        out.nests.push_back(std::move(nest));
        for (PrefabNest& n : in.nests) {
            n.parent = n.parent < 0 ? self : n.parent + self + 1;
            placeAll(n.colliders, n.sockets);
            out.nests.push_back(std::move(n));
        }
        for (PrefabRef q : in.refs) {
            double at[3];
            place(q.at[0], q.at[1], q.at[2], at);
            for (int k = 0; k < 3; ++k) q.at[k] = float(at[k]);
            q.yaw = r.yaw + (r.mirrorX ? -q.yaw : q.yaw);
            q.scale *= r.scale;
            q.mirrorX = q.mirrorX != r.mirrorX;
            q.nest = q.nest < 0 ? self : q.nest + self + 1;
            out.refs.push_back(q);
        }
        if (out.refs.size() > kMaxPrefabParts) {
            error = "more than " + std::to_string(kMaxPrefabParts) + " parts with its nested prefabs";
            return false;
        }
    }
    out.colliders = p.colliders;
    out.sockets = p.sockets;
    return true;
}

// Reads one file into a catalogue of its own.
void readPart(const std::string& rel, const std::string& full, ModelCatalog& part) {
    if (lower(utf8Path(fsPath(full).extension())) == ".wxprefab") {
        std::vector<uint8_t> bytes;
        std::string error;
        if (!readWholeFile(full, bytes, error, size_t(4) << 20)) {
            part.warnings.push_back("models: " + rel + ": " + error + "; skipped");
            return;
        }
        std::vector<std::string> warnings;
        parsePrefabText(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), rel, part.prefabs, warnings);
        for (const std::string& w : warnings) part.warnings.push_back("models: " + w);
        return;
    }
    GltfFile file;
    std::string error;
    std::vector<std::string> warnings;
    if (!readGltf(full, file, error, warnings)) {
        part.warnings.push_back("models: " + rel + ": " + error + "; skipped");
        return;
    }
    for (const std::string& w : warnings) part.warnings.push_back("models: " + rel + ": " + w);
    buildModels(file, rel, part, part.warnings);
}

// Adds what one file holds after what is already there. Of two models of the same name, the first stays.
void append(ModelCatalog&& part, ModelCatalog& into) {
    const int materials = int(into.materials.size()), images = int(into.images.size()), samplers = int(into.samplers.size());
    for (ModelMaterial& m : part.materials) {
        for (TexRef* t : {&m.base, &m.metalRough, &m.normal, &m.occlusion, &m.emissiveTex}) {
            if (t->image >= 0) t->image += images;
            if (t->sampler >= 0) t->sampler += samplers;
        }
        into.materials.push_back(std::move(m));
    }
    std::move(part.images.begin(), part.images.end(), std::back_inserter(into.images));
    std::move(part.samplers.begin(), part.samplers.end(), std::back_inserter(into.samplers));
    std::move(part.warnings.begin(), part.warnings.end(), std::back_inserter(into.warnings));
    for (Model& m : part.models) {
        if (const Model* first = into.find(m.name)) {
            into.warnings.push_back("models: " + m.file + ": model '" + m.name + "' already comes from " + first->file + "; this one is skipped");
            continue;
        }
        for (ModelPrim& p : m.prims)
            if (p.material >= 0) p.material += materials;
        into.models.push_back(std::move(m));
    }
    std::move(part.prefabs.begin(), part.prefabs.end(), std::back_inserter(into.prefabs));
}

// The fingerprint of the catalogue: see ModelCatalog::fingerprint.
uint64_t fingerprintOf(const ModelCatalog& cat) {
    uint64_t h = 0x4D4F44454C53ull;
    auto add = [&](uint64_t v) { h = hashCombine(h, v); };
    auto centi = [&](float v) { add(uint64_t(std::llround(double(v) * 100.0))); };
    auto boxes = [&](const std::vector<Box>& list) {
        add(list.size());
        for (const Box& b : list)
            for (float v : {b.cx, b.cz, b.bottom, b.top, b.halfW, b.halfD}) centi(v);
    };
    for (const Model& m : cat.models) {
        add(nameHash(m.name));
        add(nameHash(m.variant));
        for (int k = 0; k < 3; ++k) {
            centi(m.lo[k]);
            centi(m.hi[k]);
        }
        add(m.parts.size());
        for (const ModelPart& p : m.parts) {
            size_t indices = 0;
            for (int pi : p.prims) indices += m.prims[size_t(pi)].idx.size();
            h = hashCombine(h, nameHash(p.name), nameHash(p.scope), nameHash(p.group), uint64_t(p.parent), uint64_t(p.kind), uint64_t(p.chancePermille),
                            uint64_t(p.weight), uint64_t(p.lod), uint64_t(indices));
        }
        boxes(m.colliders);
        boxes(m.autoColliders);
        add(m.sockets.size());
        for (const Socket& k : m.sockets) {
            add(nameHash(k.name));
            for (float v : {k.x, k.y, k.z, k.yaw}) centi(v);
        }
    }
    for (const Prefab& p : cat.prefabs) {
        uint64_t t = 0xcbf29ce484222325ull;
        for (char c : formatPrefab(p)) t = (t ^ uint8_t(c)) * 0x100000001b3ull;
        add(t);
    }
    return h;
}

}  // namespace

size_t Model::vertexCount() const {
    size_t n = 0;
    for (const ModelPrim& p : prims) n += p.pos.size() / 3;
    return n;
}

const Model* ModelCatalog::find(std::string_view name) const {
    const int i = modelIndex(name);
    return i >= 0 ? &models[size_t(i)] : nullptr;
}

int ModelCatalog::modelIndex(std::string_view name) const {
    for (size_t i = 0; i < models.size(); ++i)
        if (models[i].name == name) return int(i);
    return -1;
}

std::vector<int> ModelCatalog::family(std::string_view fam) const {
    std::vector<int> out;
    for (size_t i = 0; i < models.size(); ++i)
        if (models[i].family == fam) out.push_back(int(i));
    std::sort(out.begin(), out.end(), [&](int a, int b) { return models[size_t(a)].name < models[size_t(b)].name; });
    return out;
}

const Prefab* ModelCatalog::prefab(std::string_view name) const {
    const int i = prefabIndex(name);
    return i >= 0 ? &prefabs[size_t(i)] : nullptr;
}

int ModelCatalog::prefabIndex(std::string_view name) const {
    for (size_t i = 0; i < prefabs.size(); ++i)
        if (prefabs[i].name == name) return int(i);
    return -1;
}

std::vector<int> ModelCatalog::candidates(const PrefabRef& ref) const {
    const int named = modelIndex(ref.model);
    if (ref.exact) return named >= 0 ? std::vector<int>{named} : std::vector<int>{};
    if (named >= 0 && !models[size_t(named)].variant.empty()) return {named};
    return family(ref.model);
}

void buildModels(const GltfFile& file, const std::string& origin, ModelCatalog& into, std::vector<std::string>& warnings) {
    Builder b(file, origin, into, warnings);
    b.run();
}

void finishCatalog(ModelCatalog& cat) {
    std::stable_sort(cat.models.begin(), cat.models.end(), [](const Model& a, const Model& b) { return a.name < b.name; });
    // Explicit prefabs: the first of a name wins.
    std::vector<Prefab> explicitOnes;
    for (Prefab& p : cat.prefabs) {
        bool dup = false;
        for (const Prefab& q : explicitOnes) dup = dup || q.name == p.name;
        if (dup) {
            cat.warnings.push_back("models: prefab '" + p.name + "' (" + p.origin + ") is defined before; this one is skipped");
            continue;
        }
        explicitOnes.push_back(std::move(p));
    }
    cat.prefabs = std::move(explicitOnes);
    // Implicit prefabs: every model on its own, and as a city building when its name holds an era.
    std::vector<Prefab> implicitOnes;
    for (const Model& m : cat.models) {
        if (m.ofPrefab || m.name.rfind("pf_", 0) == 0) continue;
        Prefab preview;
        preview.name = m.name;
        preview.use = Use::Preview;
        preview.fitFootprint = false;
        preview.scaleMin = preview.scaleMax = 1.0f;
        preview.implicit = true;
        preview.origin = m.file;
        PrefabRef r;
        r.model = m.name;
        r.exact = true;
        preview.refs.push_back(r);
        if (!cat.prefab(preview.name)) implicitOnes.push_back(preview);
        if (const int era = implicitCityEra(m.name)) {
            Prefab city = preview;
            city.name = "city:" + m.name;
            city.use = Use::City;
            city.eraMask = uint8_t(1u << era);
            city.fitFootprint = true;
            city.scaleMin = 0.8f;
            city.scaleMax = 1.25f;
            city.hRelMin = 0.6f;
            city.hRelMax = 1.6f;
            city.sharePermille = 250;
            city.weight = 1;
            city.facingGate = true;
            city.collideAuto = true;
            if (!cat.prefab(city.name)) implicitOnes.push_back(city);
        }
    }
    for (Prefab& p : implicitOnes) cat.prefabs.push_back(std::move(p));
    std::stable_sort(cat.prefabs.begin(), cat.prefabs.end(), [](const Prefab& a, const Prefab& b) { return a.name < b.name; });
    // References to other prefabs placed in, then every reference must find a model.
    std::vector<Prefab> flat;
    for (const Prefab& p : cat.prefabs) {
        Prefab q = p;
        q.refs.clear();
        q.colliders.clear();
        q.sockets.clear();
        std::string error;
        if (!flattenPrefab(cat, p, q, 0, error)) {
            cat.warnings.push_back("models: prefab '" + p.name + "' (" + p.origin + "): " + error + "; dropped");
            continue;
        }
        bool ok = true;
        for (const PrefabRef& r : q.refs)
            if (cat.candidates(r).empty()) {
                cat.warnings.push_back("models: prefab '" + p.name + "' (" + p.origin + "): no model '" + r.model + "'; dropped");
                ok = false;
                break;
            }
        if (ok) flat.push_back(std::move(q));
    }
    std::vector<Prefab> kept;
    for (Prefab& p : flat) {
        bool keep = true;
        resolveBuildUse(cat, p, keep);
        if (p.use == Use::City && p.eraMask == 0) {
            cat.warnings.push_back("models: prefab '" + p.name + "' (" + p.origin + "): 'use city' names no era; dropped");
            keep = false;
        }
        if (keep) kept.push_back(std::move(p));
    }
    cat.prefabs = std::move(kept);
    cat.fingerprint = fingerprintOf(cat);
}

ModelCatalog loadModelCatalog(const std::string& modelsDir, const std::vector<std::string>& extraFiles) {
    ModelCatalog cat;
    std::vector<std::pair<std::string, std::string>> files;   // relative name, full path
    std::vector<std::pair<std::string, std::string>> all;     // the extra files first: asked for by name, theirs win
    for (const std::string& extra : extraFiles) all.emplace_back(extra, extra);
    std::error_code ec;
    if (!modelsDir.empty() && std::filesystem::is_directory(fsPath(modelsDir), ec)) {
        std::set<std::string> visited;
        scanFolder(fsPath(modelsDir), "", 0, visited, files, cat.warnings);
        std::sort(files.begin(), files.end());
    }
    for (const auto& file : files) {
        bool given = false;     // also found in the folder: read once
        for (const std::string& extra : extraFiles) given = given || std::filesystem::equivalent(fsPath(extra), fsPath(file.second), ec);
        if (!given) all.push_back(file);
    }
    // Each file on its own, several at a time, then put together in their order: the result does not depend
    // on which was read first.
    std::vector<ModelCatalog> parts(all.size());
    {
        const size_t threads = std::min<size_t>(all.size(), std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
        JobSystem readers{unsigned(threads)};   // its end waits for them all
        for (size_t i = 0; i < all.size(); ++i)
            readers.submit([&parts, &all, i] {
                const auto& [rel, full] = all[i];
                try {
                    readPart(rel, full, parts[i]);
                } catch (const std::bad_alloc&) {
                    parts[i] = ModelCatalog();
                    parts[i].warnings.push_back("models: " + rel + ": not enough memory to read it; skipped");
                }
            });
    }
    for (ModelCatalog& part : parts) append(std::move(part), cat);
    finishCatalog(cat);
    return cat;
}

std::string describeCatalog(const ModelCatalog& cat, bool details) {
    std::string s;
    char buf[512];
    size_t vertices = 0;
    for (const Model& m : cat.models) vertices += m.vertexCount();
    std::snprintf(buf, sizeof buf, "models: %zu models, %zu prefabs, %zu materials, %zu images, %zu vertices, fingerprint %016llx\n", cat.models.size(),
                  cat.prefabs.size(), cat.materials.size(), cat.images.size(), vertices, (unsigned long long)cat.fingerprint);
    s += buf;
    if (!details) return s;
    for (const Model& m : cat.models) {
        std::snprintf(buf, sizeof buf, "model %s  family %s variant '%s'  file %s\n  bounds x %.2f..%.2f  y %.2f..%.2f  z %.2f..%.2f  %zu prims, %zu vertices, %d lod\n",
                      m.name.c_str(), m.family.c_str(), m.variant.c_str(), m.file.c_str(), double(m.lo[0]), double(m.hi[0]), double(m.lo[1]), double(m.hi[1]),
                      double(m.lo[2]), double(m.hi[2]), m.prims.size(), m.vertexCount(), m.lodCount);
        s += buf;
        for (const ModelPart& part : m.parts) {
            const char* kind = part.kind == PartKind::Always ? "always" : part.kind == PartKind::Optional ? "optional" : "one-of";
            std::snprintf(buf, sizeof buf, "  part %-20s %-8s", part.name.c_str(), kind);
            s += buf;
            if (part.kind == PartKind::Optional) s += " " + std::to_string(part.chancePermille) + "/1000";
            if (part.kind == PartKind::OneOf) s += " group " + part.group + " weight " + std::to_string(part.weight);
            if (!part.scope.empty()) s += " in " + part.scope;
            if (part.lod) s += " lod " + std::to_string(part.lod);
            s += " prims";
            for (int pi : part.prims) {
                const ModelPrim& p = m.prims[size_t(pi)];
                std::snprintf(buf, sizeof buf, " [%zu tri, %s%s]", p.idx.size() / 3, p.material >= 0 ? cat.materials[size_t(p.material)].name.c_str() : "default",
                              p.tan.empty() ? "" : ", tangents");
                s += buf;
            }
            s += "\n";
        }
        for (const Box& b : m.colliders) {
            std::snprintf(buf, sizeof buf, "  collider centre (%.2f, %.2f) y %.2f..%.2f half %.2f x %.2f\n", double(b.cx), double(b.cz), double(b.bottom), double(b.top),
                          double(b.halfW), double(b.halfD));
            s += buf;
        }
        std::snprintf(buf, sizeof buf, "  %zu auto collider boxes\n", m.autoColliders.size());
        s += buf;
        for (const Box& b : m.autoColliders) {
            if (b.bottom <= m.lo[1]) continue;
            std::snprintf(buf, sizeof buf, "    raised: centre (%.2f, %.2f) y %.2f..%.2f half %.2f x %.2f\n", double(b.cx), double(b.cz), double(b.bottom), double(b.top),
                          double(b.halfW), double(b.halfD));
            s += buf;
        }
        for (const Socket& k : m.sockets) {
            std::snprintf(buf, sizeof buf, "  socket %s at (%.2f, %.2f, %.2f) yaw %.1f deg\n", k.name.c_str(), double(k.x), double(k.y), double(k.z),
                          double(k.yaw) * 180.0 / std::numbers::pi);
            s += buf;
        }
    }
    for (size_t i = 0; i < cat.materials.size(); ++i) {
        const ModelMaterial& m = cat.materials[i];
        const char* alpha = m.alpha == AlphaMode::Blend ? "BLEND" : m.alpha == AlphaMode::Mask ? "MASK" : "OPAQUE";
        std::snprintf(buf, sizeof buf,
                      "material %zu %s: base (%.3f %.3f %.3f %.3f) metal %.3f rough %.3f emissive (%.3f %.3f %.3f) x%.2f clearcoat %.2f/%.2f %s%s%s%s%s\n", i,
                      m.name.c_str(), double(m.baseColor[0]), double(m.baseColor[1]), double(m.baseColor[2]), double(m.baseColor[3]), double(m.metallic),
                      double(m.roughness), double(m.emissive[0]), double(m.emissive[1]), double(m.emissive[2]), double(m.emissiveStrength), double(m.clearcoat),
                      double(m.clearcoatRoughness), alpha, m.doubleSided ? " double-sided" : "", m.tint ? " tint" : "", m.built ? " built" : "", hasNightRooms(m) ? " lit-at-night" : "");
        s += buf;
        const std::pair<const char*, const TexRef*> texs[] = {{"base", &m.base}, {"metal-rough", &m.metalRough}, {"normal", &m.normal},
                                                             {"occlusion", &m.occlusion}, {"emissive", &m.emissiveTex}};
        for (const auto& [role, t] : texs)
            if (t->present()) {
                const GltfImage& im = cat.images[size_t(t->image)];
                std::snprintf(buf, sizeof buf, "  %s texture: image %d '%s' (%s, %zu bytes) uv%d%s\n", role, t->image, im.name.c_str(), im.mime.c_str(),
                              im.bytes.size(), t->uvSet, role == std::string("normal") ? (" scale " + std::to_string(m.normalScale)).c_str() : "");
                s += buf;
            }
    }
    for (const Prefab& p : cat.prefabs) {
        s += "prefab " + p.name + (p.implicit ? " (implicit)" : "") + " from " + p.origin + "\n";
        if (!p.implicit) s += formatPrefab(p);
    }
    for (const std::string& w : cat.warnings) s += "warning: " + w + "\n";
    return s;
}

}  // namespace wx::model
