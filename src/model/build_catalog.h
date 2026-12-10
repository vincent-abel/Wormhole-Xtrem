// The catalogue of construction pieces, as data: data/prefabs/build.wxprefab, embedded in the programs
// when they are built (so the client and the server hold the very same pieces and nothing is read at
// run time). Ids 0..kPrefabCount-1 are the protocol's prefab ids and never change meaning.
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "build/prefabs.h"

namespace wx::model {

// The text of data/prefabs/build.wxprefab (generated: build_catalog_data.cpp).
extern const char* const kBuildPrefabText;

// The pieces of a catalogue text, by id. Every id 0..kPrefabCount-1 must be there once: a catalogue
// that breaks this is a build error, so it aborts with a message.
std::vector<build::PrefabDesc> parseBuildCatalog(std::string_view text);
// The id of the piece a slug names (the prefab names of build.wxprefab), or -1.
int buildIdForSlug(std::string_view slug);

}  // namespace wx::model
