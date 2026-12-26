// Keyboard and mouse: the window callbacks and the keys of each mode.
#include "game/game.h"

namespace wx {

void Game::onChar(GLFWwindow* w, unsigned int codepoint) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    ++g->inputEvents_;
    if (g->swallowNextChar_) {
        g->swallowNextChar_ = false;
        return;
    }
    if (g->menu_.character(codepoint)) return;     // a field of the menu being typed in
    if (g->naming_.typing()) {
        g->naming_.type(codepoint);
        return;
    }
    if (g->net_.chatOpen()) {
        if (!g->menu_.isOpen()) g->net_.type(codepoint);
        return;
    }
    if (!g->dialUi_ || codepoint > 127) return;
    const int symbol = gateSymbolFromChar(char(codepoint));
    // The key that closes the console (see interact) is not a symbol; every other letter and digit is.
    const int closes = g->settings_.key[int(Action::Interact)];
    if (!g->menu_.isOpen() && symbol >= 0 && std::toupper(int(codepoint)) != closes) g->dialSymbol(symbol);
}

void Game::onCursorPos(GLFWwindow* w, double x, double y) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    g->winCursorX_ = x;
    g->winCursorY_ = y;
}

void Game::onWindowSize(GLFWwindow* w, int width, int height) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    g->winW_ = width;
    g->winH_ = height;
}

void Game::onIconify(GLFWwindow* w, int iconified) { static_cast<Game*>(glfwGetWindowUserPointer(w))->iconified_ = iconified == GLFW_TRUE; }

void Game::onWindowPos(GLFWwindow* w, int, int) { static_cast<Game*>(glfwGetWindowUserPointer(w))->windowMoved_ = true; }

void Game::onFramebufferSize(GLFWwindow* w, int width, int height) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    g->newFbW_ = width;
    g->newFbH_ = height;
}

// Where the cursor is now, asked of the window system: after the cursor was captured or let go, when
// the position kept from the events may not have caught up yet.
void Game::readCursor(GLFWwindow* w, double& x, double& y) {
    glfwGetCursorPos(w, &winCursorX_, &winCursorY_);
    x = winCursorX_;
    y = winCursorY_;
}

