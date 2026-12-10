// The game on a server: connecting, the network messages, the chat and the multiplayer overlay.
#include "game/game.h"

namespace wx {

void Game::connectToServer(bool fromCommandLine) {
    if (opt_.hidden && !fromCommandLine) return;
    std::string host = settings_.server;
    uint16_t port = 7777;
    const size_t colon = host.rfind(':');
    if (colon != std::string::npos) {
        port = uint16_t(std::strtoul(host.c_str() + colon + 1, nullptr, 10));
        host.resize(colon);
    }
    if (host.empty() || port == 0) {
        notify("No server address");
        return;
    }
    disconnectFromServer();
    opt_.serverHost = host;
    opt_.serverPort = port;
    opt_.playerName = settings_.playerName.empty() ? std::string("Pilot") : settings_.playerName;
    netClient_ = std::make_unique<net::NetClient>();
    std::string err;
    if (!netClient_->connect(opt_.serverHost, opt_.serverPort, opt_.playerName, 0, err)) notify("Offline: " + err);
}

void Game::disconnectFromServer() {
    if (!netClient_) return;
    netClient_->disconnect();
    netClient_.reset();
    notify("Disconnected");
}

std::string Game::serverStatus() const {
    if (!netClient_) return "offline";
    switch (netClient_->state()) {
        case net::ConnectionState::Connected: return "connected";
        case net::ConnectionState::Connecting: return "connecting...";
        default: return "not connected";
    }
}

Game::~Game() {
    if (netClient_) netClient_->disconnect();
    netClient_.reset();
    loading_.reset();      // waits for the worker threads of a galaxy still being generated
    abandoned_.clear();
    audio_.reset();
    buildRenderer_.reset();
    siteRenderer_.reset();
    cockpit_.reset();
    ship_.reset();
    sunShadows_.reset();
    occlusion_.reset();
    bloom_.reset();
    environment_.reset();
    effects_.reset();
    scanRenderer_.reset();
    blackHole_.reset();
    nebulaRenderer_.reset();
    far_.reset();
    planets_.reset();
    stars_.reset();
    text_.reset();
    jobs_.reset();
    glfwDestroyWindow(window_);
    glfwTerminate();
}

void Game::addChatLine(const std::string& sender, const std::string& text, bool global) {
    ChatMessage m;
    m.senderName = sender;
    m.text = text;
    m.global = global;
    chatLog_.push_back(std::move(m));
    if (chatLog_.size() > 40) chatLog_.erase(chatLog_.begin(), chatLog_.begin() + ptrdiff_t(chatLog_.size() - 40));
}

void Game::handleChatKey(int key) {
    if (key == GLFW_KEY_ESCAPE) {
        chatInput_ = false;
        chatDraft_.clear();
        return;
    }
    if (key == GLFW_KEY_BACKSPACE) {
        if (!chatDraft_.empty()) chatDraft_.pop_back();
        return;
    }
    if (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) {
        submitChat();
        chatInput_ = false;
        chatDraft_.clear();
    }
}

void Game::submitChat() {
    if (chatDraft_.empty()) return;
    const ZoneKey zone{frame_.cell, inSystem_, inSystem_ ? system_.id : StarId{}, inSystem_ ? nearPlanet_ : -1};
    const bool online = netClient_ && netClient_->state() == net::ConnectionState::Connected;
    if (chatDraft_.rfind("/g ", 0) == 0) {
        const std::string msg = chatDraft_.substr(3);
        if (!msg.empty()) {
            if (online) netClient_->sendChat(true, zone, msg);
            else addChatLine(opt_.playerName, msg, true);
        }
        return;
    }
    if (chatDraft_.rfind("/claim ", 0) == 0) {
        const std::string name = chatDraft_.substr(7, kMaxTitleLen);
        if (!inSystem_ || nearPlanet_ < 0) {
            notify("Fly near a planet to claim it");
            return;
        }
        if (name.empty()) {
            notify("Usage: /claim <planet name>");
            return;
        }
        if (online) {
            netClient_->claimPlanet(currentPlanetKey(), name);
            notify("Claiming planet as " + name);
        } else {
            planetDiscovery_ = DiscoveryRecord{currentPlanetKey(), name, opt_.playerName, 0};
            notify("Named planet: " + name);
        }
        return;
    }
    if (chatDraft_.rfind("/parcel", 0) == 0) {
        std::string title;
        if (chatDraft_.size() > 8 && chatDraft_[7] == ' ') title = chatDraft_.substr(8);
        claimParcelHere(title);
        return;
    }
    if (online) netClient_->sendChat(false, zone, chatDraft_);
    else addChatLine(opt_.playerName, chatDraft_, false);
}

// GCC 15 reports this copy of an optional's strings as maybe uninitialized once the file is compiled
// on its own (a false positive of its inliner); the value is fully built before it is copied.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
void Game::updateNetwork(double dt) {
    if (!netClient_) return;
    netClient_->poll(dt);
    const net::ConnectionState st = netClient_->state();
    if (st != lastNetState_) {
        if (st == net::ConnectionState::Connected) {
            notify("Connected to " + opt_.serverHost + " as " + opt_.playerName);
            netClient_->requestDirectory(24);
            netSubscribed_ = false;
        } else if (st == net::ConnectionState::Failed) {
            notify("Server disconnected: " + netClient_->lastError());
        }
        lastNetState_ = st;
    }
    if (st != net::ConnectionState::Connected) return;

    if (inSystem_ && nearPlanet_ >= 0) {
        const PlanetKey cur = currentPlanetKey();
        if (!netSubscribed_ || subscribedPlanet_ != cur) {
            netClient_->subscribePlanet(cur);
            netSubscribed_ = true;
            subscribedPlanet_ = cur;
        }
    }

    netSendAccum_ += dt;
    if (netSendAccum_ >= 1.0 / 15.0) {
        netSendAccum_ = 0.0;
        RemotePlayerState ps;
        std::snprintf(ps.name, sizeof(ps.name), "%s", opt_.playerName.c_str());
        ps.zone = {frame_.cell, inSystem_, inSystem_ ? system_.id : StarId{}, inSystem_ ? nearPlanet_ : -1};
        ps.rot = rot_;
        ps.velKmS = shipVelDir_ * speedKmS_;
        if (inSystem_ && nearPlanet_ >= 0) {
            // Near a planet: in that planet's own frame, which turns with it, so that the others see
            // this player on the same ground whatever their clock reads.
            const Quat toBody = spin(nearPlanet_).conjugate();
            ps.posKm = toBody.rotate(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
            ps.rot = (toBody * rot_).normalized();
            ps.velKmS = toBody.rotate(ps.velKmS);
        } else if (inSystem_) {
            ps.posKm = sysKm_;
        } else {
            ps.posKm = dvec3();
        }
        ps.onFoot = onFoot_;
        ps.thrust = float(thrust_);
        ps.gear = float(onFoot_ ? 1.0 : (inSystem_ && nearPlanet_ >= 0 ? 1.0 - smoothstep(0.02, 0.08, altitudeKm_) : 0.0));
        ps.walked = float(stepDistance_);
        netClient_->sendPlayerState(ps);
    }

    for (const net::GateEventMsg& e : netClient_->drainGateEvents()) receiveGateEvent(e);
    for (ChatMessage& m : netClient_->drainChat()) {
        addChatLine(m.senderName, m.text, m.global);
    }
    for (const net::PlanetSnapshotMsg& snap : netClient_->drainSnapshots()) {
        if (!inSystem_ || nearPlanet_ < 0 || snap.planet != currentPlanetKey()) continue;
        planetDiscovery_.reset();
        if (snap.hasDiscovery) planetDiscovery_ = snap.discovery;
        planetParcels_ = snap.parcels;
        planetStructures_ = snap.structures;
        rebuildParcelCache();
    }
    bool parcelChanged = false;
    const PlanetKey curPlanet = currentPlanetKey();
    for (const net::DeltaBroadcastMsg& d : netClient_->drainDeltas()) {
        if (!inSystem_ || nearPlanet_ < 0 || d.planet != curPlanet) continue;
        switch (d.kind) {
            case net::DeltaKind::DiscoveryAdded:
                planetDiscovery_ = d.discovery;
                break;
            case net::DeltaKind::ParcelAdded: {
                const bool exists = std::any_of(planetParcels_.begin(), planetParcels_.end(),
                                                [&](const ParcelRecord& p) { return p.id == d.parcel.id; });
                if (!exists) {
                    planetParcels_.push_back(d.parcel);
                    parcelChanged = true;
                }
                break;
            }
            case net::DeltaKind::StructureAdded: {
                const bool exists = std::any_of(planetStructures_.begin(), planetStructures_.end(),
                                                [&](const StructureRecord& s) { return s.id == d.structure.id; });
                if (!exists) {
                    planetStructures_.push_back(d.structure);
                    parcelChanged = true;
                }
                break;
            }
            case net::DeltaKind::StructureRemoved: {
                const size_t before = planetStructures_.size();
                std::erase_if(planetStructures_, [&](const StructureRecord& s) { return s.id == d.removedStructureId; });
                if (planetStructures_.size() != before) parcelChanged = true;
                break;
            }
        }
    }
    if (parcelChanged) {
        rebuildParcelCache();
        if (buildMode_) updateBuildPreview();
    }
    for (const net::ActionResultMsg& r : netClient_->drainActionResults()) {
        // A discovery someone else published first is no failure: it is in the directory already.
        if (const auto it = std::find(publishRequests_.begin(), publishRequests_.end(), r.requestId); it != publishRequests_.end()) {
            publishRequests_.erase(it);
            if (r.error == ActionError::Ok) notify(r.message);
            continue;
        }
        if (r.error != ActionError::Ok) notify("Action failed: " + r.message);
        else if (!r.message.empty()) notify(r.message);
    }
    auto dirs = netClient_->drainDirectory();
    if (!dirs.empty()) {
        directoryEntries_ = std::move(dirs.back().entries);
        // What the directory lists was shared: its worlds are known.
        for (const BeaconRecord& b : directoryEntries_)
            if (b.planet.planet >= 0 && universe_.seed() == netClient_->universeSeed()) markKnown(b.planet.galaxy, b.planet.star, b.planet.planet);
    }
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

void Game::drawMultiplayerOverlay() {
    ui::Canvas& ui = *ui_;
    using ui::Tone;
    using ui::Type;
    const float W = float(fbW_), H = float(fbH_), lh = ui.lineHeight();

    if (netClient_ && netClient_->state() == net::ConnectionState::Connected && inSystem_) {
        for (const RemotePlayerState& rp : netClient_->remotePlayers()) {
            if (rp.zone.galaxy != frame_.cell || !rp.zone.inSystem || !(rp.zone.star == system_.id)) continue;
            dvec3 rpSysKm = rp.posKm;
            if (rp.zone.planet >= 0 && rp.zone.planet < int(system_.planets.size())) {
                rpSysKm = system_.planets[size_t(rp.zone.planet)].posKm + spin(rp.zone.planet).rotate(rp.posKm);
            }
            const dvec3 relKm = rpSysKm - sysKm_;
            const double distKm = length(relKm);
            if (distKm > 50000.0) continue;
            float x = 0, y = 0;
            if (project(relKm, x, y) && x > 0 && x < W && y > 0 && y < H) {
                // The name of another player, over them, with a small figure in front.
                const std::string distance = formatDistanceKm(distKm);
                const float size = ui.px(15), w = size + ui.px(6) + ui.tagWidth(rp.name, distance), left = std::round(x - w / 2), top = y - ui.px(38);
                ui.icon(ui::Icon::Walker, left + size / 2, top + lh / 2, size, ui.tone(Tone::Accent));
                ui.tag(left + size + ui.px(6), top, rp.name, distance, Tone::Accent);
            }
        }
    }

    const bool showChat = chatInput_ || (netClient_ && netClient_->state() == net::ConnectionState::Connected) || !chatLog_.empty();
    if (showChat) {
        const size_t keep = 6;
        const size_t first = chatLog_.size() > keep ? chatLog_.size() - keep : 0;
        const size_t rows = (chatLog_.size() - first) + (chatInput_ ? 1u : 0u);
        if (rows > 0) {
            const float pad = ui.px(14), bw = ui.px(500), bh = float(rows) * lh + ui.px(20), bx = ui.px(16),
                        by = H - bh - ui.px(16) - (onFoot_ ? ui.lineHeight(Type::Small) + ui.px(30) : 0.0f);   // on foot, above the bar of prompts
            ui.panel({bx, by, bw, bh}, chatInput_ ? 0.78f : 0.55f, chatInput_);
            float y = by + ui.px(10);
            for (size_t i = first; i < chatLog_.size(); ++i) {
                // Who speaks, then what is said; a message to everyone is marked [G] and in the accent colour.
                const ChatMessage& m = chatLog_[i];
                const std::string who = std::string(m.global ? "[G] " : "") + (m.senderName.empty() ? "" : m.senderName + ":");
                const TextStyle bold{FontFace::SemiBold, ui.style(Type::Body).size, 0, 0};
                float x = bx + pad;
                if (!who.empty()) {
                    text_->text(x, y, who, ui.tone(m.global ? Tone::Accent : Tone::Dim), bold);
                    x += text_->textWidth(who, bold) + ui.px(7);
                }
                ui.text(x, y, ui.fit(m.text, bx + bw - pad - x, Type::Body), Type::Body, ui.tone(Tone::Text, m.global ? 1.0f : 0.90f));
                y += lh;
            }
            if (chatInput_) {
                // The line being typed, after a mark; the cursor blinks.
                ui.text(bx + pad, y, ">", Type::Body, ui.tone(Tone::Accent));
                const float x = bx + pad + ui.textWidth(">") + ui.px(8);
                const std::string draft = ui.fit(chatDraft_, bx + bw - pad - x - ui.px(10), Type::Body, true);
                ui.text(x, y, draft, Type::Body, ui.tone(Tone::Text));
                if (std::fmod(time_, 1.0) < 0.5) text_->rect(x + ui.textWidth(draft) + ui.px(2), y + ui.px(2), ui.px(2), lh - ui.px(4), ui.tone(Tone::Accent));
            }
        }
    }

    if (showDirectory_) {
        std::vector<std::string> lines;
        lines.push_back("Galactic Directory  (" + keyName(settings_.key[int(Action::Directory)]) + " to close)");
        if (netClient_ && netClient_->state() == net::ConnectionState::Connected) {
            if (directoryEntries_.empty()) {
                lines.push_back("No public beacons registered yet");
            } else {
                for (size_t i = 0; i < std::min<size_t>(directoryEntries_.size(), 12); ++i) {
                    const BeaconRecord& b = directoryEntries_[i];
                    std::string pcode;
                    encodePlanetCode(b.planet, frame_.cell, pcode);
                    lines.push_back(fmt("%-10s %-20s %u online  %u visits", pcode.c_str(), b.title.substr(0, 20).c_str(),
                                        unsigned(b.onlineCount), unsigned(b.visits)));
                }
            }
        } else {
            lines.push_back("Offline solo mode - launch with --server HOST:PORT");
            std::string pcode;
            if (inSystem_ && nearPlanet_ >= 0 && planetKnown(nearPlanet_) && encodePlanetCode(currentPlanetKey(), frame_.cell, pcode)) {
                lines.push_back("Current world: " + formatDisplayAddress(planetDisplayName(system_.planets[size_t(nearPlanet_)]), pcode));
            }
        }
        ui.infoPanel(W - ui.px(12), ui.px(90), lines, ui::Align::Right);   // under the bookmarks tab, on the right
    }
}

}  // namespace wx
