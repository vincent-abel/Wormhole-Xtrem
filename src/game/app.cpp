#include "game/app.h"
// The game: construction, the main loop, loading, audio, screenshots and the recorded soundtrack.
#include "game/game.h"
#include "game/post_shaders.h"
#include "render/alien_folk.h"

namespace wx {

namespace {
// With $WORMHOLE_GL_DEBUG set, the driver checks every call and reports what it finds wrong: on the
// thread of the faulty call, so that a debugger stops in it.
void APIENTRY onGlMessage(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei, const GLchar* message, const void*) {
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) return;
    std::fprintf(stderr, "GL %s (source 0x%x, type 0x%x, id %u): %s\n", severity == GL_DEBUG_SEVERITY_HIGH ? "error" : "warning", source, type, id, message);
}
}  // namespace

Game::Game(const Options& options) : opt_(options), universe_(options.seed) {
    // A plain start opens the title menu with nothing loaded; anything asked on the command line
    // (a scene, a position, a save, a recording...) goes straight into the world as before.
    const bool asked = !opt_.scene.empty() || opt_.load || opt_.lostEarth || opt_.hasPosition || opt_.hasGalaxy || opt_.hasJump || opt_.hasJumpGalaxy ||
                       !opt_.record.empty() || !opt_.serverHost.empty() ||
                       (!opt_.menu.empty() && opt_.menu != "title" && opt_.menu != "tutorial" && opt_.menu.rfind("guide", 0) != 0);
    if (!asked) {
        // While the window opens and the player is on the title menu, the galaxy Play starts in is
        // made on other threads.
        const GalaxyDesc home = universe_.home();
        homeGalaxy_ = HomeGalaxy{universe_.seed(), home.cell, std::async(std::launch::async, [params = home.params] {
                                     return buildGalaxyData(std::make_shared<const Galaxy>(params));
                                 })};
    }
    // So are the models read, for the world to find them ready.
    const std::string assets = opt_.noModels ? std::string() : findAssetsDirectory(opt_.assetsDir);
    const std::vector<std::string> extra = opt_.modelFile.empty() ? std::vector<std::string>{} : std::vector<std::string>{opt_.modelFile};
    modelsLoading_ = std::async(std::launch::async, [assets, extra] { return model::loadModelCatalog(assets.empty() ? std::string() : assets + "/models", extra); });
    if (!glfwInit()) throw std::runtime_error("could not initialise GLFW (is a display available?)");
    windowSystem_.started = true;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, opt_.hidden ? GLFW_FALSE : GLFW_TRUE);
    const bool glDebug = !environment("WORMHOLE_GL_DEBUG").empty();
    if (glDebug) glfwWindowHint(GLFW_OPENGL_DEBUG_CONTEXT, GLFW_TRUE);
    GLFWmonitor* monitor = nullptr;
    if (opt_.fullscreen) {
        monitor = glfwGetPrimaryMonitor();
        const GLFWvidmode* mode = glfwGetVideoMode(monitor);
        opt_.width = mode->width;
        opt_.height = mode->height;
    }
    window_ = glfwCreateWindow(opt_.width, opt_.height, "Relays of Dawn", monitor, nullptr);
    if (!window_) throw std::runtime_error("could not create an OpenGL 4.5 window");
    windowSystem_.window = window_;
    glfwMakeContextCurrent(window_);
    glfwSwapInterval(opt_.screenshot.empty() && opt_.record.empty() ? 1 : 0);
    if (glDebug) {
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugMessageCallback(onGlMessage, nullptr);
    }
    glfwSetWindowUserPointer(window_, this);
    glfwSetScrollCallback(window_, onScroll);
    glfwSetMouseButtonCallback(window_, onMouseButton);
    glfwSetKeyCallback(window_, onKey);
    glfwSetCharCallback(window_, onChar);
    glfwSetCursorPosCallback(window_, onCursorPos);
    glfwSetWindowSizeCallback(window_, onWindowSize);
    glfwSetFramebufferSizeCallback(window_, onFramebufferSize);
    glfwSetWindowPosCallback(window_, onWindowPos);
    glfwSetWindowIconifyCallback(window_, onIconify);
    glfwGetWindowSize(window_, &winW_, &winH_);
    glfwGetCursorPos(window_, &winCursorX_, &winCursorY_);

    // Reversed depth (1 at the near plane, 0 at infinity) keeps precision from one metre to light-years.
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glClearDepth(0.0);
    glDepthFunc(GL_GREATER);

    tonemapProgram_ = makeProgram("tonemap", kBlitVs, kTonemapFs);
    copyProgram_ = makeProgram("copy", kBlitVs, kCopyFs);
    noise_ = makeNoiseTexture3D();
    glGenVertexArrays(1, &emptyVao_);
    glfwGetFramebufferSize(window_, &fbW_, &fbH_);
    newFbW_ = fbW_;
    newFbH_ = fbH_;
    createTargets(fbW_, fbH_);
    sunShadows_ = std::make_unique<SunShadowMaps>(2048);
    occlusion_ = std::make_unique<AmbientOcclusion>();
    bloom_ = std::make_unique<Bloom>();
    temporal_ = std::make_unique<TemporalAntialiasing>();

    jobs_ = std::make_unique<JobSystem>(std::max(2u, std::thread::hardware_concurrency() - 1));
    text_ = std::make_unique<TextRenderer>();
    ui_ = std::make_unique<ui::Canvas>(*text_);
    synth_ = std::make_unique<Synth>(opt_.seed);
    if (!opt_.hidden && !opt_.mute) audio_ = std::make_unique<AudioOutput>(*synth_);
    // The player's settings; scripted runs keep the defaults unless a file is named.
    const std::string settingsPath = !opt_.settingsFile.empty() ? opt_.settingsFile : (opt_.hidden ? std::string() : defaultSettingsPath());
    menu_.keepSettingsIn(settingsPath);
    shipDesign_ = settings_.ship;
    if (!opt_.ship.empty()) parseShipDesign(opt_.ship, shipDesign_);      // for this run only: the settings keep theirs
    if (!opt_.outpostStyle.empty()) build::parseOutpostStyle(opt_.outpostStyle.c_str(), outpostStyle_);
    builder_.setDefaultStyle(outpostStyle_);
    if (!settingsPath.empty() && wantedSamples() != samples_) createTargets(fbW_, fbH_);
    bookmarks_.useFile(!opt_.bookmarksFile.empty() ? opt_.bookmarksFile : (opt_.hidden ? std::string() : defaultBookmarksPath()));
    knownPath_ = !opt_.knownFile.empty() ? opt_.knownFile : (opt_.hidden ? std::string() : defaultKnownPath());
    if (!knownPath_.empty()) {
        std::string error;
        readKnownPlaces(knownPath_, known_, error);
    }
    progress_.useFile(!opt_.progressFile.empty() ? opt_.progressFile : (opt_.hidden ? std::string() : defaultProgressPath()));
    followProgress();
    if (!opt_.serverHost.empty()) {
        // --server and --name fill the Multiplayer page; the connection is made once in the world.
        settings_.server = opt_.serverHost + (opt_.serverPort != 7777 ? fmt(":%u", unsigned(opt_.serverPort)) : std::string());
        if (opt_.playerName != "Pilot" || settings_.playerName.empty()) settings_.playerName = opt_.playerName;
    }
    if (asked) startWorld();
    else openMenu(MenuPage::Main);
    if (opt_.menu == "main") openMenu(MenuPage::Main);
    else if (opt_.menu == "audio") openMenu(MenuPage::Audio);
    else if (opt_.menu == "keys") openMenu(MenuPage::Keys);
    else if (opt_.menu == "galaxy") openMenu(MenuPage::NewGalaxy);
    else if (opt_.menu == "multiplayer") openMenu(MenuPage::Multiplayer);
    else if (opt_.menu == "bookmarks") openMenu(MenuPage::Bookmarks);
    else if (opt_.menu == "hud-bookmarks") setBookmarkPanel(true);
    else if (opt_.menu == "tutorial") {
        openMenu(MenuPage::Tutorial);
    } else if (opt_.menu.rfind("guide", 0) == 0) {
        // "guide" opens its first page, "guide:N" its page N.
        const size_t colon = opt_.menu.find(':');
        if (colon != std::string::npos) menu_.setGuidePage(std::atoi(opt_.menu.c_str() + colon + 1) - 1);
        openMenu(MenuPage::Guide);
    } else if (!opt_.menu.empty() && opt_.menu != "title")
        throw std::runtime_error("unknown menu '" + opt_.menu + "' (expected title, main, audio, keys, galaxy, multiplayer, bookmarks, hud-bookmarks, tutorial or guide[:page])");
    // For scripted checks: panels that a key would open, shown from the start.
    showHelp_ = opt_.panels.find("help") != std::string::npos;
    showDetails_ = opt_.panels.find("details") != std::string::npos;
    net_.setDirectoryOpen(opt_.panels.find("directory") != std::string::npos);
    if (opt_.panels.find("discoverers") != std::string::npos) net_.setDirectoryOpen(true, NetSession::DirectoryTab::Discoverers);
    if (opt_.panels.find("naming") != std::string::npos && inWorld_) {
        noteVisits();
        openNaming();
        for (const char c : std::string("New Terra")) naming_.type(uint32_t(c));
    }
    if (opt_.panels.find("dscan") != std::string::npos) scanner_.toggleDScan();
    scanner_.script(opt_.probeScans, opt_.probeStep);
    if (net_.directoryOpen()) bookmarks_.close();    // as with the keys: they share the right of the screen
    if (opt_.panels.find("chat") != std::string::npos) {
        net_.addChatLine("Ada", "Anyone near the gate?", false);
        net_.addChatLine("Tycho", "On my way, two jumps out", true);
    }
    if (opt_.panels.find("console") != std::string::npos && onFoot_ && !siteLit()) dialUi_ = true;      // the console of a dormant gate
    else if (opt_.panels.find("console") != std::string::npos && onFoot_ && !addressBook_.empty()) {
        // The dialling console, three symbols typed.
        dialUi_ = true;
        gate_.presetDialled({addressBook_[0].address.symbol.begin(), addressBook_[0].address.symbol.begin() + 3});
    }
    scriptInstall_ = opt_.panels.find("install") != std::string::npos;
    if (opt_.mouseX >= 0) { cursorX_ = opt_.mouseX; cursorY_ = opt_.mouseY; }
    else if (!opt_.screenshot.empty() || !opt_.record.empty()) { opt_.mouseX = opt_.mouseY = 1e9; cursorX_ = cursorY_ = 1e9; }   // no info bubble
    chaseView_ = !opt_.cockpit;
    camYaw_ = opt_.lookYaw * kPi / 180.0;
    camPitch_ = clampd(opt_.lookPitch * kPi / 180.0, -1.45, 1.45);
    if (opt_.lesson > 0) startLesson(Lesson(std::min(opt_.lesson, kLessonCount) - 1));
}

