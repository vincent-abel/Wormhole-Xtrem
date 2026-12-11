// Naming a world nobody has named: when a probe locks one, the HUD proposes it for a while without
// taking anything from the pilot; a key opens a field to type the name in. The same key names the
// world the ship is near, as long as it has no name.
//
// The module keeps the proposals and the line being typed. What it needs of the game goes through
// NamingHost: whether a world may be named, and where the name goes (the server, or the pilot's file).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "world/types.h"

namespace wx {

enum class NameState {
    Free,       // known, and nobody has named it
    Named,
    Unknown,    // the pilot has not found it yet
    Sol,        // one of the Sun's planets, which have their names
};

class NamingHost {
public:
    virtual NameState nameState(const PlanetKey& world) const = 0;
    virtual void giveName(const PlanetKey& world, const std::string& name) = 0;
    virtual void notify(const std::string& text) = 0;

protected:
    ~NamingHost() = default;
};

class WorldNaming {
public:
    static constexpr double kOfferSeconds = 20.0;    // how long a proposal stays

    explicit WorldNaming(NamingHost& host) : host_(host) {}

    // A probe has just locked this world: it is proposed if it has no name, after those already waiting.
    void propose(const PlanetKey& world);
    // Each frame: a proposal that has waited long enough leaves, and so does a world someone else
    // has named meanwhile, even while its name is being typed.
    void update(double dt);
    // Another universe: nothing of the old one is proposed any more.
    void clear();

    // The key: names the world proposed, or else the one the ship is near. Says why it cannot.
    // True when the field has opened.
    bool open(const std::optional<PlanetKey>& nearWorld);

    // The field, while typing().
    bool typing() const { return typing_; }
    void type(uint32_t codepoint);       // a letter, a digit, a space or a hyphen, while there is room
    void erase();
    void confirm();                      // gives the name; an empty one leaves as cancel() does
    void cancel();

    // What the HUD shows: the world whose name is asked for, null when there is none, and the line typed.
    const PlanetKey* world() const;
    const std::string& draft() const { return draft_; }
    double offerLeft() const { return left_; }       // seconds the proposal stays, when it is not being typed

private:
    void drop();                                     // the world shown, for the next one waiting

    NamingHost& host_;
    std::vector<PlanetKey> offers_;                  // the first one is shown
    double left_ = 0;
    bool typing_ = false;
    PlanetKey typed_;                                // the world being named, offered or not
    std::string draft_;
};

}  // namespace wx
