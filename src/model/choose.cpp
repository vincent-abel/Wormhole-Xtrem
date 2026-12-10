#include "model/choose.h"

#include <algorithm>
#include <map>

#include "core/hash.h"

namespace wx::model {

namespace {

constexpr uint64_t kOptional = 0x4F5054ull;   // "OPT"

// Picks among weighted members: for each member and each k < weight, a key; the largest key wins
// (ties to the first member, members being given in name order).
template <typename KeyFn>
size_t rendezvous(size_t count, const std::vector<uint8_t>& weights, KeyFn&& key) {
    size_t best = 0;
    uint64_t bestKey = 0;
    bool any = false;
    for (size_t i = 0; i < count; ++i)
        for (uint8_t k = 0; k < std::max<uint8_t>(weights[i], 1); ++k) {
            const uint64_t v = key(i, k);
            if (!any || v > bestKey) {
                best = i;
                bestKey = v;
                any = true;
            }
        }
    return best;
}

}  // namespace

uint64_t refSeed(uint64_t instanceSeed, size_t ref) { return hashCombine(instanceSeed, 0x524546ull /* "REF" */, uint64_t(ref)); }

Choice chooseInstance(const Prefab& p, const ModelCatalog& cat, uint64_t seed) {
    Choice c;
    c.seed = seed;
    c.refModel.assign(p.refs.size(), -1);
    // Variants: rendezvous over the family, per reference.
    for (size_t r = 0; r < p.refs.size(); ++r) {
        const PrefabRef& ref = p.refs[r];
        const std::vector<int> cands = cat.candidates(ref.model);
        if (cands.empty()) continue;
        const std::vector<uint8_t> ones(cands.size(), 1);
        const size_t w = rendezvous(cands.size(), ones, [&](size_t i, uint8_t) {
            return hashCombine(seed, uint64_t(r), nameHash(ref.model), nameHash(cat.models[size_t(cands[i])].name));
        });
        c.refModel[r] = cands[w];
    }
    // Optional references.
    for (size_t r = 0; r < p.refs.size(); ++r) {
        const PrefabRef& ref = p.refs[r];
        if (ref.kind == PartKind::Optional && hashCombine(seed, nameHash(ref.model), kOptional, uint64_t(r)) % 1000 >= ref.chancePermille) c.refModel[r] = -1;
    }
    // One-of groups: exactly one member of each stays.
    std::map<std::string, std::vector<size_t>> groups;
    for (size_t r = 0; r < p.refs.size(); ++r)
        if (p.refs[r].kind == PartKind::OneOf) groups[p.refs[r].group].push_back(r);
    for (auto& [group, members] : groups) {
        std::stable_sort(members.begin(), members.end(), [&](size_t a, size_t b) { return p.refs[a].model < p.refs[b].model; });
        std::vector<uint8_t> weights;
        for (size_t m : members) weights.push_back(p.refs[m].weight);
        const size_t w = rendezvous(members.size(), weights, [&](size_t i, uint8_t k) {
            return hashCombine(seed, nameHash(group), nameHash(p.refs[members[i]].model), uint64_t(k));
        });
        for (size_t i = 0; i < members.size(); ++i)
            if (i != w) c.refModel[members[i]] = -1;
    }
    if (p.scaleMin < p.scaleMax && !p.fitFootprint) {
        const float u = float(hashCombine(seed, 0x5343ull) >> 40) * 0x1p-24f;
        c.extraScale = p.scaleMin + (p.scaleMax - p.scaleMin) * u;
    } else if (!p.fitFootprint) {
        c.extraScale = p.scaleMin;
    }
    if (p.mirror) c.mirror = (hashCombine(seed, 0x4D49ull) & 1) != 0;
    if (!p.tints.empty()) c.tint = p.tints[size_t(hashCombine(seed, 0x54494E54ull) % p.tints.size())];
    return c;
}

std::vector<int> keptParts(const Model& m, uint64_t seed) {
    // One-of groups first: the winning member name of each.
    std::map<std::string, std::vector<std::pair<std::string, uint8_t>>> groups;
    for (const ModelPart& part : m.parts)
        if (part.kind == PartKind::OneOf) {
            auto& members = groups[part.group];
            bool seen = false;
            for (const auto& member : members) seen = seen || member.first == part.name;
            if (!seen) members.emplace_back(part.name, part.weight);
        }
    std::map<std::string, std::string> winners;
    for (auto& [group, members] : groups) {
        std::sort(members.begin(), members.end());
        std::vector<uint8_t> weights;
        for (const auto& member : members) weights.push_back(member.second);
        const size_t w = rendezvous(members.size(), weights, [&](size_t i, uint8_t k) {
            return hashCombine(seed, nameHash(group), nameHash(members[i].first), uint64_t(k));
        });
        winners[group] = members[w].first;
    }
    std::vector<int> out;
    for (size_t i = 0; i < m.parts.size(); ++i) {
        const ModelPart& part = m.parts[i];
        bool keep = true;
        if (part.kind == PartKind::Optional) keep = hashCombine(seed, nameHash(part.name), kOptional) % 1000 < part.chancePermille;
        else if (part.kind == PartKind::OneOf) keep = winners[part.group] == part.name;
        if (keep) out.push_back(int(i));
    }
    return out;
}

}  // namespace wx::model
