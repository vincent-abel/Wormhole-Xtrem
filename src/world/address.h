// Immutable deterministic alphanumeric addressing (Crockford Base32 + checksum + variable galaxy prefix).
// Addresses depend strictly on universe coordinates, never on player-assigned planet names.
#pragma once
#include <string>

#include "galaxy/galaxy.h"
#include "galaxy/universe.h"
#include "world/types.h"

namespace wx {

// Encodes/decodes a level-1 gate cell ([-2048, 2047]^3) as an 8-char Crockford Base32 code (XXXX-XXXX)
// carrying a 4-bit checksum to reject typos.
bool encodeGateCode(const CellKey& cell, std::string& outCode);
bool decodeGateCode(const std::string& code, CellKey& outCell);

// Variable-length galaxy prefix (empty for {0,0,0}, short for nearby galaxies, unbounded for 64-bit cells).
std::string encodeGalaxyPrefix(const GalaxyCell& galaxy);
bool decodeGalaxyPrefix(const std::string& prefix, GalaxyCell& outGalaxy);

// Bijective address for any PlanetKey across infinite galaxies (omits prefix when galaxy == relativeTo).
bool encodePlanetCode(const PlanetKey& key, const GalaxyCell& relativeTo, std::string& outCode);
bool decodePlanetCode(const std::string& code, const GalaxyCell& currentGalaxy, PlanetKey& outKey);

// Formats a player-given label alongside its immutable code: "Terra [K49X-2M7Q]" or "K49X-2M7Q".
std::string formatDisplayAddress(const std::string& customName, const std::string& code);

}  // namespace wx
