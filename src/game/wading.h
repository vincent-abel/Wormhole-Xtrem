// A walker in the water of a river, a lake or the sea: whether he wades or swims, where he is in his
// strokes, how his eyes ride on the water, and the beats that are heard and that ripple the surface.
// It knows nothing of the game: it is given the depth of the water and how far he moved.
#pragma once
#include <vector>

namespace wx {

inline constexpr double kFloatM = 1.3;       // water deeper than this carries the walker, his eyes just over it
inline constexpr double kFootholdM = 1.15;   // and he finds his feet again where it is shallower than this

enum class Footing { Dry, Wading, Swimming };
const char* footingName(Footing footing);    // "WADING"; empty on dry ground

// Something the water shows and lets hear.
struct WaterBeat {
    enum class Kind {
        Step,        // a leg pushed through shallow water
        Stroke,      // a hand that enters the water
        Splash,      // the body falls into it
        Leave,       // the walker comes out, dripping
        Tread,       // a swimmer who stays where he is
    };
    Kind kind = Kind::Step;
    double strength = 1;      // 0..1
    int side = 1;             // the left (-1) or the right (1) of the walker
};

class Wader {
public:
    struct Input {
        double depthM = 0;    // of the water where he is; 0 on land, on a roof or on a deck over it
        double movedM = 0;    // since the last update
        double fellMS = 0;    // how fast he came down on the water in this update, if he fell
        double dt = 0;
    };
    // Moves him on; returns what happened.
    const std::vector<WaterBeat>& update(const Input& in);
    void reset() { *this = Wader(); }

    Footing footing() const { return footing_; }
    double depthM() const { return depthM_; }               // of the water, not of his legs
    double sunkM() const { return depthM_ < kFloatM ? depthM_ : kFloatM; }
    // The crawl: radians, the right hand enters at 0 and the left one at pi; and how much of it shows,
    // 0 for someone who treads water .. 1.
    double stroke() const { return stroke_; }
    double stroking() const { return stroking_; }
    double swimming() const { return swimming_; }           // eases between 0 and 1 with the footing
    // How far the eyes are from where the water would hold them at rest (metres, up), and how far the
    // head leans to the side (radians, to the right).
    double bobM() const;
    double rollRad() const;
    // How far the eyes are under the surface: 0 or less while they are out of it.
    double underM() const;

private:
    Footing footing_ = Footing::Dry;
    double depthM_ = 0, stroke_ = 0, stroking_ = 0, swimming_ = 0, treading_ = 0, time_ = 0;
    double stepM_ = 0, treadS_ = 0;
    double diveM_ = 0, diveMS_ = 0;                         // a plunge, and the water bringing him up again
    int side_ = 1;
    std::vector<WaterBeat> beats_;
};

}  // namespace wx