void Game::onScroll(GLFWwindow* w, double, double dy) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    ++g->inputEvents_;
    if (g->menu_.isOpen() || g->typing()) return;
    if (g->bookmarkListOpen() && g->overBookmarkHud(g->cursorX_, g->cursorY_)) {   // the wheel scrolls the list
        g->bookmarks_.scroll(dy);
        return;
    }
    if (g->builder_.building() && g->onFoot_ && !g->dialUi_) {
        g->builder_.stepPrefab(dy > 0 ? 1 : (dy < 0 ? -1 : 0));
        return;
    }
    // With Ctrl held the wheel moves the chase camera nearer or further; alone it is the throttle.
    if (glfwGetKey(w, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS || glfwGetKey(w, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS)
        g->camBackKm_ = clampd(g->camBackKm_ * std::pow(1.15, -dy), kChaseBackKm * kChaseNearFactor, kChaseBackKm * kChaseFarFactor);
    else
        g->throttle_ = clampd(g->throttle_ * std::pow(1.3, dy), 0.02, 50.0);
}

// The mouse can be captured only when someone holds it: not in the hidden, screenshot and recording runs.
bool Game::canCaptureMouse() const { return !opt_.hidden && opt_.screenshot.empty() && opt_.record.empty() && opt_.mouseX < 0; }

// Captured mouse-look: the cursor is hidden and the mouse steers without a button held.
void Game::setMouseLook(bool on) {
    if (on && (!canCaptureMouse() || dialUi_)) return;
    mouseLook_ = on;
    glfwSetInputMode(window_, GLFW_CURSOR, mouseLook_ || looking_ || orbiting_ ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    if (glfwRawMouseMotionSupported()) glfwSetInputMode(window_, GLFW_RAW_MOUSE_MOTION, mouseLook_ ? GLFW_TRUE : GLFW_FALSE);
    readCursor(window_, lastX_, lastY_);
}

// The direction the picture is drawn along. In flight it is the ship's attitude turned by the angles
// of the free look; on foot, the walker's look, rolling a little with the steps.
Quat Game::viewRotation() const {
    if (onFoot_) return (rot_ * Quat::axisAngle({0, 0, 1}, 0.006 * footBobAmount_ * std::sin(footBob_) - wader_.rollRad())).normalized();
    // From the pilot's seat the view leans with the hull when it stands on a slope.
    const Quat ship = chaseView_ ? rot_ : restLean(rot_);
    return (ship * Quat::axisAngle({0, 1, 0}, camYaw_) * Quat::axisAngle({1, 0, 0}, camPitch_)).normalized();
}

void Game::onMouseButton(GLFWwindow* w, int button, int action, int) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    ++g->inputEvents_;
    if (g->typing()) return;
    if (g->menu_.isOpen()) {
        if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
            g->menuPointer();
            g->menuClick();
        }
        return;
    }
    if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
        double x, y;
        g->pointerPosition(x, y);
        if (g->bookmarkHudClick(x, y)) return;
    }
    if (button == GLFW_MOUSE_BUTTON_RIGHT) {
        // Held: the mouse steers the ship, or the walker's look.
        g->looking_ = action == GLFW_PRESS;
        glfwSetInputMode(w, GLFW_CURSOR, g->looking_ || g->mouseLook_ || g->orbiting_ ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
        g->readCursor(w, g->lastX_, g->lastY_);
    } else if (button == GLFW_MOUSE_BUTTON_LEFT) {
        // A click selects what is under the cursor; a drag turns the camera round the ship (see handleInput).
        if (action == GLFW_PRESS) {
            g->leftDown_ = true;
            g->leftDragPx_ = 0;
        } else if (g->leftDown_) {
            if (!g->orbiting_) g->clickPending_ = true;
            g->leftDown_ = g->orbiting_ = false;
            glfwSetInputMode(w, GLFW_CURSOR, g->looking_ || g->mouseLook_ ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
            g->readCursor(w, g->lastX_, g->lastY_);
        }
    } else if (button == GLFW_MOUSE_BUTTON_MIDDLE && action == GLFW_PRESS) {
        if (g->builder_.building() && g->onFoot_ && !g->dialUi_) g->builder_.removeAimed(g->buildSituation());
        else g->camRecentre_ = true;
    }
}

void Game::onKey(GLFWwindow* w, int key, int, int action, int) {
    auto* g = static_cast<Game*>(glfwGetWindowUserPointer(w));
    ++g->inputEvents_;
    if (g->net_.chatOpen()) {
        if (action == GLFW_PRESS || action == GLFW_REPEAT) g->handleChatKey(key);
        return;
    }
    if (g->naming_.typing()) {
        if (action == GLFW_PRESS || action == GLFW_REPEAT) g->handleNamingKey(key);
        return;
    }
    if (action != GLFW_PRESS) return;
    if (g->menu_.isOpen()) {
        g->menuKey(key);
        return;
    }
    if (g->contractUi_ && g->contractUiKey(key)) return;
    // One owner for each key (see game/input_focus.h): the open bookmarks list takes its keys before
    // the game, and the console's symbols are typed (onChar), not taken as actions as well.
    const KeyFocus focus = g->keyFocus();
    if (focus == KeyFocus::BookmarkList && g->bookmarkPanelKey(key)) return;
    if (focus == KeyFocus::Console && consoleSymbolKey(key, g->settings_.key[int(Action::Interact)])) return;
    // Keys that are not the player's to change: Esc, the digits and Backspace.
    if (key == GLFW_KEY_ESCAPE) {
        if (g->dialUi_) g->dialUi_ = false;
        else if (g->builder_.building()) g->builder_.stopBuilding();
        else g->openMenu(MenuPage::Main);
        return;
    }
    // The chat, the beacons list, parcels and building: keys the player can change, which act before
    // the others and take the key for themselves. Enter always opens the chat as well.
    auto bound = [&](Action a) { return key == g->settings_.key[int(a)]; };
    if (!g->dialUi_ && (bound(Action::Chat) || key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER)) {
        g->net_.openChat();
        g->swallowNextChar_ = key != GLFW_KEY_ENTER && key != GLFW_KEY_KP_ENTER;   // the key's own letter is not typed
        if (g->mouseLook_) g->setMouseLook(false);
        return;
    }
    if (!g->dialUi_ && bound(Action::BookmarksList)) {
        g->setBookmarkPanel(!g->bookmarks_.isOpen());
        return;
    }
    if (!g->dialUi_ && bound(Action::Directory)) {
        g->net_.nextDirectoryTab();
        if (g->net_.directoryOpen()) g->setBookmarkPanel(false);   // they share the right of the screen
        return;
    }
    if (g->onFoot_ && !g->dialUi_ && bound(Action::ClaimParcel)) {
        g->builder_.claim("", g->buildSituation());
        return;
    }
    if (g->onFoot_ && !g->dialUi_ && bound(Action::BuildMode)) {
        // Build mode and the list both want Backspace and the wheel.
        if (!g->builder_.building() && !g->builder_.parcels().empty()) g->setBookmarkPanel(false);
        g->builder_.toggleBuilding(g->buildSituation());
        return;
    }
    if (g->builder_.building() && g->onFoot_ && !g->dialUi_) {
        Builder& b = g->builder_;
        if (key >= GLFW_KEY_1 && key <= GLFW_KEY_9) return b.selectPrefab(uint16_t(key - GLFW_KEY_1));
        if (key == GLFW_KEY_0) return b.selectPrefab(9);
        if (key == GLFW_KEY_MINUS || key == GLFW_KEY_EQUAL) return b.stepPrefab(key == GLFW_KEY_EQUAL ? 1 : -1);
        if (key == GLFW_KEY_Q) return b.turnPrefab(-1);
        if (key == GLFW_KEY_R) return b.turnPrefab(1);
        if (key == GLFW_KEY_M) return b.nextMaterial();
        if (key == GLFW_KEY_Y) return b.nextStyle(g->buildSituation());
        if (key == GLFW_KEY_BACKSPACE) return b.removeAimed(g->buildSituation());
    }
    if (key >= GLFW_KEY_0 && key <= GLFW_KEY_9 && !g->onFoot_ && !g->dialUi_) g->targetBody(key - GLFW_KEY_0);
    if ((key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) && g->dialUi_ && !g->siteLit()) g->installCore();
    if (key == GLFW_KEY_BACKSPACE && g->dialUi_) g->gate_.eraseLastSign();
    // A key may be bound to several actions (E rolls the ship in flight and opens its door on the ground).
    for (int i = 0; i < kActionCount; ++i)
        if (g->settings_.key[i] == key) g->press(Action(i));
}

bool Game::held(Action action) const {
    for (const Options::KeyPress& p : opt_.presses)
        if (p.seconds > 0 && time_ >= p.at && time_ < p.at + p.seconds && p.action == actionInfo(action).id) return true;
    return glfwGetKey(window_, settings_.key[int(action)]) == GLFW_PRESS;
}

// For scripted checks: the keys of --press go down when their time comes.
void Game::pressScripted(double before) {
    for (const Options::KeyPress& p : opt_.presses)
        if (before < p.at && time_ >= p.at) {
            if (p.action == "click") {
                onMouseButton(window_, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
                onMouseButton(window_, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
            }
            if (p.action == "enter") onKey(window_, GLFW_KEY_ENTER, 0, GLFW_PRESS, 0);
            if (p.action.rfind("key:", 0) == 0) {
                onKey(window_, p.action[4], 0, GLFW_PRESS, 0);
                onChar(window_, unsigned(p.action[4]));
            }
            for (int i = 0; i < kActionCount; ++i)
                if (p.action == actionInfo(Action(i)).id) onKey(window_, settings_.key[i], 0, GLFW_PRESS, 0);
        }
}

// What a key does when it goes down; the keys that act while held are read in handleInput and updateShip.
void Game::press(Action action) {
    switch (action) {
        case Action::Help: showHelp_ = !showHelp_; break;
        case Action::Details: showDetails_ = !showDetails_; break;
        case Action::Save: saveGame(); break;
        case Action::Load: loadGame(); break;
        case Action::Bookmark: addBookmark(); break;
        case Action::DScan:
            if (onFoot_ || dialUi_) break;
            scanner_.toggleDScan();
            break;
        case Action::Probes:
            if (onFoot_ || dialUi_) break;
            scanner_.toggleProbes(scanSituation());
            break;
        case Action::ProbeScan: if (!onFoot_ && !dialUi_) scanner_.startScan(); break;
        case Action::ProbeWider: if (!onFoot_ && !dialUi_) scanner_.changeRadius(-1); break;
        case Action::ProbeTighter: if (!onFoot_ && !dialUi_) scanner_.changeRadius(1); break;
        case Action::ProbeNext: if (!onFoot_ && !dialUi_) scanner_.centreOnNext(); break;
        case Action::ProbeFormation: if (!onFoot_ && !dialUi_) scanner_.toggleFormation(); break;
        case Action::TutorialNext: nextInTutorial(); break;
        case Action::NameWorld: if (!dialUi_) openNaming(); break;
        case Action::Contracts: if (!dialUi_ && !builder_.building()) toggleContractUi(); break;
        case Action::TargetCentre: if (!onFoot_ && !dialUi_) targetGalacticCentre(); break;
        case Action::View: chaseView_ = !chaseView_; break;
        case Action::MouseLook: setMouseLook(!mouseLook_); break;
        case Action::CameraBack: if (!dialUi_) camRecentre_ = true; break;
        case Action::Interact: if (onFoot_ || landed_) interact(); break;
        case Action::CallShip: callShip(); break;
        case Action::Jump: if (!onFoot_) startJump(); break;
        case Action::Abort:
            if (hyperdrive_.phase() != Drive::Normal) hyperdrive_.abort();   // drop out of hyperspace here
            else target_.reset();
            break;
        case Action::JumpFurther: hyperdrive_.jumpFurther(); break;
        case Action::JumpNearer: hyperdrive_.jumpNearer(); break;
        case Action::Darker: exposureGain_ = std::max(exposureGain_ / 1.5, 0.01); break;
        case Action::Brighter: exposureGain_ = std::min(exposureGain_ * 1.5, 1000.0); break;
        case Action::LevelHorizon:
            if (inSystem_ && nearPlanet_ >= 0) {
                dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
                dvec3 fwd = basisFromQuat(rot_).fwd;
                dvec3 flat = fwd - up * dot(fwd, up);
                if (length(flat) > 1e-6) rot_ = quatLookAt(flat, up);
            }
            break;
        default: break;
    }
}

void Game::handleInput(double dt) {
    double x = winCursorX_, y = winCursorY_;
    if (typing()) {
        lastX_ = x;
        lastY_ = y;
        return;
    }
    double yaw = 0, pitch = 0, roll = 0;
    if (dialUi_ && mouseLook_) setMouseLook(false);         // the console needs the cursor
    // A left drag of more than a few pixels turns the camera round the ship, not the ship.
    if (leftDown_ && !orbiting_) {
        leftDragPx_ += std::fabs(x - lastX_) + std::fabs(y - lastY_);
        if (leftDragPx_ > 6.0 && !onFoot_ && !dialUi_) {
            orbiting_ = true;
            camRecentre_ = false;
            if (canCaptureMouse()) glfwSetInputMode(window_, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
            readCursor(window_, x, y);
            lastX_ = x;
            lastY_ = y;
        }
    }
    // The mouse reports its moves in bursts that do not fall evenly on the frames; what it moved
    // is spread over about two frames, so a steady sweep turns at a steady rate.
    const double spread = dt > 0 ? 1.0 - std::exp(-dt / 0.035) : 0.0;
    if (orbiting_) {
        orbitYaw_ -= (x - lastX_) * 0.004;
        orbitPitch_ -= (y - lastY_) * 0.004;
    } else if (looking_ || mouseLook_) {
        mouseYaw_ -= (x - lastX_) * 0.0022;
        mousePitch_ -= (y - lastY_) * 0.0022;
    } else {
        mouseYaw_ = mousePitch_ = 0;
    }
    if (!orbiting_) orbitYaw_ = orbitPitch_ = 0;
    camYaw_ = std::remainder(camYaw_ + orbitYaw_ * spread, 2.0 * kPi);
    camPitch_ = clampd(camPitch_ + orbitPitch_ * spread, -1.45, 1.45);
    orbitYaw_ -= orbitYaw_ * spread;
    orbitPitch_ -= orbitPitch_ * spread;
    yaw += mouseYaw_ * spread;
    pitch += mousePitch_ * spread;
    mouseYaw_ -= mouseYaw_ * spread;
    mousePitch_ -= mousePitch_ * spread;
    if (mouseLook_) {
        // With the mouse captured, what is aimed at is what is in the middle of the picture.
        cursorX_ = fbW_ * 0.5;
        cursorY_ = fbH_ * 0.5;
    } else if (!looking_ && !orbiting_ && opt_.mouseX < 0) {
        cursorX_ = x * fbW_ / std::max(winW_, 1);
        cursorY_ = y * fbH_ / std::max(winH_, 1);
    }
    lastX_ = x;
    lastY_ = y;
    auto down = [&](int key) { return glfwGetKey(window_, key) == GLFW_PRESS; };
    const double turn = 1.2 * dt;
    if (onFoot_) {
        // On foot the arrow keys turn the head at a rate that builds up and dies down, not at once.
        const double wantedRate = (down(GLFW_KEY_LEFT) ? 1.6 : 0.0) - (down(GLFW_KEY_RIGHT) ? 1.6 : 0.0);
        footTurnRate_ += (wantedRate - footTurnRate_) * std::min(1.0, 9.0 * dt);
        yaw += footTurnRate_ * dt;
        if (!bookmarkListOpen()) {    // the open bookmarks list takes Up and Down
            if (down(GLFW_KEY_UP)) pitch += turn;
            if (down(GLFW_KEY_DOWN)) pitch -= turn;
        }
        turnRate_ = {};
    } else {
        // In flight the keys turn the ship at a rate that takes about a tenth of a second to build up
        // and to die down: quick enough to aim, without the jolt of a turn that starts at full rate.
        const double rate = 1.2;
        const bool upDown = !bookmarkListOpen();      // the open bookmarks list takes Up and Down
        const dvec3 wanted((down(GLFW_KEY_LEFT) ? rate : 0.0) - (down(GLFW_KEY_RIGHT) ? rate : 0.0),
                           upDown ? (down(GLFW_KEY_UP) ? rate : 0.0) - (down(GLFW_KEY_DOWN) ? rate : 0.0) : 0.0,
                           landed_ ? 0.0 : (held(Action::RollLeft) ? rate : 0.0) - (held(Action::RollRight) ? rate : 0.0));
        turnRate_ += (wanted - turnRate_) * (1.0 - std::exp(-11.0 * dt));
        if (length(wanted) == 0.0 && length(turnRate_) < 1e-3) turnRate_ = {};
        yaw += turnRate_.x * dt;
        pitch += turnRate_.y * dt;
        roll += turnRate_.z * dt;
    }
    if (onFoot_) {
        // A walker turns about the vertical and looks up or down; no roll.
        if (nearPlanet_ >= 0 && tour_ == Tour::Off && leavingShip_ <= 0) {
            const dvec3 up = normalize(sysKm_ - system_.planets[size_t(nearPlanet_)].posKm);
            footHeading_ = normalize(Quat::axisAngle(up, yaw).rotate(footHeading_));
            footPitch_ = clampd(footPitch_ + pitch, -1.4, 1.4);
        }
        return;
    }
    if (landed_) roll = 0;   // E leaves the ship when it stands on the ground
    rot_ = (rot_ * Quat::axisAngle({0, 1, 0}, yaw) * Quat::axisAngle({1, 0, 0}, pitch) * Quat::axisAngle({0, 0, 1}, roll)).normalized();
}

}  // namespace wx
