// Tests for the probe scanner: radius steps, formations, deterministic signatures and the lock rules.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

#include "galaxy/galaxy.h"
#include "galaxy/real_stars.h"
#include "galaxy/system.h"
#include "scan/probes.h"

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

void testSteps() {
    CHECK(scanStepCount(ScanScale::Galactic) == 6);
    CHECK(scanStepCount(ScanScale::System) == 8);
    CHECK(scanRadius(ScanScale::Galactic, 0) == 256.0);
    CHECK(scanRadius(ScanScale::Galactic, 5) == 8.0);
    CHECK(scanRadius(ScanScale::Galactic, 99) == 8.0);      // clamped
    CHECK(scanRadius(ScanScale::System, 0) == 16.0);
    CHECK(scanRadius(ScanScale::System, 6) == 0.25);
    CHECK(scanRadius(ScanScale::System, 7) == 0.05);
    CHECK(scanRadius(ScanScale::System, -3) == 16.0);
    for (ScanScale s : {ScanScale::Galactic, ScanScale::System})
        for (int i = 1; i < scanStepCount(s); ++i) CHECK(scanRadius(s, i) < scanRadius(s, i - 1));
}

void testFormations() {
    for (Formation kind : {Formation::Tetra4, Formation::Pinpoint8}) {
        ProbeFormation f{kind, dvec3(10, -4, 3), 2};
        const std::vector<dvec3> probes = probePositions(f, ScanScale::Galactic);
        CHECK(int(probes.size()) == formationProbeCount(kind));
        dvec3 mean;
        for (const dvec3& p : probes) {
            CHECK(std::fabs(length(p - f.centre) - 0.5 * scanRadius(ScanScale::Galactic, 2)) < 1e-9);
            mean += p;
        }
        mean = mean / double(probes.size());
        CHECK(length(mean - f.centre) < 1e-9);
    }
    CHECK(scanCooldownSeconds(Formation::Tetra4) < scanCooldownSeconds(Formation::Pinpoint8));
}

Signature sampleSignature(float radius, float strength) {
    Signature s;
    s.key = PlanetKey{{0, 0, 0}, StarId{CellKey{1, 3, 4, 5}, 0}, 2};
    s.number = 104;
    s.pos = dvec3(100, 20, -30);
    s.signal.em = strength;
    s.signal.signatureRadius = radius;
    s.band = SignalBand::EM;
    s.strength = strength;
    s.kind = SignatureKind::SciFi;
    s.place = "Testworld b";
    return s;
}

void testLockRules() {
    const Signature s = sampleSignature(1.0f, 0.9f);
    // Far away: nothing.
    int hits = -1;
    CHECK(scanLock({Formation::Tetra4, s.pos + dvec3(2000, 0, 0), 0}, ScanScale::Galactic, s, &hits) == 0 && hits == 0);
    // Centred and tight: every probe reaches it and the lock is full.
    CHECK(scanLock({Formation::Pinpoint8, s.pos, 5}, ScanScale::Galactic, s, &hits) == 100 && hits == 8);
    CHECK(scanLock({Formation::Tetra4, s.pos, 5}, ScanScale::Galactic, s, &hits) == 100 && hits == 4);
    // Centred but wide: found, far from locked.
    const int wide = scanLock({Formation::Tetra4, s.pos, 0}, ScanScale::Galactic, s, &hits);
    CHECK(hits == 4 && wide > 0 && wide < 50);
    // Tightening the radius on the same centre never loses lock.
    int last = 0;
    for (int step = 0; step < scanStepCount(ScanScale::Galactic); ++step) {
        const int lock = scanLock({Formation::Tetra4, s.pos, step}, ScanScale::Galactic, s);
        CHECK(lock >= last);
        last = lock;
    }
    // One probe only: capped at 20 %. Push the centre so that only one tetra probe reaches.
    {
        ProbeFormation f{Formation::Tetra4, dvec3(), 3};
        const double r = scanRadius(ScanScale::Galactic, 3);
        const dvec3 corner = normalize(dvec3(1, 1, 1));
        f.centre = s.pos - corner * (1.45 * r);
        const int lock = scanLock(f, ScanScale::Galactic, s, &hits);
        CHECK(hits == 1);
        CHECK(lock > 0 && lock <= 20);
    }
    // Two or three probes: capped at 60 %.
    {
        ProbeFormation f{Formation::Tetra4, s.pos + dvec3(0, 0, 0), 5};
        const double r = scanRadius(ScanScale::Galactic, 5);
        bool sawPartial = false;
        for (double off = 0.5; off < 1.6; off += 0.02) {
            f.centre = s.pos + dvec3(off * r, 0.13 * r, 0);
            const int lock = scanLock(f, ScanScale::Galactic, s, &hits);
            if (hits >= 2 && hits <= 3) {
                sawPartial = true;
                CHECK(lock <= 60);
            }
            if (hits == 1) CHECK(lock <= 20);
        }
        CHECK(sawPartial);
    }
    // A small signature needs a tighter formation than a large one.
    const Signature small = sampleSignature(0.6f, 0.3f), large = sampleSignature(1.3f, 0.96f);
    CHECK(scanLock({Formation::Tetra4, small.pos, 4}, ScanScale::Galactic, small) < 100);
    CHECK(scanLock({Formation::Tetra4, large.pos, 4}, ScanScale::Galactic, large) == 100);
    CHECK(scanLock({Formation::Tetra4, small.pos, 4}, ScanScale::Galactic, small) < scanLock({Formation::Tetra4, large.pos, 4}, ScanScale::Galactic, large));
    CHECK(scanLock({Formation::Tetra4, small.pos, 5}, ScanScale::Galactic, small) == 100);
    // The smallest and faintest signature still locks at the last step of both scales.
    Signature faint = sampleSignature(0.6f, 0.0f);
    CHECK(scanLock({Formation::Tetra4, faint.pos, scanStepCount(ScanScale::Galactic) - 1}, ScanScale::Galactic, faint) == 100);
    faint.pos = dvec3(0.4, 0.0, 0.9);
    CHECK(scanLock({Formation::Tetra4, faint.pos, scanStepCount(ScanScale::System) - 1}, ScanScale::System, faint) == 100);
    CHECK(scanLock({Formation::Tetra4, faint.pos, 0}, ScanScale::System, faint) < 50);
    // Pinpoint forgives an off-centre formation more than tetra does.
    const ProbeFormation offT{Formation::Tetra4, s.pos + dvec3(0.2 * 8.0, 0, 0), 5};
    const ProbeFormation offP{Formation::Pinpoint8, s.pos + dvec3(0.2 * 8.0, 0, 0), 5};
    CHECK(scanLock(offP, ScanScale::Galactic, s) > scanLock(offT, ScanScale::Galactic, s));
}

