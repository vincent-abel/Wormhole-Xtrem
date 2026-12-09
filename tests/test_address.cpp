// Tests for immutable Crockford Base32 addressing across infinite galaxies and planet civilization profiles.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "planet/civilization.h"
#include "world/address.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

void testGateCodeBijectionAndChecksum() {
    for (int x : {-2048, -1407, -1, 0, 406, 2047}) {
        for (int y : {-512, -1, 0, 77}) {
            for (int z : {-2048, 0, 33, 2047}) {
                const CellKey cell{1, x, y, z};
                std::string code;
                CHECK(encodeGateCode(cell, code));
                CHECK(code.size() == 9 && code[4] == '-');
                for (char ch : code) {
                    if (ch == '-') continue;
                    CHECK(ch != 'I' && ch != 'L' && ch != 'O' && ch != 'U');
                }
                CellKey back;
                CHECK(decodeGateCode(code, back) && back == cell);

                // Case-insensitive + dashless tolerance.
                std::string lower;
                for (char ch : code) {
                    if (ch != '-') lower.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
                }
                CHECK(decodeGateCode(lower, back) && back == cell);

                // Crockford 0/O and 1/I/L substitution tolerance.
                std::string confused = code;
                bool swapped = false;
                for (char& ch : confused) {
                    if (ch == '0') { ch = 'o'; swapped = true; }
                    else if (ch == '1') { ch = 'l'; swapped = true; }
                }
                if (swapped) CHECK(decodeGateCode(confused, back) && back == cell);

                // Flipping bit 0 of any character across all 8 symbol positions is algebraically caught.
                static constexpr char kAlpha[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
                for (size_t pos : {size_t(0), size_t(1), size_t(2), size_t(3), size_t(5), size_t(6), size_t(7), size_t(8)}) {
                    std::string typo = code;
                    const char* found = std::find(kAlpha, kAlpha + 32, typo[pos]);
                    CHECK(found != kAlpha + 32);
                    const int idx = int(found - kAlpha);
                    typo[pos] = kAlpha[idx ^ 1];
                    CHECK(!decodeGateCode(typo, back));
                }
            }
        }
    }

    // Random arbitrary replacements on 5-bit chars catch ~15/16 (93.75%) with a 4-bit checksum.
    int arbitraryRejected = 0;
    const int arbitraryTrials = 96;
    for (int i = 0; i < arbitraryTrials; ++i) {
        std::string c;
        CHECK(encodeGateCode({1, -1000 + i * 21, -200 + i * 3, 500 - i * 11}, c));
        c[0] = (c[0] == '2') ? '3' : '2';
        CellKey unused;
        if (!decodeGateCode(c, unused)) ++arbitraryRejected;
    }
    CHECK(arbitraryRejected * 100 > arbitraryTrials * 85);

    std::string badCode;
    CHECK(!encodeGateCode({0, 0, 0, 0}, badCode));
    CHECK(!encodeGateCode({1, 2048, 0, 0}, badCode));
    CHECK(!encodeGateCode({1, -2049, 0, 0}, badCode));
}

void testInfiniteGalaxyPrefix() {
    CHECK(encodeGalaxyPrefix({0, 0, 0}).empty());
    GalaxyCell g;
    CHECK((decodeGalaxyPrefix("", g) && g == GalaxyCell{0, 0, 0}));
    CHECK((decodeGalaxyPrefix("0", g) && g == GalaxyCell{0, 0, 0}));

    // Nearby galaxies within [-7, 7]^3 fit in <= 3 chars.
    for (int64_t x : {-7, -1, 0, 1, 7}) {
        for (int64_t y : {-7, 0, 7}) {
            for (int64_t z : {-7, 0, 7}) {
                const GalaxyCell c{x, y, z};
                const std::string pref = encodeGalaxyPrefix(c);
                CHECK(pref.size() <= 3);
                CHECK(decodeGalaxyPrefix(pref, g) && g == c);
            }
        }
    }

    // Extreme 64-bit galaxy coordinates round-trip without overflow.
    const GalaxyCell extremes[] = {
        {std::numeric_limits<int64_t>::max(), std::numeric_limits<int64_t>::min(), 0},
        {std::numeric_limits<int64_t>::min(), 12345678901234567ll, -9876543210987654ll},
        {0, 0, -1},
    };
    for (const GalaxyCell& c : extremes) {
        const std::string pref = encodeGalaxyPrefix(c);
        CHECK(!pref.empty());
        CHECK(decodeGalaxyPrefix(pref, g) && g == c);
    }
}

void testPlanetCodesAndRenameImmutability() {
    const GalaxyCell home{0, 0, 0};
    const GalaxyCell farGal{3, -5, 2};
    const PlanetKey keys[] = {
        {home, {{1, 406, 0, 0}, 0}, -1},
        {home, {{1, 406, 0, 0}, 0}, 2},
        {home, {{0, -12, 3, 4}, 17}, 5},
        {home, {{2, 100, -4, 9}, 3}, -1},
        {home, {{3, 0, 0, 0}, 0}, 0},
        {farGal, {{1, 12, -3, 44}, 1}, 3},
        {{1000000000000ll, -9000000000000ll, 42}, {{1, 5000, 0, -10}, 2}, 4},
    };

    for (const PlanetKey& k : keys) {
        for (const GalaxyCell& viewer : {home, farGal}) {
            std::string code;
            CHECK(encodePlanetCode(k, viewer, code));
            PlanetKey back;
            CHECK(decodePlanetCode(code, viewer, back) && back == k);
        }
    }

    // Local home-galaxy planet code omits galaxy prefix and stays identical regardless of custom planet name.
    std::string earthCode;
    CHECK(encodePlanetCode({home, {{1, 406, 0, 0}, 0}, 2}, home, earthCode));
    CHECK(earthCode.find(':') == std::string::npos);
    CHECK(formatDisplayAddress("Earth", earthCode) == "Earth [" + earthCode + "]");
    CHECK(formatDisplayAddress("New Terra", earthCode) == "New Terra [" + earthCode + "]");
    // Underlying address string did not change at all.
    std::string earthCodeAgain;
    CHECK(encodePlanetCode({home, {{1, 406, 0, 0}, 0}, 2}, home, earthCodeAgain) && earthCodeAgain == earthCode);

    // Jumping from another galaxy back to home emits explicit "0:" prefix.
    std::string backHomeCode;
    CHECK(encodePlanetCode({home, {{1, 406, 0, 0}, 0}, 2}, farGal, backHomeCode));
    CHECK(backHomeCode.rfind("0:", 0) == 0);
    PlanetKey decoded;
    CHECK((decodePlanetCode(backHomeCode, farGal, decoded) && decoded == PlanetKey{home, {{1, 406, 0, 0}, 0}, 2}));
}

void testCivilizationAndLightPollution() {
    Planet p;
    p.type = PlanetType::Terran;
    p.atmosphere = true;
    p.gate = true;
    p.seed = 42;

    const CivilizationProfile hub = classifyPlanet(p, true);
    CHECK(hub.era == CivilizationEra::SciFi && hub.state == SettlementState::Metropolis);
    CHECK(hub.signal.em > 0.8f && hub.lightPollution > 0.8f);
    CHECK(localUrbanGlow(hub, 0.0, 0.0, 1.0) > 0.85);
    CHECK(localUrbanGlow(hub, 0.0, 0.0, 0.0) == 0.0);
    CHECK(localUrbanGlow(hub, 20000.0, 0.0, 1.0) < 0.01);  // countryside dark sky
    CHECK(localUrbanGlow(hub, 0.0, 100.0, 1.0) < 0.01);    // orbit dark sky

    // Sample many gate planets across the galaxy to verify distribution and invariants.
    Galaxy g(42);
    int eraCounts[5] = {};
    int stateCounts[4] = {};
    int totalGate = 0;
    for (int x = 380; x < 420; ++x) {
        for (int z = -4; z < 4; ++z) {
            const CellKey ck{1, x, 0, z};
            auto stars = g.generateCell(ck);
            if (stars.empty()) continue;
            const StarSystem sys = generateSystem(g, {ck, 0}, stars[0]);
            for (const Planet& q : sys.planets) {
                if (!q.gate) continue;
                ++totalGate;
                const CivilizationProfile c1 = classifyPlanet(q, false);
                const CivilizationProfile c2 = classifyPlanet(q, false);
                CHECK(c1.era == c2.era && c1.state == c2.state && c1.lightPollution == c2.lightPollution);
                ++eraCounts[int(c1.era)];
                ++stateCounts[int(c1.state)];
                if (c1.state == SettlementState::Wild || c1.state == SettlementState::Ruins ||
                    c1.era == CivilizationEra::Prehistoric) {
                    CHECK(c1.lightPollution == 0.0f && c1.signal.em == 0.0f);
                }
                if (c1.era == CivilizationEra::Medieval &&
                    (c1.state == SettlementState::Outpost || c1.state == SettlementState::Metropolis)) {
                    CHECK(c1.signal.em == 0.0f && c1.lightPollution >= 0.05f && c1.lightPollution <= 0.15f);
                }
            }
        }
    }
    CHECK(totalGate > 100);
    CHECK(stateCounts[int(SettlementState::Wild)] > stateCounts[int(SettlementState::Metropolis)]);
    CHECK(eraCounts[int(CivilizationEra::Prehistoric)] > 0 && eraCounts[int(CivilizationEra::Medieval)] > 0 &&
          eraCounts[int(CivilizationEra::Industrial)] > 0 && eraCounts[int(CivilizationEra::SciFi)] > 0);
}

}  // namespace

int main() {
    testGateCodeBijectionAndChecksum();
    testInfiniteGalaxyPrefix();
    testPlanetCodesAndRenameImmutability();
    testCivilizationAndLightPollution();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all address and civilization tests passed\n");
    return 0;
}
