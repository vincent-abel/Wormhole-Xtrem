// The hyperdrive on its own: a fake game moves the ship, generates galaxies when told, and records
// what the drive reports.
#include <cmath>
#include <cstdio>
#include <vector>

#include "game/hyperdrive.h"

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

class FakeGame final : public DriveHost {
public:
    Hyperdrive* drive = nullptr;
    dvec3 posLy;
    Quat rot;
    GalaxyDesc frame;
    bool galaxyGenerated = false;
    std::vector<GalaxyDesc> loads;
    int switches = 0;
    int forgotten = 0;
    std::vector<double> burnt;
    std::vector<int> arrivals;
    std::vector<Sound> sounds;

    void loadGalaxy(const GalaxyDesc& desc) override { loads.push_back(desc); }
    void forgetGalaxy() override { ++forgotten; }
    bool enterGalaxy() override {
        if (!galaxyGenerated) return false;
        const GalaxyDesc to = loads.back();
        posLy = Universe::convertPoint(frame, to, posLy);
        drive->changeFrame(frame, to);
        frame = to;
        ++switches;
        return true;
    }
    void move(const dvec3& ly) override { posLy += ly; }
    void burn(double fuel) override { burnt.push_back(fuel); }
    void turn(const Quat& r) override { rot = r; }
    void arrived(int facingCity) override { arrivals.push_back(facingCity); }
    void sound(Sound s) override { sounds.push_back(s); }

    DriveSituation at(bool steering = false, bool falling = false) const {
        DriveSituation s;
        s.rot = rot;
        s.steering = steering;
        s.falling = falling;
        return s;
    }
    bool heard(Sound s) const {
        for (Sound x : sounds)
            if (x == s) return true;
        return false;
    }
};

JumpAim aimAt(const dvec3& toLy, double stopLy = 0) {
    JumpAim aim;
    aim.toLy = toLy;
    aim.stopLy = stopLy;
    aim.label = "there";
    return aim;
}

// Runs the drive at 60 frames a second until it is back in normal space, or for a minute at most.
double fly(FakeGame& game, Hyperdrive& drive) {
    double t = 0;
    while (drive.phase() != Drive::Normal && t < 60.0) {
        drive.update(1.0 / 60.0, game.at());
        t += 1.0 / 60.0;
    }
    return t;
}

bool near(const dvec3& a, const dvec3& b, double eps) { return length(a - b) <= eps; }

}  // namespace

