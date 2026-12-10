// Tests for the real stars found along the way between two gates.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <optional>

#include "galaxy/galaxy.h"
#include "galaxy/path_stars.h"
#include "galaxy/real_stars.h"
#include "galaxy/universe.h"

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

// Every star found lies where its fraction and offset say, inside the cylinder, square to the way,
// in order along it and away from both ends.
void checkWellFormed(const Galaxy& g, const dvec3& from, const dvec3& to, const std::vector<PathStar>& stars) {
    const double len = length(to - from);
    const dvec3 dir = (to - from) / len;
    CHECK(stars.size() <= kPathStarCap);
    double before = 0.0;
    for (const PathStar& s : stars) {
        CHECK(s.along > 0.0 && s.along < 1.0);
        CHECK(s.along >= before);
        before = s.along;
        CHECK(length(s.offset) <= kPathStarRadiusLy + 1e-9);
        CHECK(std::fabs(dot(s.offset, dir)) < 1e-6);
        const auto cell = g.generateCell(s.id.cell);
        CHECK(s.id.index < cell.size());
        if (s.id.index < cell.size()) {
            const dvec3 at = from + dir * (s.along * len) + s.offset;
            CHECK(length(at - Galaxy::starPosition(s.id.cell, cell[s.id.index])) < 1e-6);
        }
        CHECK(s.temp > 1000.0 && s.lum > 0.0 && s.radius > 0.0);
        CHECK(length(from + dir * (s.along * len) + s.offset - from) >= 1.0);
    }
}

}  // namespace

int main() {
    Universe u(42);
    const Galaxy milky(u.home().params);
    const std::optional<dvec3> sirius = realStarPosition("Sirius A");
    CHECK(sirius.has_value());
    if (sirius) {
        // From the Sun to as far beyond Sirius as Sirius is from it: Sirius is met half-way, on the line.
        const dvec3 from = kSolGalacticPos;
        const dvec3 to = from + (*sirius - from) * 2.0;
        const std::vector<PathStar> stars = findPathStars(milky, from, to);
        checkWellFormed(milky, from, to, stars);
        bool met = false;
        for (const PathStar& s : stars) {
            std::string name;
            if (realStarName(s.id, name) && name == "Sirius A") {
                met = true;
                CHECK(std::fabs(s.along - 0.5) < 1e-3);
                CHECK(length(s.offset) < 1e-3);
                CHECK(s.cls == StarClass::A);
            }
        }
        CHECK(met);
        // The same way gives the same stars, however the search is split up.
        PathStarSearch slow(milky, from, to);
        while (!slow.step(1)) {}
        const std::vector<PathStar> again = slow.result();
        CHECK(again.size() == stars.size());
        for (size_t i = 0; i < std::min(again.size(), stars.size()); ++i) CHECK(again[i].id == stars[i].id);
    }

    // A way between two gates of neighbouring cells, in the disk: a few stars, never the two ends.
    {
        const dvec3 from = kSolGalacticPos + dvec3(10.0, 0.0, 3.0), to = from + dvec3(40.0, 5.0, 45.0);
        const std::vector<PathStar> stars = findPathStars(milky, from, to);
        checkWellFormed(milky, from, to, stars);
    }

    // High above the disk there is nothing to meet.
    {
        const dvec3 from(20000.0, 8100.0, 0.0), to(20000.0, 8100.0, 3000.0);
        const std::vector<PathStar> stars = findPathStars(milky, from, to);
        CHECK(stars.empty());
    }

    // The same point twice is no way at all.
    CHECK(findPathStars(milky, kSolGalacticPos, kSolGalacticPos).empty());

    // Right across the galaxy, through its crowded middle: the search stays bounded and the stars
    // found are spread along the whole way.
    {
        const dvec3 from(-52000.0, 30.0, 9000.0), to(54000.0, -40.0, -7000.0);
        const auto t0 = std::chrono::steady_clock::now();
        PathStarSearch search(milky, from, to);
        const size_t cells = search.cellsTotal();
        search.step(cells);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const std::vector<PathStar> stars = search.result();
        std::printf("path_stars: across the galaxy, %zu cells in %.1f ms, %zu stars\n", cells, ms, stars.size());
        CHECK(cells < 3000);
        CHECK(stars.size() == kPathStarCap);
        checkWellFormed(milky, from, to, stars);
        int quarters[4] = {0, 0, 0, 0};
        for (const PathStar& s : stars) ++quarters[std::min(3, int(s.along * 4.0))];
        for (int q : quarters) CHECK(q >= 4);
    }

    // Fewer stars kept than sections a long way would have: they still come all along it.
    {
        const dvec3 from(-52000.0, 30.0, 9000.0), to(54000.0, -40.0, -7000.0);
        const std::vector<PathStar> stars = findPathStars(milky, from, to, kPathStarRadiusLy, 8);
        CHECK(stars.size() == 8);
        checkWellFormed(milky, from, to, stars);
        CHECK(!stars.empty() && stars.front().along < 0.2 && stars.back().along > 0.8);
    }

    if (failures == 0) std::printf("path_stars: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
