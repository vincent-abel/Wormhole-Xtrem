// The peoples who build the settlements of a world. Besides humans, three peoples of their own, each
// with its own buildings, its own body and its own ships; which one lives on a world follows from the
// world's seed alone, so every machine agrees. The era and the state of the civilization (civilization.h)
// still say how large and how many their settlements are.
//
// - Oomri: they grow their houses as shells, clusters of pale domes ribbed like seashells round a great
//   hive, lit at night by green-gold pods. They walk on six legs, a long neck raised in front.
// - Vessik: they raise crystal, faceted prisms of violet and blue on black stone, round a needle that
//   outgrows everything. They stride on three stilt legs under a glowing lens.
// - Taluun: they build in terraces of ochre clay with white rims, striped awnings and gardens, and
//   moor round platforms in the air above them. They float, bells trailing their tendrils.
#pragma once
#include <cstdint>

#include "galaxy/system.h"

namespace wx {

enum class People : uint8_t {
    Human = 0,
    Oomri,
    Vessik,
    Taluun,
};
constexpr int kPeopleCount = 4;

inline bool alienPeople(People people) { return people != People::Human; }

// What a people looks like from afar and at night: the colours its lights and its sky glow have, those
// of its walls and its roofs seen as blocks.
struct PeopleLook {
    const char* name;      // "Oomri"
    const char* id;        // the lower-case name of the command line
    float light[3];        // its lamps
    float glow[3];         // the glow it gives the night sky
    float wall[3], roof[3];
};
const PeopleLook& peopleLook(People people);
const char* peopleName(People people);
// Parses "human", "oomri", "vessik" or "taluun". False when the name is unknown.
bool parsePeople(const char* name, People& people);

// The people of a world that carries a civilization: about half of them human, the others one of the
// three peoples, drawn from the planet's seed. `hub`: the world players start from, always human.
People choosePeople(const Planet& planet, bool hub = false);

}  // namespace wx