int main() {
    // A jump to a star: it charges, turning the ship, then crosses the tunnel and ends short of the star.
    {
        FakeGame game;
        Hyperdrive drive(game);
        game.drive = &drive;
        const dvec3 star(30.0, 0.0, 40.0);   // 50 ly away
        CHECK(drive.jump(game.at(), aimAt(star, 2.0)) == JumpVerdict::Accepted);
        CHECK(drive.phase() == Drive::Charging);
        CHECK(drive.label() == "there");
        CHECK(!drive.forced());
        CHECK(drive.jump(game.at(), aimAt(star)) == JumpVerdict::Busy);
        drive.update(0.5, game.at());
        CHECK(drive.phase() == Drive::Charging);
        CHECK(std::fabs(drive.progress() - 0.5 / kChargeSeconds) < 1e-12);
        CHECK(dot(basisFromQuat(game.rot).fwd, normalize(star)) > 0.5);   // turning towards the star
        drive.update(1.0, game.at());
        CHECK(drive.phase() == Drive::Hyper);
        CHECK(game.heard(Sound::JumpStart));
        CHECK(drive.entering().has_value() && *drive.entering() == 0.0);
        CHECK(!drive.leaving());
        // About 15 s to a nearby star.
        CHECK(drive.duration() > 12.5 && drive.duration() < 20.0);
        const double t = fly(game, drive);
        CHECK(std::fabs(t - drive.duration()) < 0.05);
        CHECK(near(game.posLy, normalize(star) * 48.0, 1e-9));
        CHECK(game.heard(Sound::JumpEnd));
        CHECK(game.arrivals.size() == 1 && game.arrivals[0] == -1);
        CHECK(drive.progress() == 0.0);
    }
    // Fuel: a jump dearer than the tank is refused, a charge given up costs nothing, and the fuel is
    // burnt once, as the jump begins.
    {
        FakeGame game;
        Hyperdrive drive(game);
        game.drive = &drive;
        JumpAim aim = aimAt({0, 0, 50.0});
        aim.fuel = 6.0;
        DriveSituation at = game.at();
        at.fuel = 5.9;
        CHECK(drive.jump(at, aim) == JumpVerdict::NoFuel && drive.phase() == Drive::Normal);
        at.fuel = 6.0;
        CHECK(drive.jump(at, aim) == JumpVerdict::Accepted);
        drive.update(1.0, game.at());
        drive.update(0.1, game.at(true));
        CHECK(drive.phase() == Drive::Normal && game.burnt.empty());
        CHECK(drive.jump(at, aim) == JumpVerdict::Accepted);
        fly(game, drive);
        CHECK(game.burnt.size() == 1 && game.burnt[0] == 6.0);
        // The emergency coil: free, and slow to charge.
        JumpAim coil = aimAt({0, 0, -5.0});
        coil.chargeSeconds = 30.0;
        CHECK(drive.jump(at, coil) == JumpVerdict::Accepted);
        drive.update(15.0, game.at());
        CHECK(drive.phase() == Drive::Charging && std::fabs(drive.progress() - 0.5) < 1e-12);
        drive.update(15.0, game.at());
        CHECK(drive.phase() == Drive::Hyper && game.burnt.size() == 1);
    }
    // The tunnel's way in and way out.
    {
        FakeGame game;
        Hyperdrive drive(game);
        game.drive = &drive;
        drive.wormhole({0, 0, 1000.0}, "wormhole", std::nullopt);
        drive.update(0.45, game.at());
        CHECK(drive.entering() && std::fabs(*drive.entering() - 0.5) < 1e-12);
        drive.update(1.0, game.at());
        CHECK(!drive.entering() && !drive.leaving());
        drive.update(drive.duration() - 1.45 - 0.55, game.at());
        CHECK(drive.leaving() && std::fabs(*drive.leaving() - 0.5) < 1e-9);
    }
    // Jumps refused: the ship is already there, a black hole holds it, or the drive is busy.
    {
        FakeGame game;
        Hyperdrive drive(game);
        game.drive = &drive;
        CHECK(drive.jump(game.at(), aimAt({0, 0, 1.0}, 1.0)) == JumpVerdict::Arrived);     // within 1.05 stops
        CHECK(drive.jump(game.at(), aimAt({})) == JumpVerdict::Arrived);                   // no distance at all
        JumpAim close = aimAt({0, 0, 0.1});
        close.closeLy = 0.2;
        CHECK(drive.jump(game.at(), close) == JumpVerdict::Arrived);
        CHECK(drive.jump(game.at(false, true), aimAt({0, 0, 10.0})) == JumpVerdict::DrivesDead);
        CHECK(drive.phase() == Drive::Normal);
        CHECK(game.loads.empty() && game.sounds.empty());
    }
    // Touching the controls cancels a charge; a captured ship's charge stands still.
    {
        FakeGame game;
        Hyperdrive drive(game);
        game.drive = &drive;
        CHECK(drive.jump(game.at(), aimAt({0, 0, 10.0})) == JumpVerdict::Accepted);
        drive.update(1.0, game.at(false, true));
        CHECK(drive.phase() == Drive::Charging && drive.progress() == 0.0);
        drive.update(0.1, game.at(true));
        CHECK(drive.phase() == Drive::Normal);
        CHECK(length(game.posLy) == 0.0);
    }
    // Aborting drops out of hyperspace where the ship is; a wormhole cannot be aborted.
    {
        FakeGame game;
        Hyperdrive drive(game);
        game.drive = &drive;
        drive.jump(game.at(), aimAt({0, 0, 10.0}));
        drive.update(2.0, game.at());
        drive.update(5.0, game.at());
        drive.abort();
        CHECK(drive.phase() == Drive::Normal);
        CHECK(game.posLy.z > 0.0 && game.posLy.z < 10.0);
        CHECK(game.arrivals.empty());

        CHECK(drive.wormhole({0, 0, 100.0}, "wormhole", std::nullopt) == JumpVerdict::Accepted);
        CHECK(drive.phase() == Drive::Hyper && drive.forced());
        CHECK(game.heard(Sound::GateTravel));
        drive.abort();
        CHECK(drive.phase() == Drive::Hyper);
        drive.halt();
        CHECK(drive.phase() == Drive::Normal && !drive.forced());
    }
    // A jump to another galaxy: generated while the ship flies, the frame changes at mid-course, and
    // the ship waits in the tunnel while the galaxy is not ready.
    {
        FakeGame game;
        Hyperdrive drive(game);
        game.drive = &drive;
        game.frame.cell = {0, 0, 0};
        GalaxyDesc there;
        there.cell = {1, 0, 0};
        there.rot = Quat::axisAngle({0, 1, 0}, 0.5);
        there.name = "There";
        JumpAim aim = aimAt({Universe::kCellLy, 0, 0}, 1000.0);
        aim.galaxy = there;
        CHECK(drive.jump(game.at(), aim) == JumpVerdict::Accepted);
        CHECK(game.loads.size() == 1 && game.loads[0].name == "There");
        CHECK(drive.destinationGalaxy() && drive.destinationGalaxy()->name == "There");
        CHECK(drive.duration() > 25.0 && drive.duration() <= 31.5);
        for (int i = 0; i < 60 * 40; ++i) drive.update(1.0 / 60.0, game.at());
        CHECK(drive.phase() == Drive::Hyper);
        CHECK(std::fabs(drive.progress() - 0.5) < 1e-12);    // waiting at mid-course
        CHECK(game.switches == 0);
        game.galaxyGenerated = true;
        fly(game, drive);
        CHECK(game.switches == 1);
        CHECK(!drive.destinationGalaxy());
        CHECK(game.frame.name == "There");
        // The vector was re-expressed in the new frame: the ship ends where it would have in the old one.
        const dvec3 endOld = dvec3(Universe::kCellLy - 1000.0, 0, 0);
        const dvec3 endNew = Universe::convertPoint(GalaxyDesc{}, there, endOld);
        CHECK(near(game.posLy, endNew, 1e-3));
    }
    // A jump to another galaxy that ends before its time (its charge cancelled by the controls, the ship
    // halted, or the pilot dropping out of the tunnel) is forgotten, and so is the galaxy being generated:
    // the next jump, to a star, stays in this one.
    enum class End { Steered, Halted, Aborted };
    for (const End end : {End::Steered, End::Halted, End::Aborted}) {
        FakeGame game;
        Hyperdrive drive(game);
        game.drive = &drive;
        game.galaxyGenerated = true;
        GalaxyDesc there;
        there.cell = {1, 0, 0};
        JumpAim aim = aimAt({Universe::kCellLy, 0, 0}, 1000.0);
        aim.galaxy = there;
        CHECK(drive.jump(game.at(), aim) == JumpVerdict::Accepted);
        if (end == End::Aborted) {
            drive.update(2.0, game.at());
            CHECK(drive.phase() == Drive::Hyper);
        }
        if (end == End::Steered) drive.update(0.1, game.at(true));
        else if (end == End::Halted) drive.halt();
        else drive.abort();
        CHECK(drive.phase() == Drive::Normal);
        CHECK(!drive.destinationGalaxy());
        CHECK(game.forgotten == 1);
        CHECK(drive.jump(game.at(), aimAt({0, 0, 10.0})) == JumpVerdict::Accepted);
        fly(game, drive);
        CHECK(game.switches == 0 && game.forgotten == 1);
        CHECK(near(game.posLy, {0, 0, 10.0}, 1e-9));
    }
    // A jump to a city comes out facing it; aiming again moves the end of the jump.
    {
        FakeGame game;
        Hyperdrive drive(game);
        game.drive = &drive;
        JumpAim aim = aimAt({0, 0, 1.0});
        aim.facingCity = 3;
        CHECK(drive.jump(game.at(), aim) == JumpVerdict::Accepted);
        drive.aimAgain({0, 0, 2.0});
        fly(game, drive);
        CHECK(near(game.posLy, {0, 0, 2.0}, 1e-12));
        CHECK(game.arrivals.size() == 1 && game.arrivals[0] == 3);
        // The next jump forgets the city.
        drive.wormhole({0, 0, 1.0}, "wormhole", std::nullopt);
        fly(game, drive);
        CHECK(game.arrivals.size() == 2 && game.arrivals[1] == -1);
    }
    // The free jump goes in steps of ten, between a thousandth of a light-year and a hundred thousand.
    {
        FakeGame game;
        Hyperdrive drive(game);
        CHECK(drive.freeJumpLy() == 100.0);
        for (int i = 0; i < 6; ++i) drive.jumpFurther();
        CHECK(drive.freeJumpLy() == 100000.0);
        for (int i = 0; i < 12; ++i) drive.jumpNearer();
        CHECK(std::fabs(drive.freeJumpLy() - 0.001) < 1e-12);
    }
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("hyperdrive: all checks passed\n");
    return 0;
}
