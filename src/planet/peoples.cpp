#include "planet/peoples.h"

#include <cstring>

#include "core/hash.h"

namespace wx {

namespace {
const PeopleLook kLooks[kPeopleCount] = {
    {"Human", "human", {1.0f, 0.62f, 0.28f}, {0.95f, 0.58f, 0.22f}, {0.40f, 0.36f, 0.29f}, {0.40f, 0.17f, 0.09f}},
    {"Oomri", "oomri", {0.62f, 1.0f, 0.46f}, {0.40f, 0.86f, 0.52f}, {0.66f, 0.62f, 0.54f}, {0.72f, 0.66f, 0.56f}},
    {"Vessik", "vessik", {0.62f, 0.52f, 1.0f}, {0.56f, 0.44f, 0.98f}, {0.16f, 0.14f, 0.22f}, {0.36f, 0.30f, 0.62f}},
    {"Taluun", "taluun", {1.0f, 0.74f, 0.36f}, {1.0f, 0.62f, 0.30f}, {0.58f, 0.40f, 0.24f}, {0.62f, 0.22f, 0.12f}},
};
}  // namespace

const PeopleLook& peopleLook(People people) {
    const int i = int(people);
    return kLooks[i >= 0 && i < kPeopleCount ? i : 0];
}

const char* peopleName(People people) { return peopleLook(people).name; }

bool parsePeople(const char* name, People& people) {
    for (int i = 0; i < kPeopleCount; ++i)
        if (std::strcmp(name, kLooks[i].id) == 0) {
            people = People(i);
            return true;
        }
    return false;
}

People choosePeople(const Planet& planet, bool hub) {
    if (hub) return People::Human;
    // A generator of its own, so that the era and the state drawn for the planet stay as they were.
    Rng rng(hashCombine(planet.seed, 0x50454F504C45ull));
    if (rng.uniform() < 0.46) return People::Human;
    return People(1 + rng.rangeInt(0, kPeopleCount - 2));
}

}  // namespace wx
