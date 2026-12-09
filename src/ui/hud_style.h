// The look of the HUD and the menus, in one place: a palette, a few text styles, and the widgets
// drawn with them. Everything goes through a ui::Canvas, which wraps the TextRenderer for one frame.
//
// Conventions
//   - Coordinates are framebuffer pixels, origin top-left, as everywhere else in the game.
//   - Sizes are written for a 1080-pixel-high window and passed through px(): px(12) is 12 pixels at
//     1080p, 16 at 1440p, 9 at 720p. Text sizes follow the same factor.
//   - Colours come from tone(): one accent (cyan), plain and dim text, amber for a warning, red for danger.
//   - Nothing here knows about the game: a widget is given its texts and numbers and draws them.
//
// Primitives
//   panel / window      a sheet of dark glass with a thin edge; window() adds a title bar
//   headline            a centred two-line heading in a panel (where the ship is)
//   text / tag          text in one of the styles of Type; tag() is a floating "name  detail" label
//   button              a row of a menu or of a list: label on the left, value on the right, lit when hot
//   slider / progress   a level that can be set, and one that is only shown
//   keycap / hints      a key in its little box, and a line such as "E: board    C: call the ship"
//   infoPanel           a titled list of "Label   value" rows (info bubbles, details)
//   notice              a short message in a pill, which can fade and slide in
//   arcGauge / reticle  flight instruments drawn round the centre of the view
//   marker / edgeArrow  brackets round a place in sight, an arrow towards one that is not
//   icon                small pictures drawn with lines
//   eased / appear      values that move smoothly from frame to frame, for needles and fades
//
// A list (bookmarks, an address book...) is a window() with one button() per entry: lay the rows out
// as Rects, test the cursor with Rect::contains() for both drawing (hot) and clicking.
#pragma once
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "render/text.h"