void testTiersAndLabels() {
    CHECK(lockTier(0) == LockTier::Red);
    CHECK(lockTier(24) == LockTier::Red);
    CHECK(lockTier(25) == LockTier::Yellow);
    CHECK(lockTier(74) == LockTier::Yellow);
    CHECK(lockTier(75) == LockTier::Amber);
    CHECK(lockTier(99) == LockTier::Amber);
    CHECK(lockTier(100) == LockTier::Green);

    ScanResult r;
    r.sig = sampleSignature(1.0f, 0.9f);
    CHECK(signatureName(r.sig) == "SIG-104");
    r.lockPct = 10;
    CHECK(scanResultLabel(r, {0, 0, 0}) == "Strong EM emission");
    r.lockPct = 40;
    CHECK(scanResultLabel(r, {0, 0, 0}) == "Sci-fi civilization");
    r.lockPct = 80;
    CHECK(scanResultLabel(r, {0, 0, 0}) == "Sci-fi civilization, Testworld b");
    r.lockPct = 100;
    const std::string full = scanResultLabel(r, {0, 0, 0});
    CHECK(full.find("Testworld b  [") != std::string::npos && full.back() == ']');
    Signature two = r.sig;
    two.signal.biosphere = 0.8f;
    two.signal.thermal = 0.5f;
    two.signal.em = 0.0f;
    two.band = SignalBand::Biosphere;
    two.second = SignalBand::Thermal;
    two.hasSecond = true;
    CHECK(rawSignalText(two) == "Biosphere + Thermal");
}

void testScannerKeepsBest() {
    const Signature s = sampleSignature(1.0f, 0.9f);
    ProbeScanner scanner;
    std::vector<ScanResult> res = scanner.scan({Formation::Tetra4, s.pos, 3}, ScanScale::Galactic, {s});
    CHECK(res.size() == 1);
    const int first = res[0].lockPct;
    CHECK(first > 0 && first < 100);
    CHECK(scanner.best(s.key) == first);
    // A worse scan keeps the best lock; a scan that misses it still lists it.
    res = scanner.scan({Formation::Tetra4, s.pos + dvec3(5000, 0, 0), 0}, ScanScale::Galactic, {s});
    CHECK(res.size() == 1 && res[0].lockPct == first && res[0].hits == 0);
    res = scanner.scan({Formation::Tetra4, s.pos, 5}, ScanScale::Galactic, {s});
    CHECK(res.size() == 1 && res[0].lockPct == 100);
    CHECK(length(res[0].estimate - s.pos) < 1e-9 && res[0].uncertainty == 0.0);
    scanner.reset();
    CHECK(scanner.best(s.key) == 0 && scanner.tracked() == 0);
    // A tighter scan that locks less still places the signature better: the lock stays, the place improves.
    {
        ProbeScanner sc;
        sc.scan({Formation::Tetra4, s.pos, 0}, ScanScale::Galactic, {s});
        int lockWide = 0, lock = 0;
        dvec3 eWide, e;
        double uWide = 0, u = 0;
        CHECK(sc.bestOf(s.key, lockWide, eWide, uWide));
        // Off centre at a tight radius: a lower lock, a smaller sphere.
        const int tightLock = scanLock({Formation::Tetra4, s.pos + dvec3(40.0, 0, 0), 2}, ScanScale::Galactic, s);
        CHECK(tightLock > 0 && tightLock < lockWide);
        sc.scan({Formation::Tetra4, s.pos + dvec3(40.0, 0, 0), 2}, ScanScale::Galactic, {s});
        CHECK(sc.bestOf(s.key, lock, e, u));
        CHECK(lock == lockWide);
        CHECK(u < uWide && length(e - s.pos) < length(eWide - s.pos) + 1e-9);
    }
    // The estimate is nearer the truth as the lock grows, and never farther than its uncertainty.
    dvec3 e1, e2;
    double u1 = 0, u2 = 0;
    scanEstimate(s, ScanScale::Galactic, 20, 64.0, e1, u1);
    scanEstimate(s, ScanScale::Galactic, 80, 64.0, e2, u2);
    CHECK(u2 < u1);
    CHECK(length(e1 - s.pos) <= u1 + 1e-9 && length(e2 - s.pos) <= u2 + 1e-9);
    dvec3 e1b;
    double u1b = 0;
    scanEstimate(s, ScanScale::Galactic, 20, 64.0, e1b, u1b);
    CHECK(length(e1 - e1b) == 0.0);
}

