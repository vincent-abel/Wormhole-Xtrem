#include "game/wading.h"

#include <algorithm>
#include <cmath>

#include "core/math.h"

namespace wx {

namespace {
constexpr double kEyesOverM = 0.4;           // of a swimmer at rest, over the surface
constexpr double kWetM = 0.04;               // less than this only wets the soles
constexpr double kWadingStepM = 0.75;
constexpr double kTreadSeconds = 1.7;
constexpr double kRise = 2.2;                // 1/s: how quickly the water brings a diver up
}  // namespace

const char* footingName(Footing footing) { return footing == Footing::Wading ? "WADING" : footing == Footing::Swimming ? "SWIMMING" : ""; }

const std::vector<WaterBeat>& Wader::update(const Input& in) {
    beats_.clear();
    if (in.dt <= 0) return beats_;
    const Footing before = footing_;
    const double speed = in.movedM / in.dt;
    depthM_ = std::max(in.depthM, 0.0);
    time_ += in.dt;
    if (depthM_ < kWetM) footing_ = Footing::Dry;
    else if (depthM_ >= kFloatM) footing_ = Footing::Swimming;
    else if (before != Footing::Swimming || depthM_ < kFootholdM) footing_ = Footing::Wading;

    // Into the water: a fall throws it up and takes the head under when it is deep enough.
    if (footing_ != Footing::Dry && in.fellMS > 1.5) {
        beats_.push_back({WaterBeat::Kind::Splash, saturate(0.35 + in.fellMS / 9.0) * saturate(0.3 + depthM_), side_});
        if (footing_ == Footing::Swimming) diveMS_ = std::min(in.fellMS, 14.0);
    } else if (footing_ == Footing::Swimming && before != Footing::Swimming) {
        beats_.push_back({WaterBeat::Kind::Splash, before == Footing::Dry ? 0.7 : 0.4, side_});
    } else if (footing_ == Footing::Dry && before != Footing::Dry) {
        beats_.push_back({WaterBeat::Kind::Leave, 0.7, side_});
    }

    const bool swims = footing_ == Footing::Swimming;
    swimming_ += ((swims ? 1.0 : 0.0) - swimming_) * std::min(1.0, 3.5 * in.dt);
    stroking_ += ((swims && speed > 0.3 ? 1.0 : 0.0) - stroking_) * std::min(1.0, 3.0 * in.dt);
    if (swims && speed > 0.3) {
        // Faster swimming is longer strokes as much as quicker ones.
        const double cycleM = lerp(2.5, 4.2, saturate((speed - 1.7) / 2.2)), was = stroke_;
        stroke_ += in.movedM / cycleM * 2.0 * kPi;
        const double force = 0.55 + 0.45 * saturate((speed - 1.5) / 2.0);
        if (was < kPi && stroke_ >= kPi) beats_.push_back({WaterBeat::Kind::Stroke, force, -1});
        if (stroke_ >= 2.0 * kPi) {
            stroke_ = std::fmod(stroke_, 2.0 * kPi);
            beats_.push_back({WaterBeat::Kind::Stroke, force, 1});
        }
        treadS_ = 0;
    } else if (swims) {
        treadS_ += in.dt;
        if (treadS_ > kTreadSeconds) {
            treadS_ = 0;
            side_ = -side_;
            beats_.push_back({WaterBeat::Kind::Tread, 0.35, side_});
        }
    } else if (footing_ == Footing::Wading) {
        stepM_ += in.movedM;
        if (stepM_ > kWadingStepM) {
            stepM_ = 0;
            side_ = -side_;
            beats_.push_back({WaterBeat::Kind::Step, 0.35 + 0.65 * saturate(depthM_ / 0.8) * saturate(speed / 4.0), side_});
        }
    }

    // The plunge, as a weight on a spring that does not swing.
    const double pull = -kRise * kRise * diveM_ - 2.0 * kRise * diveMS_;
    diveMS_ += pull * in.dt;
    diveM_ = std::max(0.0, diveM_ + diveMS_ * in.dt);
    if (swims) diveM_ = std::min(diveM_, std::max(depthM_ - 0.6, 0.0));
    else diveM_ = diveMS_ = 0;
    return beats_;
}

double Wader::bobM() const {
    // Up as a hand pulls, down as it glides; a swell for who treads water.
    const double crawl = 0.055 * std::sin(2.0 * stroke_ + 0.6) - 0.06, tread = 0.030 * std::sin(time_ * 2.1) + 0.012 * std::sin(time_ * 3.7 + 1.0);
    return swimming_ * lerp(tread, crawl, stroking_) - diveM_;
}

double Wader::rollRad() const { return swimming_ * (stroking_ * 0.055 * std::sin(stroke_) + (1.0 - stroking_) * 0.012 * std::sin(time_ * 1.3)); }

double Wader::underM() const { return footing_ == Footing::Swimming ? -(kEyesOverM + bobM()) : -1.0; }

}  // namespace wx
