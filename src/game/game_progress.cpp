// The loop seen from the game: which rules hold, which ledger says what is lit and taken, and what
// the pilot has gathered (game/progress.h).
#include "game/game.h"

namespace wx {

uint64_t Game::unixNow() const {
    return uint64_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

// A scripted view shows a place, it does not play: every gate is lit and nothing costs anything.
// --play-rules holds a scene to the rules as well.
bool Game::rulesHold() const { return tour_ == Tour::Off && (opt_.playRules || (opt_.scene.empty() && !opt_.hasJump && !opt_.hasJumpGalaxy)); }

// The universe being played, the pilot's own ledger of it, and the server's when there is one.
void Game::followProgress() {
    const PlanetKey hub = universe_.home().params.isMilkyWay ? kEarthPlanetKey : PlanetKey{};
    progress_.follow(universe_.seed(), hub);
    naming_.clear();
}

WorldLedger& Game::ledger() { return net_.online() ? serverLedger_ : progress_.here().world; }
const WorldLedger& Game::ledger() const { return net_.online() ? serverLedger_ : progress_.here().world; }

bool Game::gateLit(const PlanetKey& gate) const { return !rulesHold() || ledger().lit(gate); }

// Written now and then, and as the game ends; what must not be lost says so at once.
void Game::saveProgress(bool now) {
    if (!now && time_ - progressSavedAt_ < 5.0) return;
    progressSavedAt_ = time_;
    std::string error;
    if (!progress_.save(error, unixNow())) notify("Progress not saved: " + error);
}

}  // namespace wx
