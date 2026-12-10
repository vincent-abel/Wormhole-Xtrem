#include "model/choose.h"

#include <algorithm>
#include <map>

#include "core/hash.h"

namespace wx::model {

namespace {

constexpr uint64_t kOptional = 0x4F5054ull;   // "OPT"
constexpr uint64_t kNested = 0x4E455354ull;   // "NEST"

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

Choice chooseInstance(const Prefab& p, const ModelCatalog& cat, uint64_t seed) {
    Choice c;
    c.seed = seed;
    c.refModel.assign(p.refs.size(), -1);
    c.refSeeds.assign(p.refs.size(), 0);
    // Each nested prefab draws from a seed of its own: its place in the prefab that holds it.
    std::vector<uint64_t> nestSeeds(p.nests.size());
    auto seedIn = [&](int nest) { return nest < 0 ? seed : nestSeeds[size_t(nest)]; };
    for (size_t n = 0; n < p.nests.size(); ++n) nestSeeds[n] = hashCombine(seedIn(p.nests[n].parent), kNested, uint64_t(p.nests[n].slot));

    // What each prefab chooses among its own parts, models and nested prefabs alike: the optional ones,
    // and exactly one member of each group.
    struct Member {
        std::string name;
        int slot;
        uint8_t weight;
        size_t index;   // of the reference, or of the nest after them
    };
    std::vector<bool> kept(p.refs.size() + p.nests.size(), true);
    std::map<std::pair<int, std::string>, std::vector<Member>> groups;   // by the nest they are in
    auto consider = [&](size_t index, int in, const std::string& name, int slot, PartKind kind, const std::string& group, uint16_t chance, uint8_t weight) {
        if (kind == PartKind::Optional) kept[index] = hashCombine(seedIn(in), nameHash(name), kOptional, uint64_t(slot)) % 1000 < chance;
        if (kind == PartKind::OneOf) groups[{in, group}].push_back({name, slot, weight, index});
    };
    auto slotOf = [&](size_t r) { return p.refs[r].slot >= 0 ? p.refs[r].slot : int(r); };
    for (size_t r = 0; r < p.refs.size(); ++r) {
        const PrefabRef& ref = p.refs[r];
        consider(r, ref.nest, ref.model, slotOf(r), ref.kind, ref.group, ref.chancePermille, ref.weight);
    }
    for (size_t n = 0; n < p.nests.size(); ++n) {
        const PrefabNest& nest = p.nests[n];
        consider(p.refs.size() + n, nest.parent, nest.name, nest.slot, nest.kind, nest.group, nest.chancePermille, nest.weight);
    }
    for (auto& [key, members] : groups) {
        std::sort(members.begin(), members.end(), [](const Member& a, const Member& b) { return a.name != b.name ? a.name < b.name : a.slot < b.slot; });
        std::vector<uint8_t> weights;
        for (const Member& m : members) weights.push_back(m.weight);
        const uint64_t groupSeed = hashCombine(seedIn(key.first), nameHash(key.second));
        const size_t w = rendezvous(members.size(), weights, [&](size_t i, uint8_t k) { return hashCombine(groupSeed, nameHash(members[i].name), uint64_t(k)); });
        for (size_t i = 0; i < members.size(); ++i) kept[members[i].index] = i == w;
    }
    // A nest stands before those inside it.
    for (size_t n = 0; n < p.nests.size(); ++n)
        if (const int parent = p.nests[n].parent; parent >= 0 && !kept[p.refs.size() + size_t(parent)]) kept[p.refs.size() + n] = false;

    // Variants: rendezvous over the family, per reference.
    for (size_t r = 0; r < p.refs.size(); ++r) {
        const PrefabRef& ref = p.refs[r];
        const uint64_t own = seedIn(ref.nest), slot = uint64_t(slotOf(r));
        c.refSeeds[r] = hashCombine(own, 0x524546ull /* "REF" */, slot);
        if (!kept[r] || (ref.nest >= 0 && !kept[p.refs.size() + size_t(ref.nest)])) continue;
        const std::vector<int> cands = cat.candidates(ref);
        if (cands.empty()) continue;
        const std::vector<uint8_t> ones(cands.size(), 1);
        const size_t w = rendezvous(cands.size(), ones, [&](size_t i, uint8_t) {
            return hashCombine(own, slot, nameHash(ref.model), nameHash(cat.models[size_t(cands[i])].name));
        });
        c.refModel[r] = cands[w];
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
    // What stands inside an opt_ or a one_ part is drawn apart from what stands elsewhere in the model.
    auto seedIn = [&](const std::string& scope) { return scope.empty() ? seed : hashCombine(seed, nameHash(scope)); };
    // One-of groups first: the winning member name of each.
    using Group = std::pair<std::string, std::string>;   // scope, group
    std::map<Group, std::vector<std::pair<std::string, uint8_t>>> groups;
    for (const ModelPart& part : m.parts)
        if (part.kind == PartKind::OneOf) {
            auto& members = groups[{part.scope, part.group}];
            bool seen = false;
            for (const auto& member : members) seen = seen || member.first == part.name;
            if (!seen) members.emplace_back(part.name, part.weight);
        }
    std::map<Group, std::string> winners;
    for (auto& [group, members] : groups) {
        std::sort(members.begin(), members.end());
        std::vector<uint8_t> weights;
        for (const auto& member : members) weights.push_back(member.second);
        const uint64_t groupSeed = hashCombine(seedIn(group.first), nameHash(group.second));
        const size_t w = rendezvous(members.size(), weights, [&](size_t i, uint8_t k) { return hashCombine(groupSeed, nameHash(members[i].first), uint64_t(k)); });
        winners[group] = members[w].first;
    }
    std::vector<int> out;
    std::vector<bool> kept(m.parts.size(), true);
    for (size_t i = 0; i < m.parts.size(); ++i) {
        const ModelPart& part = m.parts[i];
        bool keep = part.parent < 0 || kept[size_t(part.parent)];   // a part comes after the one it is in
        if (part.kind == PartKind::Optional) keep = keep && hashCombine(seedIn(part.scope), nameHash(part.name), kOptional) % 1000 < part.chancePermille;
        else if (part.kind == PartKind::OneOf) keep = keep && winners[{part.scope, part.group}] == part.name;
        kept[i] = keep;
        if (keep) out.push_back(int(i));
    }
    return out;
}

}  // namespace wx::model