// The signatures of a region are a pure function of the seed, and a scan centred on one finds it.
void testSignatures() {
    const Galaxy galaxy(42);
    const PlanetKey hub = kEarthPlanetKey;
    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<Signature> a = galacticSignatures(galaxy, {0, 0, 0}, kSolGalacticPos, 256.0, hub);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const std::vector<Signature> b = galacticSignatures(galaxy, {0, 0, 0}, kSolGalacticPos, 256.0, hub);
    std::printf("galactic signatures within 256 ly of Sol: %zu (%.1f ms)\n", a.size(), ms);
    CHECK(!a.empty());
    CHECK(a.size() == b.size());
    int civilized = 0, gates = 0;
    bool solFound = false;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        CHECK(a[i].key == b[i].key && a[i].number == b[i].number && length(a[i].pos - b[i].pos) == 0.0);
        CHECK(length(a[i].pos - kSolGalacticPos) <= 256.0);
        CHECK(a[i].number >= 100 && a[i].number < 1000);
        CHECK(a[i].key.planet >= 0 && a[i].key.star.index == 0 && a[i].key.star.cell.level == 1);
        CHECK(a[i].strength > 0.0f);
        if (a[i].kind == SignatureKind::Gate) ++gates;
        else ++civilized;
        if (a[i].key.star == kSolStarId) {
            solFound = true;
            CHECK(a[i].kind == SignatureKind::SciFi);     // the hub, Earth
            CHECK(a[i].key == kEarthPlanetKey);
        }
    }
    std::printf("  %d with a civilization, %d gates alone\n", civilized, gates);
    CHECK(solFound);
    CHECK(civilized > 0 && gates > 0);

    // The system scale: the planets of Sol that give a signature, in AU from the Sun.
    const std::vector<Star> solCell = galaxy.generateCell(kSolCell);
    const StarSystem sol = generateSystem(galaxy, kSolStarId, solCell[0]);
    const std::vector<Signature> inSol = systemSignatures(sol, {0, 0, 0}, hub);
    CHECK(!inSol.empty());
    bool earth = false;
    for (const Signature& s : inSol) {
        if (s.key == kEarthPlanetKey) {
            earth = true;
            CHECK(std::fabs(length(s.pos) - 1.0) < 0.1);   // Earth is about 1 AU out
            CHECK(s.state == SettlementState::Metropolis);
            // A tight pinpoint formation on Earth locks it.
            CHECK(scanLock({Formation::Pinpoint8, s.pos, scanStepCount(ScanScale::System) - 1}, ScanScale::System, s) == 100);
        }
    }
    CHECK(earth);

    // A scan centred on one galactic signature finds it at once, and locks it when tightened.
    const Signature& target = a[a.size() / 2];
    ProbeScanner scanner;
    std::vector<ScanResult> res = scanner.scan({Formation::Tetra4, target.pos, 0}, ScanScale::Galactic, a);
    bool found = false;
    for (const ScanResult& r : res)
        if (r.sig.key == target.key) found = r.lockPct > 0;
    CHECK(found);
    // Follow the estimates down the steps, as a pilot would.
    dvec3 centre = target.pos + dvec3(60, -40, 20);
    int lock = 0;
    for (int step = 0; step < scanStepCount(ScanScale::Galactic); ++step) {
        for (int tries = 0; tries < 2; ++tries) {
            res = scanner.scan({Formation::Pinpoint8, centre, step}, ScanScale::Galactic, a);
            for (const ScanResult& r : res)
                if (r.sig.key == target.key) {
                    lock = r.lockPct;
                    centre = r.estimate;
                }
        }
    }
    CHECK(lock == 100);
}

}  // namespace

int main() {
    testSteps();
    testFormations();
    testLockRules();
    testTiersAndLabels();
    testScannerKeepsBest();
    testSignatures();
    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("probes: all tests passed\n");
    return 0;
}