// While startWorld() works, the window shows a line saying so rather than the last frame, frozen.
void Game::showLoading(const std::string& what) {
    glBindFramebuffer(GL_FRAMEBUFFER, outFbo_);
    glViewport(0, 0, fbW_, fbH_);
    glClearColor(0.004f, 0.008f, 0.02f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    const std::string line = what + "...";
    text_->text((float(fbW_) - float(text_->textWidth(line))) / 2, float(fbH_) / 2, line, {0.45f, 0.92f, 1.0f, 1.0f});
    text_->flush(fbW_, fbH_);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, outFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glfwSwapBuffers(window_);
}

// The galaxy, its renderers and the starting place. Built once, when the player leaves the title
// menu (or at once when the command line asks for a place).
void Game::startWorld() {
    if (inWorld_) return;
    inWorld_ = true;
    frame_ = universe_.home();
    if (opt_.hasGalaxy) {
        auto desc = universe_.galaxyAt({opt_.galaxyX, opt_.galaxyY, opt_.galaxyZ});
        if (!desc) throw std::runtime_error(fmt("universe cell %lld,%lld,%lld holds no galaxy (try --list-galaxies)", opt_.galaxyX, opt_.galaxyY, opt_.galaxyZ));
        frame_ = *desc;
    }
    showLoading("Loading the galaxy");
    std::shared_ptr<const GalaxyData> data;
    if (homeGalaxy_) {
        if (homeGalaxy_->seed == universe_.seed() && homeGalaxy_->cell == frame_.cell) data = homeGalaxy_->future.get();
        else abandoned_.push_back(std::move(homeGalaxy_->future));
        homeGalaxy_.reset();
    }
    galaxy_ = data ? data->galaxy : std::make_shared<const Galaxy>(frame_.params);
    stars_ = std::make_unique<Starfield>(data ? data : buildGalaxyData(galaxy_), *jobs_);
    showLoading("Loading the planets");
    planets_ = std::make_unique<PlanetRenderer>(*jobs_);
    far_ = std::make_unique<FarGalaxies>(universe_, *jobs_);
    nebulaRenderer_ = std::make_unique<NebulaRenderer>();
    blackHole_ = std::make_unique<BlackHoleRenderer>();
    ship_ = std::make_unique<ShipRenderer>(findAssetsDirectory(opt_.assetsDir));
    cockpit_ = std::make_unique<CockpitRenderer>(findAssetsDirectory(opt_.assetsDir));
    effects_ = std::make_unique<EffectsRenderer>();
    ripplesRenderer_ = std::make_unique<RippleRenderer>();
    scanRenderer_ = std::make_unique<ScanRenderer>();
    showLoading("Loading the cities");
    loadModels();
    siteRenderer_ = std::make_unique<SiteRenderer>(findAssetsDirectory(opt_.assetsDir), modelGpu_);
    for (int i = 0; i < kTownPool; ++i) townPool_.push_back(std::make_unique<SiteRenderer>(std::string(), modelGpu_, false, false));
    townCrowd_ = std::make_unique<CrowdRenderer>(findAssetsDirectory(opt_.assetsDir));
    farSettlements_ = std::make_unique<SettlementRenderer>();
    bridgeRenderer_ = std::make_unique<BridgeRenderer>();
    buildRenderer_ = std::make_unique<build::BuildRenderer>(modelGpu_, findAssetsDirectory(opt_.assetsDir), outpostStyle_);
    resourceRenderer_ = std::make_unique<ResourceRenderer>();
    environment_ = std::make_unique<Environment>(findAssetsDirectory(opt_.assetsDir));
    warmUpSite();

    // The world's clock: where asked, and at the pace asked. A picture taken "once everything is
    // loaded" waits an unknown time for it, so the clock stands still for it unless told otherwise:
    // the same command always gives the same light.
    clock_.start(std::max(opt_.clock, 0.0),
                 opt_.timeScale >= 0 ? opt_.timeScale : (!opt_.screenshot.empty() && opt_.screenshotAt <= 0 && opt_.record.empty() ? 0.0 : kGameSecondsPerSecond));
    planets_->setClock(clock_.now());

    gal_ = startPosition();
    rot_ = quatLookAt(dvec3(-1, 0, 0), dvec3(0, 1, 0));
    const bool explicitDest = opt_.hasPosition || !opt_.scene.empty() || opt_.load || opt_.hasGalaxy || opt_.hasJump || opt_.hasJumpGalaxy;
    if (!explicitDest && galaxy_->params().isMilkyWay) {
        if (opt_.lostEarth) startLostEarthMode();
        else startInSolarSystem();
    }
    if (opt_.hasPosition) gal_ = {opt_.posX, opt_.posY, opt_.posZ};
    if (!opt_.scene.empty()) {
        sceneKnowsSites_ = !opt_.fog;
        placeScene(opt_.scene);
        setSceneHour();
    }
    if (opt_.load) loadGame();
    if (opt_.hasJumpGalaxy) {
        auto desc = universe_.galaxyAt({opt_.jumpGalaxyX, opt_.jumpGalaxyY, opt_.jumpGalaxyZ});
        if (!desc) throw std::runtime_error(fmt("universe cell %lld,%lld,%lld holds no galaxy (try --list-galaxies)", opt_.jumpGalaxyX, opt_.jumpGalaxyY, opt_.jumpGalaxyZ));
        Target t;
        t.kind = Target::Kind::Galaxy;
        t.galaxy = *desc;
        t.name = desc->name + " galaxy";
        target_ = t;
        startJump();
    }
    if (opt_.hasJump) startJumpBy(dvec3(opt_.jumpX, opt_.jumpY, opt_.jumpZ) - gal_, fmt("%.0f  %.0f  %.0f", opt_.jumpX, opt_.jumpY, opt_.jumpZ));
    if (!opt_.serverHost.empty() && !opt_.offline) connectToServer(true);
}

// Takes the models and prefabs of the assets, and of the file named on the command line, which the
// constructor started to read. Without any, the game is the one of its built-in shapes.
void Game::loadModels() {
    WX_TRACE("models-load");
    if (modelsLoading_.valid()) models_ = modelsLoading_.get();
    for (const std::string& w : models_.warnings) std::fprintf(stderr, "%s\n", w.c_str());
    if (models_.models.empty()) return;
    std::fprintf(stderr, "models: %zu models, %zu prefabs, fingerprint %016llx\n", models_.models.size(), models_.prefabs.size(),
                 static_cast<unsigned long long>(models_.fingerprint));
    modelGpu_ = std::make_shared<ModelGpu>(models_, opt_.modelTextureSize);
}

// Tells the synthesiser what the ship is doing.
void Game::updateAudio() {
    AudioState a;
    a.master = paused_ ? 0.0f : settings_.master;       // the sound fades out while the window is minimised
    a.effects = settings_.effects;
    a.thrust = float(hyperdrive_.phase() == Drive::Hyper ? 0.35 : thrust_);
    a.charge = hyperdrive_.phase() == Drive::Charging ? float(hyperdrive_.progress()) : 0.0f;
    a.tunnel = hyperdrive_.phase() == Drive::Hyper ? 1.0f : 0.0f;
    if (inSystem_ && nearPlanet_ >= 0 && system_.planets[size_t(nearPlanet_)].atmosphere) {
        // Air: louder with speed, fading out with height; a breeze on the ground.
        const double thickness = std::exp(-std::max(altitudeKm_, 0.0) / 25.0);
        a.wind = float(saturate((0.08 + speedKmS_ / 1.5) * thickness));
    }
    if (inSystem_ && system_.star.cls == StarClass::BlackHole)
        a.danger = float(saturate((blackHole().dangerRs - length(sysKm_) / blackHoleRadiusKm()) / (blackHole().dangerRs - kCaptureRadius)));
    if (sitePlanet_ >= 0 && nearPlanet_ == sitePlanet_) {
        // The hum of the open surface and the grinding of the band, both fading with the distance.
        const double nearness = saturate(1.0 - length(toSiteM(sysKm_)) / 120.0);
        a.gate = float(gate_.open() * nearness);
        a.gateTurn = float(saturate(gate_.bandSpeed() / 0.45) * nearness);
    }
    if (onFoot_ && wader_.footing() != Footing::Dry) {
        a.water = float(std::min(0.25 + 0.75 * wader_.sunkM() / kFloatM, 1.0));
        a.under = float(smoothstep(-0.05, 0.08, wader_.underM()));
    }
    a.music *= settings_.music;
    synth_->setState(a);

    // The folk of another people call softly as they greet the pilot or take fright, from where they
    // stand: on that side, a little later in the far ear, fainter and duller further off; and the walls
    // of their town send the call back, the more of it the further it comes from.
    std::vector<FolkCue> cues;
    if (siteRenderer_) siteRenderer_->takeFolkCues(cues);
    if (townCrowd_) townCrowd_->takeFolkCues(cues);
    for (const FolkCue& c : cues) {
        const Sound call = c.people == People::Oomri ? Sound::FolkOomri : c.people == People::Vessik ? Sound::FolkVessik : Sound::FolkTaluun;
        const bool startled = c.kind == FolkCueKind::Startle;
        HeardAt at = heardAt(c.right, c.up, c.ahead, 4.0, AlienFolk::kCueWithinM);
        at.level *= startled ? 0.7f : 0.5f;
        at.echo = 0.22f + 0.4f * std::min(c.distance / float(AlienFolk::kCueWithinM), 1.0f);
        if (c.people != People::Human) synth_->trigger(call, startled ? 1.35f : 1.0f, at);
    }
    if (landed_ && !wasLanded_ && !rest_.afloat) synth_->trigger(Sound::Land);
    wasLanded_ = landed_;
    if (hole_.danger() && time_ - warningTime_ > 2.0) {
        synth_->trigger(Sound::Warning);
        warningTime_ = time_;
    }
}

void Game::saveScreenshot(const std::string& path) const {
    std::vector<unsigned char> pixels(size_t(fbW_) * size_t(fbH_) * 3);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, outFbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, fbW_, fbH_, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    std::ofstream out(fsPath(path), std::ios::binary);
    if (!out) throw std::runtime_error("cannot write screenshot to '" + path + "'");
    out << "P6\n" << fbW_ << " " << fbH_ << "\n255\n";
    for (int y = fbH_ - 1; y >= 0; --y) out.write(reinterpret_cast<const char*>(&pixels[size_t(y) * size_t(fbW_) * 3]), fbW_ * 3);
}

void Game::saveRecordedSound() const {
    const std::string path = opt_.record + "/sound.wav";
    std::ofstream out(fsPath(path), std::ios::binary);
    if (!out) throw std::runtime_error("cannot write the soundtrack to '" + path + "'");
    const uint32_t dataBytes = uint32_t(recordedSound_.size() * sizeof(int16_t)), rate = uint32_t(synth_->sampleRate());
    auto put32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto put16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    out.write("RIFF", 4); put32(36 + dataBytes); out.write("WAVEfmt ", 8);
    put32(16); put16(1); put16(2); put32(rate); put32(rate * 4); put16(4); put16(16);
    out.write("data", 4); put32(dataBytes);
    out.write(reinterpret_cast<const char*>(recordedSound_.data()), dataBytes);
}

namespace {

// The refresh period of the display the window is shown on: the monitor it fills, else the one that
// holds its centre, else the primary one. 0 when it is not known.
double displayPeriod(GLFWwindow* window) {
    GLFWmonitor* monitor = glfwGetWindowMonitor(window);
    if (!monitor) {
        int x = 0, y = 0, w = 0, h = 0, count = 0;
        glfwGetWindowPos(window, &x, &y);
        glfwGetWindowSize(window, &w, &h);
        const int cx = x + w / 2, cy = y + h / 2;
        GLFWmonitor** monitors = glfwGetMonitors(&count);
        for (int i = 0; i < count && !monitor; ++i) {
            int mx = 0, my = 0;
            glfwGetMonitorPos(monitors[i], &mx, &my);
            const GLFWvidmode* m = glfwGetVideoMode(monitors[i]);
            if (m && cx >= mx && cx < mx + m->width && cy >= my && cy < my + m->height) monitor = monitors[i];
        }
        if (!monitor) monitor = glfwGetPrimaryMonitor();
    }
    const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
    return mode && mode->refreshRate > 0 ? 1.0 / mode->refreshRate : 0.0;
}

}  // namespace

int Game::run() {
    // The display's beat, when vertical sync paces the frames.
    const bool paced = opt_.screenshot.empty() && opt_.record.empty();
    double beat = paced ? displayPeriod(window_) : 0.0;
    FramePacer pacer(beat);
    auto last = std::chrono::steady_clock::now();
    const auto start = last;
    int settled = 0;
    // For a timed screenshot, the frame rate over the second half of the run, once loading is over.
    double rateFrom = -1.0;
    uint64_t rateFrames = 0;
    trace::FrameTrace& frameTrace = trace::FrameTrace::get();
    const bool stepped = !opt_.screenshot.empty() && opt_.screenshotAt <= 0 && opt_.record.empty() && !opt_.precompile;
    // Renders again until what is in view has loaded (at most two seconds).
    auto waitForLoads = [&](bool galaxyToo) {
        for (int wait = 0; wait < 2000; ++wait) {
            if (stars_->idle() && planets_->idle() && far_->idle() && jobs_->pending() == 0 && modelsReady() && settlementsIdle() && !(galaxyToo && loading_)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (inWorld_) updateSettlements();
            stars_->update(gal_);
            far_->update(frame_, gal_);
            render();
        }
    };
    {
        std::string log = opt_.frameLog;
        if (log.empty()) log = environment("WORMHOLE_FRAME_LOG");
        if (!log.empty() && !frameTrace.open(log)) std::fprintf(stderr, "cannot write the frame log to '%s'\n", log.c_str());
    }
    while (!glfwWindowShouldClose(window_)) {
        frameTrace.beginFrame();
        {
            WX_TRACE("events");
            glfwPollEvents();
        }
        swallowNextChar_ = false;
        const int w = newFbW_, h = newFbH_;
        if (iconified_ || w <= 0 || h <= 0) {
            // Minimised (on some systems the picture is then 0 by 0): nothing is drawn and the world
            // stands still, silent, while the loop sleeps until the window comes back; a connection to
            // a server is kept alive.
            const auto now = std::chrono::steady_clock::now();
            if (!paused_) {
                paused_ = true;
                if (inWorld_) updateAudio();
            }
            if (net_.active()) net_.update(std::min(std::chrono::duration<double>(now - last).count(), 0.1), netSituation());
            last = now;
            glfwWaitEventsTimeout(0.1);
            continue;
        }
        if (paused_) {
            // Back: the time spent minimised is not the world's.
            paused_ = false;
            last = std::chrono::steady_clock::now();
            pacer.restart();
            frameTrace.skip();
        }
        if (windowMoved_ && paced) {
            // Moved onto another display, the beat may be another.
            windowMoved_ = false;
            if (const double now = displayPeriod(window_); now != beat) pacer = FramePacer(beat = now);
        }
        if (w != fbW_ || h != fbH_) {
            fbW_ = w;
            fbH_ = h;
            createTargets(w, h);
        }
        auto now = std::chrono::steady_clock::now();
        double dt = std::min(pacer.step(std::chrono::duration<double>(now - last).count()), 0.1);
        last = now;
        if (!opt_.record.empty()) dt = 1.0 / kRecordFps;   // a recording advances by its own clock
        // So does a screenshot taken once everything is loaded: each frame waits for what it asked to
        // load (below) and the world moves on a sixtieth of a second, so the same command always takes
        // its picture at the same moment of the same world, whatever the speed of the machine.
        if (stepped) dt = 1.0 / 60.0;
        uiClock_ += dt;
        ui_->begin(fbW_, fbH_, uiClock_);                   // the scale of the interface, for drawing and for clicks

        if (!inWorld_) {
            // The title menu: nothing of the galaxy exists yet.
            menuPointer();
            glBindFramebuffer(GL_FRAMEBUFFER, outFbo_);   // the single-sampled picture that is shown and saved
            glViewport(0, 0, fbW_, fbH_);
            glClearColor(0.004f, 0.008f, 0.02f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            drawMenu();
            glBindFramebuffer(GL_READ_FRAMEBUFFER, outFbo_);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            glBlitFramebuffer(0, 0, fbW_, fbH_, 0, 0, fbW_, fbH_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glfwSwapBuffers(window_);
            ++frameCount_;
            if (!opt_.screenshot.empty()) {
                const double elapsed = std::chrono::duration<double>(now - start).count();
                if (elapsed >= std::max(opt_.screenshotAt, 0.5)) {
                    saveScreenshot(opt_.screenshot);
                    std::printf("screenshot written to %s after %.1f s (title menu)\n", opt_.screenshot.c_str(), elapsed);
                    return 0;
                }
            }
            continue;
        }

        if (menu_.isOpen()) {
            menuPointer();      // the game stands still behind the menu
        } else {
            WX_TRACE("update");
            handleInput(dt);
            const double before = time_;
            updateShip(dt);
            if (!opt_.presses.empty()) pressScripted(before);
            noteVisits();
            saveProgress(false);
            // For scripted checks: the cores of the hold are set in the gate, as if the pilot pressed Enter at its
            // console; on a server, once it has answered.
            if (scriptInstall_ && onFoot_ && !siteLit() && hold().cores > 0 && (opt_.serverHost.empty() || net_.online())) installCore();
            gathering_.update(dt, gatherSituation());
            scanner_.update(dt, scanSituation());
            naming_.update(dt);
            updateTraining(dt);
            updateWild();
            updateSettlements();
            if (opt_.tracePlace) tracePlace();
        }
        if (net_.active()) net_.update(dt, netSituation());
        {
            WX_TRACE("stars");
            stars_->update(gal_);
        }
        {
            WX_TRACE("galaxies");
            far_->update(frame_, gal_);
        }
        {
            WX_TRACE("hover");
            updateHover();
        }
        {
            WX_TRACE("audio");
            updateAudio();
        }
        if (!menu_.isOpen() && backdropFbo_) releaseBackdrop();
        if (backdropKept_ && (backdropInputs_ != inputEvents_ || backdropCursorX_ != cursorX_ || backdropCursorY_ != cursorY_)) {
            backdropKept_ = false;      // the menu was used: the world is drawn again until it settles
            settledFrames_ = 0;
        }
        if (backdropKept_ && canKeepBackdrop()) drawMenuOverBackdrop();
        else if (holdForGround()) {
            // The ground under the eye is still a coarse chunk standing over it: the chunks keep
            // coming in, the last picture stays on the screen for the moment.
            WX_TRACE("hold-ground");
            planets_->pump();
        } else {
            WX_TRACE("render");
            render();
        }
        {
            WX_TRACE("swap");
            glfwSwapBuffers(window_);
            if (frameTrace.on()) glFinish();     // what the frame asked of the GPU counts in the frame
        }
        frameTrace.endFrame(frameCount_);
        ++frameCount_;
        if (opt_.precompile) {
            // What this start made is in the cache now; the built materials are waited for, in case
            // nothing in view needed them yet.
            builtTextures();
            const std::string dir = cacheDirectory();
            std::printf("%s\n", dir.empty() ? "the cache is off (WORMHOLE_CACHE=off): nothing was kept" : ("textures and shaders kept in " + dir).c_str());
            return 0;
        }

        if (!opt_.record.empty()) {
            // Let everything in view finish loading before the frame is saved, so the film shows the
            // game as it looks on a machine that keeps up.
            waitForLoads(false);
            saveScreenshot(fmt("%s/frame_%05llu.ppm", opt_.record.c_str(), static_cast<unsigned long long>(frameCount_)));
            // The sound of this frame, so the film has its soundtrack.
            const int frames = int(synth_->sampleRate() / kRecordFps);
            std::vector<float> mix(size_t(frames) * 2);
            synth_->render(mix.data(), frames);
            for (float sample : mix) recordedSound_.push_back(int16_t(sample * 32000.0f));
            frameTrace.skip();
            const bool tourOver = tour_ == Tour::Done && tourTime_ > 3.0;
            if (tourOver || double(frameCount_) / kRecordFps >= opt_.recordSeconds) {
                saveRecordedSound();
                std::printf("%llu frames and sound.wav written to %s\n", static_cast<unsigned long long>(frameCount_), opt_.record.c_str());
                return 0;
            }
        }

        if (!opt_.screenshot.empty()) {
            // Wait until nothing is loading any more, then a few frames for the picture to settle.
            if (stepped && !menu_.isOpen()) {
                waitForLoads(true);
                frameTrace.skip();
            }
            const bool idle = stars_->idle() && planets_->idle() && far_->idle() && !loading_ && jobs_->pending() == 0 && modelsReady() && settlementsIdle();
            settled = idle ? settled + 1 : 0;
            double elapsed = std::chrono::duration<double>(now - start).count();
            const bool due = opt_.screenshotAt > 0 ? elapsed >= opt_.screenshotAt : (settled > 12 && hyperdrive_.phase() == Drive::Normal && (!hole_.falling() || hole_.fallTime() >= kFallShotSeconds));
            if (rateFrom < 0.0 && opt_.screenshotAt > 0 && elapsed >= 0.5 * opt_.screenshotAt) {
                rateFrom = elapsed;
                rateFrames = frameCount_;
            }
            if (due || elapsed > std::max(opt_.screenshotAt, 60.0)) {
                saveScreenshot(opt_.screenshot);
                const double rate = rateFrom >= 0.0 && elapsed > rateFrom ? double(frameCount_ - rateFrames) / (elapsed - rateFrom) : 0.0;
                std::printf("screenshot written to %s after %.1f s (%llu frames, %.1f fps over the second half)\n", opt_.screenshot.c_str(), elapsed,
                            static_cast<unsigned long long>(frameCount_), rate);
                return 0;
            }
        }
    }
    return 0;
}

int runGame(const Options& options) {
    Game game(options);
    return game.run();
}

}  // namespace wx