namespace wx::ui {

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(double px, double py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

enum class Tone { Accent, Text, Dim, Warn, Danger };
enum class Type {
    Body,      // running text
    Small,     // secondary lines, hints, scale marks
    Label,     // small capitals, spaced out: the name of a field (written in capitals whatever is given)
    Title,     // the title of a panel
    Value,     // a read-out
    Display,   // the name of the game
};
enum class Align { Left, Centre, Right };
enum class Icon { Gate, Planet, Star, Galaxy, Walker, Ship, Target, Drive, Info, Warning, City, Chat };

// A mark on a gauge: where along it (0 to 1) and what it says.
struct Tick {
    float at;
    std::string label;
};

// A gauge drawn as an arc beside the centre of the view; the needle eases towards `value`.
struct ArcGauge {
    bool left = true;                // on the left of the centre, or on the right
    std::string title, readout, note;
    float value = 0;                 // 0 (bottom) to 1 (top)
    std::vector<Tick> ticks;
    Tone tone = Tone::Accent;
};

class Canvas {
public:
    explicit Canvas(TextRenderer& renderer) : r_(renderer) {}

    // Call before drawing a frame: sets the scale from the window's size and advances the animations.
    void begin(int width, int height, double seconds);
    // The factor between sizes written for 1080p and pixels, for a window of this size.
    static float scaleFor(int width, int height);

    TextRenderer& renderer() { return r_; }
    float scale() const { return scale_; }
    float width() const { return w_; }
    float height() const { return h_; }
    // A size written for 1080p, in whole pixels (at least one).
    float px(float units) const;

    Rgba tone(Tone tone, float alpha = 1.0f) const;

    // Animation. eased(): a value that follows `target` smoothly, kept under `key` between frames.
    // appear(): 0 to 1 over `seconds` from the moment the content shown under `key` changed.
    float eased(std::string_view key, float target, float rate = 10.0f);
    float appear(std::string_view key, std::string_view content, float seconds = 0.25f);

    // Text.
    TextStyle style(Type type, bool halo = false) const;
    float textWidth(std::string_view s, Type type = Type::Body) const;
    float lineHeight(Type type = Type::Body) const;
    void text(float x, float y, std::string_view s, Type type, Rgba color, Align align = Align::Left, bool halo = false);
    // The text cut to fit a width, "..." standing for what was dropped: its end, or its start (for a
    // line being typed, whose end must stay in sight).
    std::string fit(std::string_view s, float width, Type type, bool keepEnd = false) const;
    // "name  detail" over the picture, with a halo: the name in the tone, the detail dimmer. (x, y) is
    // the top of the line, at its left, centre or right. Returns its width.
    float tagWidth(std::string_view name, std::string_view detail) const;
    float tag(float x, float y, std::string_view name, std::string_view detail, Tone tone, Align align = Align::Left, float opacity = 1.0f);

    // Surfaces.
    void scrim(float opacity);                                         // darkens the whole picture, behind a menu
    void panel(const Rect& r, float opacity = 0.72f, bool lit = false);   // lit: a glow round it, for the panel in front
    // A panel with a title bar; returns the rectangle left for the content.
    Rect window(const Rect& r, std::string_view title, std::string_view note = {});
    float windowHeader() const;                                        // the height window() keeps for its title bar
    // Two centred lines in a panel whose top is at y: a title with an icon, and a dimmer line under it.
    Rect headline(float cx, float y, Icon icon, std::string_view title, std::string_view sub);

    // Controls.
    void button(const Rect& r, std::string_view label, std::string_view value, bool hot, Tone valueTone = Tone::Accent, bool valueIsKey = false);
    void slider(const Rect& track, float fraction, bool hot);
    void progress(const Rect& r, float fraction, Tone tone);
    float keycapWidth(std::string_view key) const;
    float keycap(float x, float y, std::string_view key, float opacity = 1.0f);   // (x, y): top-left of a line of Small text
    // A line of hints, "Key: what it does" separated by three or more spaces. Short key names are
    // drawn as keycaps. (x, y) is the top of the line, at its left, centre or right.
    float hintsWidth(std::string_view line) const;
    void hints(float x, float y, std::string_view line, Align align = Align::Left, bool halo = false, float opacity = 1.0f);

    // A titled list: the first line is the title, the others rows written for a fixed pitch, such as
    // "Distance     4.2 ly" (the labels are dimmed, the columns kept). The panel stays inside the
    // screen; returns where it was drawn.
    // Align::Right: x is the panel's right edge.
    Rect infoPanel(float x, float y, const std::vector<std::string>& lines, Align align = Align::Left);
    // A short message in a pill centred on cx, its top at y. `visible` (0..1) fades and slides it in.
    void notice(float cx, float y, std::string_view message, Tone tone, float visible = 1.0f);

    // Instruments and markers.
    void reticle(float cx, float cy);
    void arcGauge(float cx, float cy, float radius, const ArcGauge& gauge);
    void marker(float x, float y, std::string_view name, std::string_view detail, Tone tone, float opacity = 1.0f);
    // An arrow at `radius` from (cx, cy) in the direction (dx, dy), with its label on the inner side.
    void edgeArrow(float cx, float cy, float dx, float dy, float radius, std::string_view name, std::string_view detail, Tone tone,
                   float opacity = 1.0f);
    void icon(Icon icon, float cx, float cy, float size, Rgba color);

private:
    struct Segment {                // one hint of a line of hints
        std::string_view key, what;
        bool cap = false;
    };
    std::vector<Segment> parseHints(std::string_view line) const;
    struct Eased {
        float value = 0;
        double touched = 0;
    };
    struct Appear {
        std::string content;
        double since = 0;
    };

    TextRenderer& r_;
    float scale_ = 1.0f, w_ = 1920.0f, h_ = 1080.0f;
    double now_ = 0, dt_ = 0;
    std::unordered_map<std::string, Eased> eased_;
    std::unordered_map<std::string, Appear> appear_;
};

}  // namespace wx::ui
