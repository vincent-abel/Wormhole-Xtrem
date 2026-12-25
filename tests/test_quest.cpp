// Unit tests for the "Find Earth" ("Retrouver la Terre") quest mode (world/quest.h) and its persistence.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

#include "core/paths.h"
#include "galaxy/real_stars.h"
#include "game/progress.h"
#include "test_dirs.h"
#include "world/quest.h"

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

void testOuterArmStartPosition() {
    const dvec3 p1 = lostEarthStartPosition(42);
    const dvec3 p2 = lostEarthStartPosition(42);
    const dvec3 p3 = lostEarthStartPosition(1337);

    // Deterministic for the same seed, distinct across seeds.
    CHECK(length(p1 - p2) < 1e-9);
    CHECK(length(p1 - p3) > 1.0);

    for (uint64_t seed : {1ull, 7ull, 42ull, 999ull, 123456789ull}) {
        const dvec3 p = lostEarthStartPosition(seed);
        const double dist = length(p - kSolGalacticPos);
        CHECK(dist > 800.0);
        CHECK(dist >= kLostEarthMinStartLy && dist <= kLostEarthMaxStartLy);
        // Strictly on the Milky Way outer arm beyond Sol's galactocentric radius.
        const double galRadius = std::hypot(p.x, p.z);
        CHECK(galRadius > kSolGalacticPos.x);
    }
}

void testClueEligibilityAndDeduplication() {
    CivilizationProfile wild;
    wild.state = SettlementState::Wild;
    CHECK(!isClueEligibleWorld(wild, false));
    CHECK(isClueEligibleWorld(wild, true));

    CivilizationProfile ruins;
    ruins.state = SettlementState::Ruins;
    CHECK(isClueEligibleWorld(ruins, false));

    CivilizationProfile outpost;
    outpost.state = SettlementState::Outpost;
    CHECK(isClueEligibleWorld(outpost, false));

    CivilizationProfile metro;
    metro.state = SettlementState::Metropolis;
    CHECK(isClueEligibleWorld(metro, false));

    // Inactive quest ignores clues.
    FindEarthQuest q;
    const PlanetKey pk1{{0, 0, 0}, {{1, 430, 0, 10}, 0}, 2};
    CHECK(!recordClue(q, 42, pk1, {27500.0, 15.0, 600.0}, "Alpha-1"));
    CHECK(q.clues.empty());

    startLostEarthQuest(q, 42);
    CHECK(q.active && !q.earthFound);
    CHECK(recordClue(q, 42, pk1, {27500.0, 15.0, 600.0}, "Alpha-1"));
    CHECK(q.clues.size() == 1);
    // Duplicate source must be rejected.
    CHECK(!recordClue(q, 42, pk1, {27500.0, 15.0, 600.0}, "Alpha-1"));
    CHECK(q.clues.size() == 1);

    // Distinct source is accepted and narrows the cone.
    const PlanetKey pk2{{0, 0, 0}, {{1, 425, 0, -8}, 0}, 1};
    CHECK(recordClue(q, 42, pk2, {27200.0, -10.0, -500.0}, "Beta-2"));
    CHECK(q.clues.size() == 2);
    CHECK(q.clues[1].coneHalfAngleDeg < q.clues[0].coneHalfAngleDeg);
}

void testTriangulationConvergence() {
    FindEarthQuest q;
    startLostEarthQuest(q, 42);
    const dvec3 shipPos = q.startPos;

    // With 0 clues, triangulation is not valid and exact Sol is not revealed.
    const EarthTriangulation t0 = triangulateEarth(q, shipPos);
    CHECK(!t0.valid && !t0.exactRevealed && t0.clueCount == 0);

    // Collect clues from distinct stars around the outer arm.
    const dvec3 starPositions[] = {
        {27800.0,  35.0,  650.0},
        {27600.0, -20.0, -700.0},
        {27300.0,  40.0,  400.0},
        {27100.0, -15.0, -350.0},
        {26900.0,  25.0,  250.0},
        {26750.0,  10.0, -200.0},
        {26600.0,  18.0,  150.0},
        {26500.0,  22.0, -100.0},
    };

    double errAt1 = 0.0, errAt3 = 0.0, errAt8 = 0.0;
    double uncAt3 = 0.0, uncAt8 = 0.0;
    for (int i = 0; i < 8; ++i) {
        const PlanetKey pk{{0, 0, 0}, {{1, 430 - i * 3, 0, (i % 2 == 0 ? 1 : -1) * (10 - i)}, 0}, 1};
        CHECK(recordClue(q, 42, pk, starPositions[i], "Star-" + std::to_string(i + 1)));
        const EarthTriangulation tri = triangulateEarth(q, shipPos);
        const double err = length(tri.estimatedPos - kSolGalacticPos);
        if (i == 0) {
            CHECK(!tri.valid && !tri.exactRevealed);
            errAt1 = err;
        } else if (i == 2) {
            CHECK(tri.valid && !tri.exactRevealed);
            CHECK(!tri.sectorHint.empty());
            errAt3 = err;
            uncAt3 = tri.uncertaintyRadiusLy;
        } else if (i == 7) {
            CHECK(tri.valid && !tri.exactRevealed);
            errAt8 = err;
            uncAt8 = tri.uncertaintyRadiusLy;
        }
    }

    // Triangulation must converge toward Sol and shrink uncertainty as clues accumulate.
    CHECK(uncAt8 < uncAt3);
    CHECK(errAt8 < errAt1);
    CHECK(errAt8 <= errAt3 || errAt8 < 100.0);
    CHECK(errAt8 < 150.0);

    // Entering Sol's neighborhood reveals the exact neighborhood hint.
    const dvec3 nearSol = kSolGalacticPos + dvec3{80.0, 0.0, 0.0};
    const EarthTriangulation tNear = triangulateEarth(q, nearSol);
    CHECK(tNear.exactRevealed);
    CHECK(std::fabs(tNear.estimatedDistanceLy - 80.0) < 1e-6);
}

