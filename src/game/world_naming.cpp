#include "game/world_naming.h"

#include <algorithm>

#include "world/gameplay.h"
#include "world/gate_state.h"

namespace wx {

void WorldNaming::propose(const PlanetKey& world) {
    if (world.planet < 0 || host_.nameState(world) != NameState::Free) return;
    if (std::find(offers_.begin(), offers_.end(), world) != offers_.end()) return;
    if (offers_.empty()) left_ = kOfferSeconds;
    offers_.push_back(world);
}

void WorldNaming::update(double dt) {
    if (typing_) {
        if (host_.nameState(typed_) == NameState::Named) {
            host_.notify("Someone has just named this world");
            cancel();
        }
        return;      // the proposal waits for the line to be finished
    }
    if (offers_.empty()) return;
    left_ -= dt;
    if (left_ <= 0 || host_.nameState(offers_.front()) != NameState::Free) drop();
}

void WorldNaming::clear() {
    offers_.clear();
    typing_ = false;
    draft_.clear();
}

void WorldNaming::drop() {
    if (!offers_.empty()) offers_.erase(offers_.begin());
    left_ = kOfferSeconds;
}

bool WorldNaming::open(const std::optional<PlanetKey>& nearWorld) {
    if (typing_) return true;
    if (offers_.empty() && (!nearWorld || nearWorld->planet < 0)) {
        host_.notify("Fly near a world to name it");
        return false;
    }
    const PlanetKey world = offers_.empty() ? *nearWorld : offers_.front();
    switch (host_.nameState(world)) {
        case NameState::Free: break;
        case NameState::Named: host_.notify("This world has a name already"); return false;
        case NameState::Unknown: host_.notify("Cannot name a world that is not known: probe it, or fly closer"); return false;
        case NameState::Sol: host_.notify("The planets of Sol have their names already"); return false;
    }
    typing_ = true;
    typed_ = world;
    draft_.clear();
    return true;
}

void WorldNaming::type(uint32_t c) {
    if (!typing_ || int(draft_.size()) >= play::kWorldNameMax) return;
    // The characters a name keeps (cleanWorldName); a space only between two words.
    const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    if (letter || (c == ' ' && !draft_.empty() && draft_.back() != ' ')) draft_ += char(c);
}

void WorldNaming::erase() {
    if (typing_ && !draft_.empty()) draft_.pop_back();
}

void WorldNaming::confirm() {
    if (!typing_) return;
    const PlanetKey world = typed_;
    const std::string name = cleanWorldName(draft_);
    cancel();
    if (!name.empty()) host_.giveName(world, name);
}

void WorldNaming::cancel() {
    if (!typing_) return;
    typing_ = false;
    draft_.clear();
    if (!offers_.empty() && offers_.front() == typed_) drop();
}

const PlanetKey* WorldNaming::world() const {
    if (typing_) return &typed_;
    return offers_.empty() ? nullptr : &offers_.front();
}

}  // namespace wx