void testCompletionTrigger() {
    FindEarthQuest q;
    startLostEarthQuest(q, 77);

    // Far away: does not complete.
    CHECK(!checkEarthFound(q, {0, 0, 0}, {{1, 430, 0, 0}, 0}, 1, true, q.startPos, 1000));
    CHECK(!q.earthFound);

    // Wrong galaxy even with matching StarId: does not complete.
    CHECK(!checkEarthFound(q, {1, 0, 0}, kSolStarId, 2, true, kSolGalacticPos, 1001));
    CHECK(!q.earthFound);

    // Entering Sol system in Milky Way completes the quest once.
    CHECK(checkEarthFound(q, {0, 0, 0}, kSolStarId, 2, true, kSolGalacticPos, 123456789));
    CHECK(q.earthFound);
    CHECK(q.completedAt == 123456789ull);

    // Idempotent: second trigger returns false.
    CHECK(!checkEarthFound(q, {0, 0, 0}, kSolStarId, 2, true, kSolGalacticPos, 999999999));
    CHECK(q.completedAt == 123456789ull);

    // Clues cannot be added after completion.
    const PlanetKey pk{{0, 0, 0}, {{1, 420, 0, 5}, 0}, 1};
    CHECK(!recordClue(q, 77, pk, {27000.0, 0.0, 300.0}, "LateStar"));
}

void testProgressRoundTrip(const std::string& path) {
    {
        Progress p;
        p.useFile(path);
        p.follow(42, kEarthPlanetKey);
        FindEarthQuest& q = p.here().findEarth;
        startLostEarthQuest(q, 42);
        q.jumpsTaken = 14;
        q.gatesRelit = 2;
        const PlanetKey pk1{{0, 0, 0}, {{1, 432, 0, 8}, 0}, 1};
        const PlanetKey pk2{{0, 0, 0}, {{1, 428, 0, -5}, 0}, 2};
        const PlanetKey pk3{{0, 0, 0}, {{1, 420, 0, 3}, 0}, 0};
        CHECK(recordClue(q, 42, pk1, {27700.0, 20.0, 500.0}, "Vela Outpost"));
        CHECK(recordClue(q, 42, pk2, {27400.0, -15.0, -300.0}, "Cygnus Ruins"));
        CHECK(recordClue(q, 42, pk3, {26900.0, 10.0, 180.0}, "Lyra Gate"));
        p.touch();
        std::string err;
        CHECK(p.save(err, 5000));
    }

    {
        Progress loaded;
        loaded.useFile(path);
        loaded.follow(42, kEarthPlanetKey);
        const FindEarthQuest& q = loaded.here().findEarth;
        CHECK(q.active);
        CHECK(!q.earthFound);
        CHECK(q.jumpsTaken == 14);
        CHECK(q.gatesRelit == 2);
        CHECK(length(q.startPos - lostEarthStartPosition(42)) < 1e-4);
        CHECK(q.clues.size() == 3);
        CHECK(q.clues[0].sourceName == "Vela Outpost");
        CHECK(q.clues[1].sourceName == "Cygnus Ruins");
        CHECK(q.clues[2].sourceName == "Lyra Gate");

        const EarthTriangulation tri = triangulateEarth(q, q.startPos);
        CHECK(tri.valid && !tri.exactRevealed);
    }

    // Verify completed quest round-trip as well.
    {
        Progress p;
        p.useFile(path);
        p.follow(42, kEarthPlanetKey);
        CHECK(checkEarthFound(p.here().findEarth, {0, 0, 0}, kSolStarId, 2, true, kSolGalacticPos, 88888));
        p.here().credits += kFindEarthCreditBonus;
        p.touch();
        std::string err;
        CHECK(p.save(err, 88888));
    }
    {
        Progress loaded;
        loaded.useFile(path);
        loaded.follow(42, kEarthPlanetKey);
        CHECK(loaded.here().findEarth.active);
        CHECK(loaded.here().findEarth.earthFound);
        CHECK(loaded.here().findEarth.completedAt == 88888ull);
        CHECK(loaded.here().credits == kFindEarthCreditBonus);
    }
}

}  // namespace

int main() {
    const std::filesystem::path dir = testDirectory("wormhole-xtrem-test-quest");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    testOuterArmStartPosition();
    testClueEligibilityAndDeduplication();
    testTriangulationConvergence();
    testCompletionTrigger();
    testProgressRoundTrip(utf8Path(dir / "progress.txt"));

    std::filesystem::remove_all(dir);
    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("quest: all checks passed\n");
    return 0;
}
