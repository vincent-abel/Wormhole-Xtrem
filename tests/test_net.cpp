// Tests for protocol serialization, snapshot interpolation, SQLite WorldStore anti-grief rules,
// and live loopback client-server synchronization.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include <sqlite3.h>

#include "core/paths.h"
#include "galaxy/galaxy.h"
#include "galaxy/real_stars.h"
#include "galaxy/spin.h"
#include "galaxy/system.h"
#include "galaxy/universe.h"
#include "net/client.h"
#include "net/interpolator.h"
#include "net/protocol.h"
#include "planet/site.h"
#include "planet/terrain.h"
#include "server/server.h"
#include "server/world_store.h"
#include "world/gameplay.h"
#include "world/resources.h"
#include "test_dirs.h"

using namespace wx;
using namespace wx::net;
using namespace wx::server;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

PlanetKey samplePlanet(int idx = 1) { return PlanetKey{{0, 0, 0}, {{1, 398, 0, 0}, 0}, idx}; }

// A world near Sol whose gate began dormant, with the resources of its system.
struct DormantWorld {
    PlanetKey gate;
    std::vector<ResourceNode> nodes;
    PlanetKey worldOf(const ResourceNode& n) const { return {gate.galaxy, gate.star, n.planet}; }
    const ResourceNode* firstCore() const {
        for (const ResourceNode& n : nodes)
            if (n.core()) return &n;
        return nullptr;
    }
};

DormantWorld dormantWorld() {
    const Galaxy galaxy(Universe(kOfficialSeed).home().params);
    for (int x = 1; x < 40; ++x) {
        GateWorld w;
        if (!gateWorldOfCell(galaxy, CellKey{1, kEarthPlanetKey.star.cell.x + x, 0, 2}, w)) continue;
        DormantWorld out{{{0, 0, 0}, w.star, w.planet}, {}};
        if (gateLitAtStart(kOfficialSeed, out.gate, kEarthPlanetKey)) continue;
        out.nodes = systemResources(generateSystem(galaxy, w.star, w.starData), {}, kEarthPlanetKey, false);
        if (out.firstCore()) return out;
    }
    CHECK(!"no dormant gate near Sol");
    return {};
}

dvec3 orthogonalUnit(const dvec3& dir) {
    const dvec3 ref = std::abs(dir.y) < 0.9 ? dvec3{0, 1, 0} : dvec3{0, 0, 1};
    return normalize(cross(ref, dir));
}

void testProtocolRoundTrip() {
    {
        HelloMsg in{kProtoVersion, "Astra", 3}, out;
        auto bytes = encodeHello(in);
        CHECK(decodeHello(bytes.data(), bytes.size(), out));
        CHECK(out.version == in.version && out.playerName == in.playerName && out.avatarVariant == in.avatarVariant);
        bytes.push_back(0x00);
        CHECK(!decodeHello(bytes.data(), bytes.size(), out));  // trailing garbage rejected
    }
    {
        WelcomeMsg in{42, kOfficialSeed, samplePlanet(2), 987654321ULL, 3155760000.25}, out;
        auto bytes = encodeWelcome(in);
        CHECK(decodeWelcome(bytes.data(), bytes.size(), out));
        CHECK(out.playerId == 42 && out.seed == kOfficialSeed && out.hubPlanet == in.hubPlanet && out.serverTimeMs == 987654321ULL);
        CHECK(out.worldClock == 3155760000.25);      // the world's clock, which turns the planets, to the last bit
        bytes.pop_back();
        CHECK(!decodeWelcome(bytes.data(), bytes.size(), out));  // a welcome of the protocol before the clock is refused
    }
    {
        RemotePlayerState in;
        in.id = 77;
        std::snprintf(in.name, sizeof(in.name), "Nomad");
        in.zone = {{1, -2, 3}, true, {{1, 400, 0, -2}, 1}, 2};
        in.onFoot = true;
        in.posKm = {1234.5, -67.25, 89.125};
        in.rot = Quat::axisAngle(normalize(dvec3(0.2, 0.9, -0.3)), 1.1);
        in.velKmS = {0.005, -0.001, 0.002};
        in.thrust = 0.45f;
        in.gear = 1.0f;
        in.walked = 42.5f;
        in.avatarVariant = 2;
        in.shipHere = true;
        in.shipKm = {1234.4, -67.5, 89.0};
        in.shipRot = Quat::axisAngle(normalize(dvec3(0.1, 0.3, 0.9)), 0.4);
        in.shipDesign = 2;
        // His ship stands on a slope: one leg stretched, one sunk into itself, two as at rest.
        in.legM[0] = 0.83f;
        in.legM[1] = -0.2f;
        in.legM[2] = 0.0f;
        in.legM[3] = 0.4125f;
        in.serverTimeMs = 123456;

        RemotePlayerState out;
        auto bytes = encodePlayerState(in);
        CHECK(decodePlayerState(bytes.data(), bytes.size(), out));
        // The design of his ship comes through, every one of them, and is one byte of the message.
        CHECK(out.shipDesign == 2 && out.serverTimeMs == in.serverTimeMs);
        for (uint8_t design = 0; design < 3; ++design) {
            RemotePlayerState d = in, back;
            d.shipDesign = design;
            const auto b = encodePlayerState(d);
            CHECK(b.size() == bytes.size() && decodePlayerState(b.data(), b.size(), back) && back.shipDesign == design);
        }
        // A message of the protocol before the design (one byte short) is refused rather than misread.
        CHECK(!decodePlayerState(bytes.data(), bytes.size() - 1, out));
        CHECK(kProtoVersion >= 5);
        // The legs come through to the half centimetre, one byte each: a message of the version before
        // them, four bytes short, is refused.
        for (int i = 0; i < kNetShipFeet; ++i) CHECK(std::fabs(out.legM[i] - in.legM[i]) <= 0.0026f);
        CHECK(out.legM[2] == 0.0f);      // a leg at rest is told exactly
        CHECK(kProtoVersion >= 6);
        {
            RemotePlayerState back;
            std::vector<uint8_t> v5(bytes.begin(), bytes.end() - 12);     // the same without the legs
            v5.insert(v5.end(), bytes.end() - 8, bytes.end());
            CHECK(!decodePlayerState(v5.data(), v5.size(), back));
            // Out of reach of the byte, or not a number: kept to what it can say, never misread.
            RemotePlayerState wild = in;
            wild.legM[0] = 9.0f;
            wild.legM[1] = -3.0f;
            wild.legM[2] = std::numeric_limits<float>::quiet_NaN();
            const auto w = encodePlayerState(wild);
            CHECK(w.size() == bytes.size() && decodePlayerState(w.data(), w.size(), back));
            CHECK(back.legM[0] > 1.0f && back.legM[0] < 1.1f && std::fabs(back.legM[1] + 0.25f) < 1e-6f && std::isfinite(back.legM[2]));
        }
        CHECK(out.id == in.id && std::string(out.name) == "Nomad" && out.zone == in.zone && out.onFoot == in.onFoot);
        CHECK(length(out.posKm - in.posKm) == 0.0 && out.rot.w == in.rot.w && out.walked == in.walked);
        CHECK(out.shipHere && length(out.shipKm - in.shipKm) == 0.0 && out.shipRot.w == in.shipRot.w);

        // NaN rejection.
        RemotePlayerState nanState = in;
        nanState.posKm.x = std::numeric_limits<double>::quiet_NaN();
        auto badBytes = encodePlayerState(nanState);
        CHECK(!decodePlayerState(badBytes.data(), badBytes.size(), out));
    }
    {
        PlayerLeftMsg in{99}, out;
        auto bytes = encodePlayerLeft(in);
        CHECK(decodePlayerLeft(bytes.data(), bytes.size(), out) && out.playerId == 99);
    }
    {
        GateEventMsg in{samplePlanet(0), samplePlanet(1), GateEventKind::Lock, 4}, out;
        auto bytes = encodeGateEvent(in);
        CHECK(decodeGateEvent(bytes.data(), bytes.size(), out) && out.from == in.from && out.to == in.to &&
              out.kind == GateEventKind::Lock && out.locks == 4);
        bytes[bytes.size() - 1] = 9;   // more locks than a gate has
        CHECK(!decodeGateEvent(bytes.data(), bytes.size(), out));
    }
    {
        ChatSendMsg in{false, {{0, 0, 0}, true, {{1, 1, 2, 3}, 0}, 1}, "Hello system"}, out;
        auto bytes = encodeChatSend(in);
        CHECK(decodeChatSend(bytes.data(), bytes.size(), out) && !out.global && out.zone == in.zone && out.text == in.text);

        ChatMessage cm{5, "Bob", true, in.zone, "Hello galaxy", 55555}, cmOut;
        auto cmBytes = encodeChatRecv(cm);
        CHECK(decodeChatRecv(cmBytes.data(), cmBytes.size(), cmOut) && cmOut.senderId == 5 && cmOut.senderName == "Bob" &&
              cmOut.global && cmOut.text == "Hello galaxy" && cmOut.timestampMs == 55555);
    }
    {
        SubscribePlanetMsg in{samplePlanet(0)}, out;
        auto bytes = encodeSubscribePlanet(in);
        CHECK(decodeSubscribePlanet(bytes.data(), bytes.size(), out) && out.planet == in.planet);
    }
    {
        PlanetSnapshotMsg in, out;
        in.planet = samplePlanet(1);
        in.hasDiscovery = true;
        in.discovery = {in.planet, "New Eden", "Alice", 1000};
        in.parcels.push_back({10, in.planet, 1, "Alice", "Port Alpha", normalize(dvec3(0.3, 0.4, 0.5)), 1.25, 128.0f, kParcelPublicVisit, 1001, 2});
        in.structures.push_back({100, 10, 8, 12.0f, 0.5f, -8.0f, 1.57f, 1.0f, 4, 0xFFAA8844u, 1});
        auto bytes = encodePlanetSnapshot(in);
        CHECK(decodePlanetSnapshot(bytes.data(), bytes.size(), out));
        CHECK(out.hasDiscovery && out.discovery.customName == "New Eden");
        CHECK(out.parcels.size() == 1 && out.parcels[0].title == "Port Alpha" && out.parcels[0].id == 10 && out.parcels[0].style == 2);
        CHECK(out.structures.size() == 1 && out.structures[0].prefabId == 8 && out.structures[0].colorRgba == 0xFFAA8844u);
    }
    {
        PublishScanMsg in{9, samplePlanet(2)}, out;
        auto bytes = encodePublishScan(in);
        CHECK(decodePublishScan(bytes.data(), bytes.size(), out) && out.requestId == 9 && out.planet == in.planet);
        CHECK(!decodePublishScan(bytes.data(), bytes.size() - 1, out));
    }
    {
        ClaimPlanetMsg in{7, samplePlanet(0), "Aethel"}, out;
        auto bytes = encodeClaimPlanet(in);
        CHECK(decodeClaimPlanet(bytes.data(), bytes.size(), out) && out.requestId == 7 && out.customName == "Aethel");

        CHECK(kProtoVersion >= 7);
        ClaimParcelMsg cp{8, samplePlanet(1), "Outpost", {0, 1, 0}, 2.5, 96.0f, kParcelCommunityBuild, 1}, cpOut;
        auto cpBytes = encodeClaimParcel(cp);
        CHECK(decodeClaimParcel(cpBytes.data(), cpBytes.size(), cpOut) && cpOut.requestId == 8 && cpOut.radiusM == 96.0f &&
              cpOut.flags == kParcelCommunityBuild && cpOut.style == 1);
        ClaimParcelMsg cpBad = cp;
        cpBad.style = 99;
        auto cpBadBytes = encodeClaimParcel(cpBad);
        CHECK(!decodeClaimParcel(cpBadBytes.data(), cpBadBytes.size(), cpOut));

        SetParcelStyleMsg sp{11, samplePlanet(1), 42, 2}, spOut;
        auto spBytes = encodeSetParcelStyle(sp);
        CHECK(decodeSetParcelStyle(spBytes.data(), spBytes.size(), spOut) && spOut.requestId == 11 &&
              spOut.planet == sp.planet && spOut.parcelId == 42 && spOut.style == 2);
        SetParcelStyleMsg spBad = sp;
        spBad.style = 5;
        auto spBadBytes = encodeSetParcelStyle(spBad);
        CHECK(!decodeSetParcelStyle(spBadBytes.data(), spBadBytes.size(), spOut));

        PlaceStructureMsg ps{9, samplePlanet(1), {0, 10, 6, 1.0f, 2.0f, 3.0f, 0.5f, 1.0f, 0, 0xFFFFFFFFu, 0}}, psOut;
        auto psBytes = encodePlaceStructure(ps);
        CHECK(decodePlaceStructure(psBytes.data(), psBytes.size(), psOut) && psOut.structure.prefabId == 6);

        RemoveStructureMsg rs{10, samplePlanet(1), 555}, rsOut;
        auto rsBytes = encodeRemoveStructure(rs);
        CHECK(decodeRemoveStructure(rsBytes.data(), rsBytes.size(), rsOut) && rsOut.structureId == 555);
    }
    {
        for (DeltaKind kind : {DeltaKind::DiscoveryAdded, DeltaKind::ParcelAdded, DeltaKind::StructureAdded, DeltaKind::StructureRemoved,
                               DeltaKind::ParcelStyleUpdated}) {
            DeltaBroadcastMsg in, out;
            in.planet = samplePlanet(1);
            in.kind = kind;
            in.discovery = {in.planet, "Vega", "Kai", 200};
            in.parcel = {2, in.planet, 3, "Kai", "Haven", {0, 0, 1}, 0.5, 64.0f, kParcelPublicVisit, 201, 1};
            in.structure = {44, 2, 3, 1.0f, 0.0f, 2.0f, 0.0f, 1.0f, 1, 0x11223344u, 3};
            in.removedStructureId = 44;
            in.styledParcelId = 2;
            in.parcelStyle = 2;
            auto bytes = encodeDeltaBroadcast(in);
            CHECK(decodeDeltaBroadcast(bytes.data(), bytes.size(), out) && out.kind == kind && out.planet == in.planet);
            if (kind == DeltaKind::ParcelAdded) CHECK(out.parcel.style == 1);
            if (kind == DeltaKind::ParcelStyleUpdated) CHECK(out.styledParcelId == 2 && out.parcelStyle == 2);
        }
    }
    {
        ActionResultMsg in{12, ActionError::ProtectedZone, 0, "too close to gate"}, out;
        auto bytes = encodeActionResult(in);
        CHECK(decodeActionResult(bytes.data(), bytes.size(), out) && out.error == ActionError::ProtectedZone && out.message == "too close to gate");

        DirectoryRequestMsg dr{25}, drOut;
        auto drBytes = encodeDirectoryRequest(dr);
        CHECK(decodeDirectoryRequest(drBytes.data(), drBytes.size(), drOut) && drOut.maxEntries == 25);

        DirectoryResponseMsg resp, respOut;
        resp.entries.push_back({"HUB", samplePlanet(0), "Ground Zero", "Universe", 12, 340, "New Terra", "Ada"});
        auto respBytes = encodeDirectoryResponse(resp);
        CHECK(decodeDirectoryResponse(respBytes.data(), respBytes.size(), respOut) && respOut.entries.size() == 1 &&
              respOut.entries[0].code == "HUB" && respOut.entries[0].onlineCount == 12 && respOut.entries[0].worldName == "New Terra" &&
              respOut.entries[0].discoveredBy == "Ada");
    }
    {
        WorldUpdateMsg in, out;
        in.gates.push_back({samplePlanet(1), 2, "", 0});
        in.gates.push_back({samplePlanet(2), 3, "Ada", 1765000000});
        in.taken.push_back({samplePlanet(0), 103, 1765000001});
        auto bytes = encodeWorldUpdate(in);
        CHECK(decodeWorldUpdate(bytes.data(), bytes.size(), out) && out.gates.size() == 2 && out.taken.size() == 1);
        CHECK(!out.gates[0].lit() && out.gates[0].cores == 2 && out.gates[0].gate == samplePlanet(1));
        CHECK(out.gates[1].lit() && out.gates[1].litBy == "Ada" && out.gates[1].litAt == 1765000000);
        CHECK(out.taken[0] == in.taken[0] && out.taken[0].at == 1765000001);
        for (size_t n = 0; n < bytes.size(); ++n) CHECK(!decodeWorldUpdate(bytes.data(), n, out));   // cut anywhere
        auto bad = bytes;
        bad[4 + 48] = 9;                        // more cores than a gate takes
        CHECK(!decodeWorldUpdate(bad.data(), bad.size(), out));
        bad = bytes;
        bad[0] = bad[1] = 0xFF;                 // more gates than a message holds
        CHECK(!decodeWorldUpdate(bad.data(), bad.size(), out));
        bytes.push_back(0);
        CHECK(!decodeWorldUpdate(bytes.data(), bytes.size(), out));
        // The fullest message stays well under what a frame takes.
        WorldUpdateMsg full;
        full.gates.assign(kWorldUpdateRecords + 5, {samplePlanet(1), 3, std::string(kMaxPlayerNameLen, 'x'), 1});
        full.taken.assign(kWorldUpdateRecords + 5, {samplePlanet(1), 1, 1});
        bytes = encodeWorldUpdate(full);
        CHECK(bytes.size() < kMaxFrameBytes / 4 && decodeWorldUpdate(bytes.data(), bytes.size(), out) && out.gates.size() == kWorldUpdateRecords);
    }
    {
        InstallCoreMsg in{31, samplePlanet(2)}, out;
        auto bytes = encodeInstallCore(in);
        CHECK(decodeInstallCore(bytes.data(), bytes.size(), out) && out.requestId == 31 && out.gate == in.gate);
        CHECK(!decodeInstallCore(bytes.data(), bytes.size() - 1, out));

        TakeResourceMsg tr{32, samplePlanet(1), 204}, trOut;
        auto trBytes = encodeTakeResource(tr);
        CHECK(decodeTakeResource(trBytes.data(), trBytes.size(), trOut) && trOut.requestId == 32 && trOut.planet == tr.planet && trOut.resource == 204);
        CHECK(!decodeTakeResource(trBytes.data(), trBytes.size() - 1, trOut));

        LeaderboardRequestMsg lr{7}, lrOut;
        auto lrBytes = encodeLeaderboardRequest(lr);
        CHECK(decodeLeaderboardRequest(lrBytes.data(), lrBytes.size(), lrOut) && lrOut.maxEntries == 7);
        CHECK(!decodeLeaderboardRequest(lrBytes.data(), 3, lrOut));

        LeaderboardResponseMsg lb, lbOut;
        lb.rows = {{"Ada", 4, 2}, {"Bo", 1, 0}};
        auto lbBytes = encodeLeaderboardResponse(lb);
        CHECK(decodeLeaderboardResponse(lbBytes.data(), lbBytes.size(), lbOut) && lbOut.rows.size() == 2);
        CHECK(lbOut.rows[0].name == "Ada" && lbOut.rows[0].worlds == 4 && lbOut.rows[0].gates == 2 && lbOut.rows[1].name == "Bo");
        for (size_t n = 0; n < lbBytes.size(); ++n) CHECK(!decodeLeaderboardResponse(lbBytes.data(), n, lbOut));
        lbBytes[3] = 0xFF;
        CHECK(!decodeLeaderboardResponse(lbBytes.data(), lbBytes.size(), lbOut));
    }
    {
        // Framing: split reads, multi-frame stream, invalid magic, oversized payload.
        auto f1 = encodeFrame(MsgType::PlayerLeft, encodePlayerLeft({11}));
        auto f2 = encodeFrame(MsgType::PlayerLeft, encodePlayerLeft({22}));
        std::vector<uint8_t> stream = f1;
        stream.insert(stream.end(), f2.begin(), f2.end());

        MsgType t = MsgType::Hello;
        std::vector<uint8_t> p;
        size_t consumed = 0;
        CHECK(tryDecodeFrame(stream.data(), 4, t, p, consumed) == FrameStatus::NeedMoreData);
        CHECK(tryDecodeFrame(stream.data(), f1.size() - 1, t, p, consumed) == FrameStatus::NeedMoreData);
        CHECK(tryDecodeFrame(stream.data(), stream.size(), t, p, consumed) == FrameStatus::Ok);
        CHECK(t == MsgType::PlayerLeft && consumed == f1.size());
        PlayerLeftMsg m1, m2;
        CHECK(decodePlayerLeft(p.data(), p.size(), m1) && m1.playerId == 11);
        CHECK(tryDecodeFrame(stream.data() + consumed, stream.size() - consumed, t, p, consumed) == FrameStatus::Ok);
        CHECK(decodePlayerLeft(p.data(), p.size(), m2) && m2.playerId == 22);

        std::vector<uint8_t> badMagic = f1;
        badMagic[0] = 0x00;
        CHECK(tryDecodeFrame(badMagic.data(), badMagic.size(), t, p, consumed) == FrameStatus::Invalid);

        std::vector<uint8_t> huge = encodeFrame(MsgType::PlayerLeft, {});
        const uint32_t over = kMaxFrameBytes + 1;
        huge[4] = uint8_t(over & 0xFF);
        huge[5] = uint8_t((over >> 8) & 0xFF);
        huge[6] = uint8_t((over >> 16) & 0xFF);
        huge[7] = uint8_t((over >> 24) & 0xFF);
        CHECK(tryDecodeFrame(huge.data(), huge.size(), t, p, consumed) == FrameStatus::Invalid);
    }
}

void testInterpolator() {
    InterpConfig cfg;
    cfg.interpDelaySec = 0.100;
    cfg.maxExtrapSec = 0.150;
    cfg.staleTimeoutSec = 2.0;
    PlayerInterpolator interp(cfg);

    RemotePlayerState s1;
    s1.id = 5;
    s1.zone = {{0, 0, 0}, true, {{1, 398, 0, 0}, 0}, 1};
    s1.posKm = {0.0, 0.0, 0.0};
    s1.velKmS = {2.0, 0.0, 0.0};
    s1.rot = Quat::axisAngle({0, 1, 0}, 0.0);
    s1.thrust = 0.0f;
    s1.legM[1] = 0.2f;
    s1.serverTimeMs = 900000;  // huge clock skew vs localNowSec=10.0

    RemotePlayerState s2 = s1;
    s2.posKm = {10.0, 0.0, 0.0};
    Quat q90 = Quat::axisAngle({0, 1, 0}, kPi * 0.5);
    s2.rot = {-q90.w, -q90.x, -q90.y, -q90.z};  // negated hemisphere: must still take shortest path
    s2.thrust = 1.0f;
    s2.legM[1] = 0.6f;
    s2.serverTimeMs = 900100;

    interp.pushSnapshot(s1, 10.0);
    interp.pushSnapshot(s2, 10.1);

    // At localNow=10.15 -> target=10.05 (exact midpoint between 10.0 and 10.1).
    auto mid = interp.sampleAll(10.15);
    CHECK(mid.size() == 1);
    CHECK(std::fabs(mid[0].posKm.x - 5.0) < 1e-6);
    CHECK(std::fabs(mid[0].thrust - 0.5f) < 1e-4);
    CHECK(std::fabs(mid[0].legM[1] - 0.4f) < 1e-4 && mid[0].legM[0] == 0.0f);   // a leg stretches smoothly too
    const dvec3 fwd = mid[0].rot.rotate({0, 0, -1});
    const dvec3 expectedFwd = Quat::axisAngle({0, 1, 0}, kPi * 0.25).rotate({0, 0, -1});
    CHECK(length(fwd - expectedFwd) < 1e-6);

    // Bounded extrapolation clamped at maxExtrapSec (0.15 s from 10.1 -> target=10.25..10.50).
    auto ext = interp.sampleAll(10.60);
    CHECK(ext.size() == 1 && std::fabs(ext[0].posKm.x - (10.0 + 2.0 * 0.150)) < 1e-6);

    // Zone switch resets buffer immediately (no cross-system lerping).
    RemotePlayerState s3 = s2;
    s3.zone.star = {{1, 405, 0, 1}, 0};
    s3.posKm = {5000.0, 0.0, 0.0};
    s3.serverTimeMs = 900200;
    interp.pushSnapshot(s3, 10.2);
    auto switched = interp.sampleAll(10.25);
    CHECK(switched.size() == 1 && std::fabs(switched[0].posKm.x - 5000.0) < 1e-6);

    // Stale pruning.
    interp.pruneStale(12.5);
    CHECK(interp.playerCount() == 0);
}

// The server's database in a directory named with accents (--db takes a UTF-8 path, which SQLite
// opens as such on every system).
void testWorldStoreFile() {
    const std::filesystem::path dir = testDirectory("wormhole-xtrem-test-server-José-ж");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string db = utf8Path(dir / fsPath("monde-é.db"));
    {
        WorldStore store;
        std::string err;
        CHECK(store.open(db, kOfficialSeed, err));
    }
    CHECK(std::filesystem::is_regular_file(fsPath(db)));
    {
        WorldStore again;
        std::string err;
        CHECK(again.open(db, kOfficialSeed, err));
    }
    std::filesystem::remove_all(dir);
}

// The gates lit, the resources taken and the names: what is refused, what is found again when the
// database is opened again, and a database from before these tables.
void testWorldStoreLedger() {
    const std::filesystem::path dir = testDirectory("wormhole-xtrem-test-server-ledger");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string db = utf8Path(dir / "world.db");
    const DormantWorld dormant = dormantWorld();
    const ResourceNode* core = dormant.firstCore();
    if (!core) return;
    const PlanetKey coreWorld = dormant.worldOf(*core);
    constexpr uint64_t kNow = 1765000000;
    std::string err, msg;
    GateRecord gate;
    TakenRecord taken;
    DiscoveryRecord named;
    {
        // A database of the version before: it has a name in it, and neither of the new tables.
        WorldStore store;
        CHECK(store.open(db, kOfficialSeed, err));
        CHECK(store.claimPlanet(dormant.gate, "Old Harbour", "Bo", 5, named, msg) == ActionError::Ok);
        store.close();
        sqlite3* raw = nullptr;
        CHECK(sqlite3_open(db.c_str(), &raw) == SQLITE_OK);
        CHECK(sqlite3_exec(raw, "DROP TABLE gates; DROP TABLE taken;", nullptr, nullptr, nullptr) == SQLITE_OK);
        sqlite3_close(raw);
    }
    {
        WorldStore store;
        CHECK(store.open(db, kOfficialSeed, err));
        std::optional<DiscoveryRecord> old;
        CHECK(store.findDiscovery(dormant.gate, old, err) && old && old->customName == "Old Harbour" && old->discovererName == "Bo");
        CHECK(store.ledger().gates().empty() && !store.ledger().lit(dormant.gate));

        // Names: cleaned, and refused when nothing is left of them, or for the planets of Sol.
        PlanetKey other = dormant.gate;
        other.planet = dormant.gate.planet == 0 ? 1 : 0;
        CHECK(store.claimPlanet(other, " ?!| ", "Ada", 6, named, msg) == ActionError::InvalidArgument);
        CHECK(store.claimPlanet(kEarthPlanetKey, "Terra", "Ada", 6, named, msg) == ActionError::ProtectedZone);
        CHECK(store.claimPlanet(dormant.gate, "Mine", "Ada", 6, named, msg) == ActionError::AlreadyExists && named.customName == "Old Harbour");

        // Cores: only where there is a gate, and one that is not lit.
        CHECK(store.installCore(other, "Ada", kNow, gate, msg) == ActionError::NotFound);
        CHECK(store.installCore(store.hub(), "Ada", kNow, gate, msg) == ActionError::AlreadyExists);
        CHECK(store.installCore(dormant.gate, "Ada", kNow, gate, msg) == ActionError::Ok && gate.cores == 1 && !gate.lit());

        // Resources: only those that lie on that world, once a day.
        CHECK(store.takeResource(coreWorld, 9999, "Ada", kNow, taken, msg) == ActionError::NotFound);
        PlanetKey nowhere = coreWorld;
        nowhere.planet = 77;
        CHECK(store.takeResource(nowhere, core->id, "Ada", kNow, taken, msg) == ActionError::NotFound);
        CHECK(store.takeResource(store.hub(), 0, "Ada", kNow, taken, msg) == ActionError::NotFound);   // lit from the start: no core
        CHECK(store.takeResource(coreWorld, core->id, "Ada", kNow, taken, msg) == ActionError::Ok && taken.at == kNow);
        CHECK(store.takeResource(coreWorld, core->id, "Bo", kNow + 10, taken, msg) == ActionError::AlreadyExists);
    }
    {
        WorldStore store;
        CHECK(store.open(db, kOfficialSeed, err));
        CHECK(store.ledger().coresSet(dormant.gate) == 1 && store.ledger().taken(coreWorld, core->id, kNow + 20));
        CHECK(store.installCore(dormant.gate, "Bo", kNow + 20, gate, msg) == ActionError::Ok);
        CHECK(store.installCore(dormant.gate, "Cy", kNow + 30, gate, msg) == ActionError::Ok && gate.lit() && gate.litBy == "Cy");
        CHECK(store.installCore(dormant.gate, "Di", kNow + 40, gate, msg) == ActionError::AlreadyExists);
    }
    {
        // The gate is found lit again; the core is there again a day later, and its row is gone.
        WorldStore store;
        CHECK(store.open(db, kOfficialSeed, err));
        const GateRecord* lit = store.ledger().record(dormant.gate);
        CHECK(store.ledger().lit(dormant.gate) && lit && lit->litBy == "Cy" && lit->litAt == kNow + 30);
        store.purgeTaken(kNow + play::kReturnSeconds - 1);
        CHECK(store.ledger().takenNow(kNow).size() == 1);
        store.purgeTaken(kNow + play::kReturnSeconds);
        CHECK(store.ledger().takenNow(kNow).empty() && store.ledger().lit(dormant.gate));
        const std::vector<DiscovererRecord> board = store.leaderboard(10);
        CHECK(board.size() == 2 && board[0].name == "Cy" && board[0].gates == 1 && board[0].worlds == 0 && board[1].name == "Bo" && board[1].worlds == 1);
        CHECK(store.leaderboard(1).size() == 1 && store.leaderboard(0).empty());
    }
    {
        WorldStore store;
        CHECK(store.open(db, kOfficialSeed, err));
        CHECK(store.ledger().takenNow(kNow).empty());
        CHECK(store.takeResource(coreWorld, core->id, "Bo", kNow + play::kReturnSeconds, taken, msg) == ActionError::Ok);
    }
    std::filesystem::remove_all(dir);
}

void testWorldStore() {
    WorldStore store;
    std::string err;
    CHECK(store.open(":memory:", kOfficialSeed, err));

    const PlanetKey hub = WorldStore::findHubPlanet(kOfficialSeed);
    const PlanetGeometry hubGeom = store.resolvePlanet(hub);
    CHECK(hubGeom.valid && hubGeom.landable && hubGeom.hasGateSite);

    // Find a gas/ice giant in the home galaxy to test non-landable rejection.
    PlanetKey giantKey;
    bool foundGiant = false;
    Universe u(kOfficialSeed);
    Galaxy g(u.home().params);
    for (int dz = 0; dz < 8 && !foundGiant; ++dz) {
        CellKey ck{1, 398, 0, dz};
        auto stars = g.generateCell(ck);
        for (uint32_t si = 0; si < stars.size() && !foundGiant; ++si) {
            StarSystem sys = generateSystem(g, {ck, si}, stars[si]);
            for (const Planet& p : sys.planets) {
                if (!isLandable(p.type)) {
                    giantKey = {u.home().cell, {ck, si}, p.index};
                    foundGiant = true;
                    break;
                }
            }
        }
    }
    CHECK(foundGiant);

    // ClaimPlanet: first succeeds, second returns AlreadyExists.
    DiscoveryRecord disc;
    std::string msg;
    CHECK(store.claimPlanet(giantKey, "Big | Blue", "Alice", 100, disc, msg) == ActionError::Ok && disc.customName == "Big Blue");
    CHECK(store.claimPlanet(giantKey, "Other", "Bob", 101, disc, msg) == ActionError::AlreadyExists);

    // PublishScan: a world that gives a signature is listed once, by its first discoverer; a giant
    // without a gate or a civilization gives none and is refused.
    {
        BeaconRecord beacon;
        CHECK(store.publishScan(hub, hub, "Alice", beacon, msg) == ActionError::Ok);
        CHECK(beacon.code.rfind("S-", 0) == 0 && beacon.planet == hub && beacon.ownerName == "Alice");
        CHECK(beacon.title.find("Sci-fi civilization") == 0);
        CHECK(store.publishScan(hub, hub, "Bob", beacon, msg) == ActionError::AlreadyExists);
        CHECK(store.publishScan(giantKey, hub, "Alice", beacon, msg) == ActionError::NotFound);
        PlanetKey missing = hub;
        missing.planet = 99;
        CHECK(store.publishScan(missing, hub, "Alice", beacon, msg) == ActionError::NotFound);
        bool listed = false;
        for (const BeaconRecord& b : store.listBeacons(16))
            if (b.planet == hub && b.ownerName == "Alice" && b.code.rfind("S-", 0) == 0) listed = true;
        CHECK(listed);
    }

    // ClaimParcel: gas giant -> InvalidArgument.
    ParcelRecord parcel;
    CHECK(store.claimParcel(giantKey, 1, "Alice", "Cloud City", {0, 1, 0}, 0.0, 128.0f, kParcelPublicVisit, 100, parcel, msg) ==
          ActionError::InvalidArgument);

    // ClaimParcel right on gate site -> ProtectedZone.
    CHECK(store.claimParcel(hub, 1, "Alice", "Blocked", hubGeom.gateSiteDir, 0.0, 128.0f, kParcelPublicVisit, 100, parcel, msg) ==
          ActionError::ProtectedZone);

    // ClaimParcel far from gate plaza -> Ok.
    const dvec3 safeDir = orthogonalUnit(hubGeom.gateSiteDir);
    CHECK(store.claimParcel(hub, 1, "Alice", "Alpha Base", safeDir, 0.5, 128.0f, kParcelPublicVisit, 100, parcel, msg) ==
          ActionError::Ok);
    CHECK(parcel.id == 1);

    // ClaimParcel overlapping Alpha Base (50 m away) -> Overlap.
    const dvec3 tangent = orthogonalUnit(safeDir);
    const dvec3 nearDir = normalize(safeDir + tangent * (50.0 / (hubGeom.radiusKm * 1000.0)));
    ParcelRecord overlapParcel;
    CHECK(store.claimParcel(hub, 2, "Bob", "Too Close", nearDir, 0.5, 128.0f, kParcelPublicVisit, 101, overlapParcel, msg) ==
          ActionError::Overlap);

    // PlaceStructure validation.
    StructureRecord sReq;
    sReq.parcelId = parcel.id;
    sReq.prefabId = 8;
    sReq.material = 4;
    sReq.x = 10.0f;
    sReq.y = 0.0f;
    sReq.z = -15.0f;
    sReq.scale = 1.0f;
    StructureRecord sOut;

    CHECK(store.placeStructure(hub, 2, sReq, sOut, msg) == ActionError::PermissionDenied);
    sReq.x = 150.0f;
    CHECK(store.placeStructure(hub, 1, sReq, sOut, msg) == ActionError::OutOfBounds);
    sReq.x = 10.0f;
    sReq.prefabId = kPrefabCount;
    CHECK(store.placeStructure(hub, 1, sReq, sOut, msg) == ActionError::InvalidArgument);
    sReq.prefabId = 8;

    // Quota: 256 structures succeed, 257th fails with QuotaExceeded.
    StructureId lastId = 0;
    for (int i = 0; i < kMaxStructuresPerParcel; ++i) {
        sReq.x = float((i % 16) * 4 - 30);
        sReq.z = float((i / 16) * 4 - 30);
        CHECK(store.placeStructure(hub, 1, sReq, sOut, msg) == ActionError::Ok);
        lastId = sOut.id;
    }
    CHECK(store.placeStructure(hub, 1, sReq, sOut, msg) == ActionError::QuotaExceeded);

    // RemoveStructure: non-owner denied, owner succeeds, then room for 1 more.
    ParcelId removedFrom = 0;
    CHECK(store.removeStructure(hub, 2, lastId, removedFrom, msg) == ActionError::PermissionDenied);
    CHECK(store.removeStructure(hub, 1, lastId, removedFrom, msg) == ActionError::Ok && removedFrom == parcel.id);
    CHECK(store.placeStructure(hub, 1, sReq, sOut, msg) == ActionError::Ok);
}

void testLoopbackServerAndClients() {
    GameServer server;
    std::string err;
    CHECK(server.start({"127.0.0.1", 0, kOfficialSeed, ":memory:"}, err));
    const uint16_t port = server.localPort();
    CHECK(port != 0);

    NetClient alice, bob;
    CHECK(alice.connect("127.0.0.1", port, "Alice", 0, err));
    CHECK(bob.connect("127.0.0.1", port, "Bob", 1, err));

    auto pump = [&](auto&& cond, int maxIters = 300, NetClient* extra = nullptr) {
        for (int i = 0; i < maxIters && !cond(); ++i) {
            server.step(2);
            alice.poll(0.01);
            bob.poll(0.01);
            if (extra) extra->poll(0.01);
        }
        return cond();
    };

    CHECK(pump([&] { return alice.state() == ConnectionState::Connected && bob.state() == ConnectionState::Connected; }));
    CHECK(alice.localPlayerId() != bob.localPlayerId() && alice.localPlayerId() != 0);
    CHECK(alice.universeSeed() == kOfficialSeed && bob.universeSeed() == kOfficialSeed);
    CHECK(alice.hubPlanet() == server.hubPlanet());
    {
        // The server's clock, which turns the planets, reached both: they read the same hour, the one
        // the time of day gives, and it goes on at the pace of the game's clock.
        using namespace std::chrono;
        const double now = worldClockAtUnixMs(uint64_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count()));
        CHECK(alice.worldClock() > 0.0 && std::fabs(alice.worldClock() - bob.worldClock()) < 2.0 * kGameSecondsPerSecond);
        CHECK(std::fabs(alice.worldClock() - now) < 5.0 * kGameSecondsPerSecond);
        const double read = alice.worldClock();
        std::this_thread::sleep_for(milliseconds(60));
        CHECK(alice.worldClock() > read + 0.05 * kGameSecondsPerSecond && alice.worldClock() < read + 10.0 * kGameSecondsPerSecond);
    }

    const PlanetKey hub = server.hubPlanet();
    const ZoneKey sysA{hub.galaxy, true, hub.star, hub.planet};
    const ZoneKey sysB{hub.galaxy, true, {{1, hub.star.cell.x + 1, 0, 0}, 0}, 0};

    // Presence: Alice and Bob in sysA, Charlie in sysB.
    NetClient charlie;
    CHECK(charlie.connect("127.0.0.1", port, "Charlie", 2, err));
    CHECK(pump([&] { return charlie.state() == ConnectionState::Connected; }, 300, &charlie));

    RemotePlayerState stAlice{};
    stAlice.zone = sysA;
    stAlice.posKm = {100.0, 20.0, -5.0};
    stAlice.rot = Quat{};
    stAlice.shipDesign = 2;
    RemotePlayerState stBob{};
    stBob.zone = sysA;
    stBob.posKm = {101.0, 20.0, -5.0};
    RemotePlayerState stCharlie{};
    stCharlie.zone = sysB;
    stCharlie.posKm = {500.0, 0.0, 0.0};

    alice.sendPlayerState(stAlice);
    bob.sendPlayerState(stBob);
    charlie.sendPlayerState(stCharlie);

    // Wait until Bob sees Alice and enough local clock time passes for clean sampling.
    CHECK(pump(
        [&] {
            alice.sendPlayerState(stAlice);
            const auto bSeen = bob.remotePlayers();
            return bSeen.size() == 1 && bSeen[0].id == alice.localPlayerId();
        },
        200, &charlie));
    CHECK(bob.remotePlayers().size() == 1 && bob.remotePlayers()[0].shipDesign == 2);      // relayed by the server
    CHECK(charlie.remotePlayers().empty());  // Charlie is in sysB

    // Local chat stays in sysA; global chat reaches Charlie in sysB too.
    CHECK(alice.sendChat(false, sysA, "Local hi"));
    CHECK(alice.sendChat(true, sysA, "Global hi"));
    std::vector<ChatMessage> aliceChat, bobChat, charlieChat;
    CHECK(pump(
        [&] {
            for (auto& m : alice.drainChat()) aliceChat.push_back(std::move(m));
            for (auto& m : bob.drainChat()) bobChat.push_back(std::move(m));
            for (auto& m : charlie.drainChat()) charlieChat.push_back(std::move(m));
            return bobChat.size() >= 2 && charlieChat.size() >= 1 && aliceChat.size() >= 2;
        },
        200, &charlie));
    CHECK(bobChat.size() == 2 && charlieChat.size() == 1 && charlieChat[0].text == "Global hi");

    // Moving Alice to sysB emits PlayerLeft to Bob in sysA.
    stAlice.zone = sysB;
    alice.sendPlayerState(stAlice);
    CHECK(pump([&] { return bob.remotePlayers().empty(); }, 200, &charlie));

    // A gate dialled from sysA towards sysB: the call reaches the players in sysB, not the caller's system.
    {
        const PlanetKey from{hub.galaxy, hub.star, hub.planet}, to{sysB.galaxy, sysB.star, 0};
        CHECK(bob.sendGateEvent({from, to, GateEventKind::Lock, 1}));
        CHECK(bob.sendGateEvent({from, to, GateEventKind::Open, 7}));
        std::vector<GateEventMsg> charlieGate, bobGate;
        CHECK(pump(
            [&] {
                for (auto& e : charlie.drainGateEvents()) charlieGate.push_back(e);
                for (auto& e : bob.drainGateEvents()) bobGate.push_back(e);
                return charlieGate.size() >= 2;
            },
            200, &charlie));
        CHECK(charlieGate.size() == 2 && charlieGate[0].kind == GateEventKind::Lock && charlieGate[1].kind == GateEventKind::Open &&
              charlieGate[1].to == to);
        CHECK(bobGate.empty());
    }

    // Subscriptions, parcel claim, structure placement, real-time delta, late snapshot, permissions, directory.
    CHECK(alice.subscribePlanet(hub));
    CHECK(bob.subscribePlanet(hub));
    std::vector<PlanetSnapshotMsg> aSnaps, bSnaps;
    CHECK(pump(
        [&] {
            for (auto& s : alice.drainSnapshots()) aSnaps.push_back(std::move(s));
            for (auto& s : bob.drainSnapshots()) bSnaps.push_back(std::move(s));
            return !aSnaps.empty() && !bSnaps.empty();
        },
        200, &charlie));

    const PlanetGeometry hubGeom = server.store().resolvePlanet(hub);
    const dvec3 safeDir = orthogonalUnit(hubGeom.gateSiteDir);
    const uint32_t claimReq = alice.claimParcel(hub, "Founders Plaza", safeDir, 0.25, 128.0f, kParcelPublicVisit);
    CHECK(claimReq != 0);

    std::vector<ActionResultMsg> aRes;
    std::vector<DeltaBroadcastMsg> bDeltas;
    CHECK(pump(
        [&] {
            for (auto& r : alice.drainActionResults()) aRes.push_back(std::move(r));
            for (auto& d : bob.drainDeltas()) bDeltas.push_back(std::move(d));
            return !aRes.empty() && !bDeltas.empty();
        },
        200, &charlie));
    CHECK(aRes.back().requestId == claimReq && aRes.back().error == ActionError::Ok && aRes.back().createdId == 1);
    CHECK(bDeltas.back().kind == DeltaKind::ParcelAdded && bDeltas.back().parcel.title == "Founders Plaza");
    const ParcelId parcelId = aRes.back().createdId;

    StructureRecord st;
    st.parcelId = parcelId;
    st.prefabId = 8;
    st.x = 5.0f;
    st.y = 0.0f;
    st.z = 5.0f;
    st.material = 4;
    const uint32_t placeReq = alice.placeStructure(hub, st);
    CHECK(placeReq != 0);

    aRes.clear();
    bDeltas.clear();
    CHECK(pump(
        [&] {
            for (auto& r : alice.drainActionResults()) aRes.push_back(std::move(r));
            for (auto& d : bob.drainDeltas()) bDeltas.push_back(std::move(d));
            return !aRes.empty() && !bDeltas.empty();
        },
        200, &charlie));
    CHECK(aRes.back().requestId == placeReq && aRes.back().error == ActionError::Ok);
    const StructureId structId = aRes.back().createdId;
    CHECK(bDeltas.back().kind == DeltaKind::StructureAdded && bDeltas.back().structure.id == structId);

    // Late subscriber Charlie receives the parcel & structure in PlanetSnapshot.
    CHECK(charlie.subscribePlanet(hub));
    std::vector<PlanetSnapshotMsg> cSnaps;
    CHECK(pump(
        [&] {
            for (auto& s : charlie.drainSnapshots()) cSnaps.push_back(std::move(s));
            return !cSnaps.empty();
        },
        200, &charlie));
    CHECK(cSnaps.back().parcels.size() == 1 && cSnaps.back().structures.size() == 1 && cSnaps.back().structures[0].id == structId);

    // Non-owner Bob cannot remove Alice's structure.
    const uint32_t bobDelReq = bob.removeStructure(hub, structId);
    std::vector<ActionResultMsg> bRes;
    CHECK(pump(
        [&] {
            for (auto& r : bob.drainActionResults()) bRes.push_back(std::move(r));
            return !bRes.empty();
        },
        200, &charlie));
    CHECK(bRes.back().requestId == bobDelReq && bRes.back().error == ActionError::PermissionDenied);

    // Owner Alice removes it -> broadcast to Bob & Charlie.
    const uint32_t aliceDelReq = alice.removeStructure(hub, structId);
    aRes.clear();
    bDeltas.clear();
    std::vector<DeltaBroadcastMsg> cDeltas;
    CHECK(pump(
        [&] {
            for (auto& r : alice.drainActionResults()) aRes.push_back(std::move(r));
            for (auto& d : bob.drainDeltas()) bDeltas.push_back(std::move(d));
            for (auto& d : charlie.drainDeltas()) cDeltas.push_back(std::move(d));
            return !aRes.empty() && !bDeltas.empty() && !cDeltas.empty();
        },
        200, &charlie));
    CHECK(aRes.back().requestId == aliceDelReq && aRes.back().error == ActionError::Ok);
    CHECK(bDeltas.back().kind == DeltaKind::StructureRemoved && bDeltas.back().removedStructureId == structId);
    CHECK(cDeltas.back().kind == DeltaKind::StructureRemoved && cDeltas.back().removedStructureId == structId);

    // A world locked with the probes goes to the directory for everyone.
    const uint32_t publishReq = bob.publishScan(hub);
    CHECK(publishReq != 0);
    std::vector<ActionResultMsg> pubRes;
    CHECK(pump(
        [&] {
            for (auto& r : bob.drainActionResults()) pubRes.push_back(std::move(r));
            return !pubRes.empty();
        },
        200, &charlie));
    CHECK(!pubRes.empty() && pubRes.back().requestId == publishReq && pubRes.back().error == ActionError::Ok);

    // Directory response includes HUB, the P-1 beacon and Bob's discovery.
    CHECK(alice.requestDirectory(16));
    std::vector<DirectoryResponseMsg> dirs;
    CHECK(pump(
        [&] {
            for (auto& d : alice.drainDirectory()) dirs.push_back(std::move(d));
            return !dirs.empty();
        },
        200, &charlie));
    CHECK(dirs.back().entries.size() >= 2 && dirs.back().entries[0].code == "HUB");
    bool sawBeacon = false;
    for (const BeaconRecord& b : dirs.back().entries) {
        if (b.code == "P-1" && b.title == "Founders Plaza") sawBeacon = true;
    }
    CHECK(sawBeacon);
    bool sawDiscovery = false;
    for (const BeaconRecord& b : dirs.back().entries)
        if (b.code.rfind("S-", 0) == 0 && b.planet == hub && b.ownerName == "Bob") sawDiscovery = true;
    CHECK(sawDiscovery);

    alice.disconnect();
    bob.disconnect();
    charlie.disconnect();
    server.stop();
}

void testPlanetCacheCap() {
    WorldStore store;
    std::string err;
    CHECK(store.open(":memory:", kOfficialSeed, err));
    CHECK(WorldStore::kMaxPlanetCacheEntries == 16384);
    CHECK(store.planetCacheSize() == 0);

    store.setMaxPlanetCacheEntries(4);
    const PlanetKey hub = store.hub();
    const PlanetGeometry hubGeom = store.resolvePlanet(hub);
    CHECK(hubGeom.valid && store.planetCacheSize() == 1);

    // Resolve more distinct planet keys than the cap; cache size must stay bounded at 4.
    for (int i = 0; i < 10; ++i) {
        const PlanetKey key{hub.galaxy, {{1, hub.star.cell.x + i + 1, 0, 0}, 0}, i % 3};
        (void)store.resolvePlanet(key);
        CHECK(store.planetCacheSize() <= 4);
    }
    CHECK(store.planetCacheSize() == 4);

    // Re-resolving hub after eviction still returns the exact same geometry and stays at cap.
    const PlanetGeometry hubAgain = store.resolvePlanet(hub);
    CHECK(hubAgain.valid == hubGeom.valid && hubAgain.landable == hubGeom.landable && hubAgain.radiusKm == hubGeom.radiusKm);
    CHECK(store.planetCacheSize() == 4);

    // Lowering cap immediately evicts excess entries; close() clears the cache.
    store.setMaxPlanetCacheEntries(2);
    CHECK(store.planetCacheSize() == 2);
    store.close();
    CHECK(store.planetCacheSize() == 0);
}

void testIndexedBroadcastsAndCleanup() {
    GameServer server;
    std::string err;
    CHECK(server.start({"127.0.0.1", 0, kOfficialSeed, ":memory:"}, err));
    const uint16_t port = server.localPort();
    CHECK(port != 0);
    CHECK(server.indexedZoneCount() == 0 && server.indexedPlanetCount() == 0);

    NetClient alice, bob, charlie;
    CHECK(alice.connect("127.0.0.1", port, "Alice", 0, err));
    CHECK(bob.connect("127.0.0.1", port, "Bob", 1, err));
    CHECK(charlie.connect("127.0.0.1", port, "Charlie", 2, err));

    auto pump = [&](auto&& cond, int maxIters = 300) {
        for (int i = 0; i < maxIters && !cond(); ++i) {
            server.step(2);
            alice.poll(0.01);
            bob.poll(0.01);
            charlie.poll(0.01);
        }
        return cond();
    };

    CHECK(pump([&] {
        return alice.state() == ConnectionState::Connected && bob.state() == ConnectionState::Connected &&
               charlie.state() == ConnectionState::Connected;
    }));
    CHECK(server.indexedZoneCount() == 0 && server.indexedPlanetCount() == 0);

    const PlanetKey hub = server.hubPlanet();
    const PlanetKey otherPlanet{hub.galaxy, hub.star, hub.planet == 0 ? 1 : 0};
    const ZoneKey sysAOnPlanet{hub.galaxy, true, hub.star, hub.planet};
    const ZoneKey sysAInSpace{hub.galaxy, true, hub.star, -1};
    const ZoneKey sysB{hub.galaxy, true, {{1, hub.star.cell.x + 2, 0, 0}, 0}, 0};

    // Alice (on planet in sysA) and Bob (in space in sysA) must share the same system index,
    // while Charlie in sysB is isolated.
    RemotePlayerState stAlice{}, stBob{}, stCharlie{};
    stAlice.zone = sysAOnPlanet;
    stAlice.posKm = {10.0, 0.0, 0.0};
    stBob.zone = sysAInSpace;
    stBob.posKm = {20.0, 0.0, 0.0};
    stCharlie.zone = sysB;
    stCharlie.posKm = {30.0, 0.0, 0.0};

    CHECK(pump([&] {
        alice.sendPlayerState(stAlice);
        bob.sendPlayerState(stBob);
        charlie.sendPlayerState(stCharlie);
        return server.indexedZoneCount() == 2 && server.zonePeerCount(sysAOnPlanet) == 2 && server.zonePeerCount(sysB) == 1 &&
               bob.remotePlayers().size() == 1 && alice.remotePlayers().size() == 1;
    }));
    CHECK(bob.remotePlayers()[0].id == alice.localPlayerId());
    CHECK(alice.remotePlayers()[0].id == bob.localPlayerId());
    CHECK(charlie.remotePlayers().empty());

    // Moving Alice from sysA to sysB updates zone index, notifies Bob (PlayerLeft), and delivers state to Charlie.
    stAlice.zone = sysB;
    CHECK(pump([&] {
        alice.sendPlayerState(stAlice);
        return server.zonePeerCount(sysAOnPlanet) == 1 && server.zonePeerCount(sysB) == 2 &&
               bob.remotePlayers().empty() && charlie.remotePlayers().size() == 1 &&
               charlie.remotePlayers()[0].id == alice.localPlayerId();
    }));

    // Bob leaves sysA to interstellar space -> sysA bucket is pruned from zonePeers_.
    stBob.zone.inSystem = false;
    bob.sendPlayerState(stBob);
    CHECK(pump([&] { return server.zonePeerCount(sysAOnPlanet) == 0 && server.indexedZoneCount() == 1; }));

    // Planet-indexed deltas: Alice & Bob on hub, Charlie on otherPlanet.
    CHECK(alice.subscribePlanet(hub));
    CHECK(bob.subscribePlanet(hub));
    CHECK(charlie.subscribePlanet(otherPlanet));
    CHECK(pump([&] {
        return server.indexedPlanetCount() == 2 && server.planetPeerCount(hub) == 2 && server.planetPeerCount(otherPlanet) == 1;
    }));
    (void)alice.drainSnapshots();
    (void)bob.drainSnapshots();
    (void)charlie.drainSnapshots();

    const PlanetGeometry hubGeom = server.store().resolvePlanet(hub);
    const dvec3 safeDir = orthogonalUnit(hubGeom.gateSiteDir);
    const uint32_t claimReq = alice.claimParcel(hub, "Index Plaza", safeDir, 0.25, 128.0f, kParcelPublicVisit);
    CHECK(claimReq != 0);
    std::vector<ActionResultMsg> aRes;
    std::vector<DeltaBroadcastMsg> bDeltas, cDeltas;
    CHECK(pump([&] {
        for (auto& r : alice.drainActionResults()) aRes.push_back(std::move(r));
        for (auto& d : bob.drainDeltas()) bDeltas.push_back(std::move(d));
        for (auto& d : charlie.drainDeltas()) cDeltas.push_back(std::move(d));
        return !aRes.empty() && !bDeltas.empty();
    }));
    CHECK(aRes.back().error == ActionError::Ok);
    CHECK(bDeltas.back().kind == DeltaKind::ParcelAdded && bDeltas.back().planet == hub);
    CHECK(cDeltas.empty());  // Charlie subscribed to otherPlanet, not hub
    const ParcelId parcelId = aRes.back().createdId;

    // Re-subscribing Bob to otherPlanet removes him from hub's planetPeers_ bucket.
    CHECK(bob.subscribePlanet(otherPlanet));
    CHECK(pump([&] { return server.planetPeerCount(hub) == 1 && server.planetPeerCount(otherPlanet) == 2; }));
    (void)alice.drainDeltas();
    (void)bob.drainDeltas();

    StructureRecord st{};
    st.parcelId = parcelId;
    st.prefabId = 4;
    st.x = 3.0f;
    st.z = 3.0f;
    st.material = 1;
    CHECK(alice.placeStructure(hub, st) != 0);
    aRes.clear();
    std::vector<DeltaBroadcastMsg> aDeltas;
    bDeltas.clear();
    CHECK(pump([&] {
        for (auto& r : alice.drainActionResults()) aRes.push_back(std::move(r));
        for (auto& d : alice.drainDeltas()) aDeltas.push_back(std::move(d));
        for (auto& d : bob.drainDeltas()) bDeltas.push_back(std::move(d));
        return !aRes.empty() && !aDeltas.empty();
    }));
    CHECK(aRes.back().error == ActionError::Ok && aDeltas.back().kind == DeltaKind::StructureAdded);
    CHECK(bDeltas.empty());  // Bob switched away from hub

    // Disconnect cleans both zonePeers_ and planetPeers_ and notifies remaining peers in sysB.
    alice.disconnect();
    CHECK(pump([&] {
        return server.zonePeerCount(sysB) == 1 && server.planetPeerCount(hub) == 0 &&
               server.indexedPlanetCount() == 1 && charlie.remotePlayers().empty();
    }));

    bob.disconnect();
    charlie.disconnect();
    CHECK(pump([&] { return server.indexedZoneCount() == 0 && server.indexedPlanetCount() == 0; }));
    server.stop();
}

void testParcelStylePersistenceAndBroadcast() {
    const std::filesystem::path dir = testDirectory("parcel-style-net");
    std::filesystem::create_directories(dir);
    const std::string dbPath = (dir / "legacy_upgrade.db").string();
    const PlanetKey hub = WorldStore::findHubPlanet(kOfficialSeed);

    // 1) Legacy DB migration: create old parcels table without `style` column and insert a row.
    {
        sqlite3* raw = nullptr;
        CHECK(sqlite3_open(dbPath.c_str(), &raw) == SQLITE_OK && raw != nullptr);
        const char* createOld =
            "CREATE TABLE parcels ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "galaxy_x INTEGER NOT NULL, galaxy_y INTEGER NOT NULL, galaxy_z INTEGER NOT NULL,"
            "cell_level INTEGER NOT NULL, cell_x INTEGER NOT NULL, cell_y INTEGER NOT NULL, cell_z INTEGER NOT NULL,"
            "star_idx INTEGER NOT NULL, planet_idx INTEGER NOT NULL,"
            "owner_id INTEGER NOT NULL, owner_name TEXT NOT NULL, title TEXT NOT NULL,"
            "dir_x REAL NOT NULL, dir_y REAL NOT NULL, dir_z REAL NOT NULL,"
            "height_km REAL NOT NULL, radius_m REAL NOT NULL, flags INTEGER NOT NULL, created_at INTEGER NOT NULL);";
        char* sqlErr = nullptr;
        CHECK(sqlite3_exec(raw, createOld, nullptr, nullptr, &sqlErr) == SQLITE_OK);
        if (sqlErr) sqlite3_free(sqlErr);

        sqlite3_stmt* ins = nullptr;
        CHECK(sqlite3_prepare_v2(
                  raw,
                  "INSERT INTO parcels (galaxy_x, galaxy_y, galaxy_z, cell_level, cell_x, cell_y, cell_z, star_idx, planet_idx, "
                  "owner_id, owner_name, title, dir_x, dir_y, dir_z, height_km, radius_m, flags, created_at) "
                  "VALUES (?,?,?,?,?,?,?,?,?,?, 'LegacyOwner', 'Legacy Outpost', 1.0, 0.0, 0.0, 0.1, 128.0, 1, 1000);",
                  -1, &ins, nullptr) == SQLITE_OK);
        sqlite3_bind_int64(ins, 1, hub.galaxy.x);
        sqlite3_bind_int64(ins, 2, hub.galaxy.y);
        sqlite3_bind_int64(ins, 3, hub.galaxy.z);
        sqlite3_bind_int(ins, 4, hub.star.cell.level);
        sqlite3_bind_int(ins, 5, hub.star.cell.x);
        sqlite3_bind_int(ins, 6, hub.star.cell.y);
        sqlite3_bind_int(ins, 7, hub.star.cell.z);
        sqlite3_bind_int64(ins, 8, hub.star.index);
        sqlite3_bind_int(ins, 9, hub.planet);
        sqlite3_bind_int64(ins, 10, 77);
        CHECK(sqlite3_step(ins) == SQLITE_DONE);
        sqlite3_finalize(ins);
        sqlite3_close(raw);
    }

    // Reopen with WorldStore: migration adds `style` defaulting to 0, and setParcelStyle persists across reopen.
    ParcelId legacyId = 0;
    {
        WorldStore store;
        std::string err;
        CHECK(store.open(dbPath, kOfficialSeed, err));
        PlanetSnapshotMsg snap;
        CHECK(store.loadPlanetSnapshot(hub, snap, err));
        CHECK(snap.parcels.size() == 1 && snap.parcels[0].title == "Legacy Outpost" && snap.parcels[0].style == 0);
        legacyId = snap.parcels[0].id;

        std::string msg;
        CHECK(store.setParcelStyle(hub, 88, legacyId, 2, msg) == ActionError::PermissionDenied);
        CHECK(store.setParcelStyle(hub, 77, legacyId, 99, msg) == ActionError::InvalidArgument);
        CHECK(store.setParcelStyle(hub, 77, 99999, 2, msg) == ActionError::NotFound);
        CHECK(store.setParcelStyle(hub, 77, legacyId, 2, msg) == ActionError::Ok);
    }
    {
        WorldStore store;
        std::string err;
        CHECK(store.open(dbPath, kOfficialSeed, err));
        PlanetSnapshotMsg snap;
        CHECK(store.loadPlanetSnapshot(hub, snap, err));
        CHECK(snap.parcels.size() == 1 && snap.parcels[0].id == legacyId && snap.parcels[0].style == 2);
    }

    // 2) Live loopback server: claim with Frontier style, non-owner denied, owner switches to Monolith, peer receives delta + new client sees snapshot.
    GameServer server;
    std::string err;
    ServerConfig cfg;
    cfg.bindHost = "127.0.0.1";
    cfg.port = 0;
    cfg.seed = kOfficialSeed;
    cfg.dbPath = ":memory:";
    CHECK(server.start(cfg, err));

    NetClient alice, bob, charlie;
    CHECK(alice.connect("127.0.0.1", server.localPort(), "Alice", 0, err));
    CHECK(bob.connect("127.0.0.1", server.localPort(), "Bob", 1, err));

    auto pump = [&](auto&& cond, int maxIters = 500) {
        for (int i = 0; i < maxIters && !cond(); ++i) {
            server.step(2);
            alice.poll(0.016);
            bob.poll(0.016);
            charlie.poll(0.016);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return cond();
    };

    CHECK(pump([&] { return alice.state() == ConnectionState::Connected && bob.state() == ConnectionState::Connected; }));
    CHECK(alice.subscribePlanet(hub) && bob.subscribePlanet(hub));
    CHECK(pump([&] { return server.planetPeerCount(hub) == 2; }));
    (void)alice.drainSnapshots();
    (void)bob.drainSnapshots();

    const PlanetGeometry geom = server.store().resolvePlanet(hub);
    const dvec3 safeDir = orthogonalUnit(geom.gateSiteDir);
    CHECK(alice.claimParcel(hub, "Frontier Outpost", safeDir, 0.25, 128.0f, kParcelPublicVisit, 1) != 0);

    std::vector<ActionResultMsg> aRes;
    std::vector<DeltaBroadcastMsg> bDeltas;
    CHECK(pump([&] {
        for (auto& r : alice.drainActionResults()) aRes.push_back(std::move(r));
        for (auto& d : bob.drainDeltas()) bDeltas.push_back(std::move(d));
        return !aRes.empty() && !bDeltas.empty();
    }));
    CHECK(aRes.back().error == ActionError::Ok);
    CHECK(bDeltas.back().kind == DeltaKind::ParcelAdded && bDeltas.back().parcel.style == 1);
    const ParcelId parcelId = aRes.back().createdId;

    // Non-owner Bob cannot change Alice's parcel style.
    std::vector<ActionResultMsg> bRes;
    CHECK(bob.setParcelStyle(hub, parcelId, 2) != 0);
    CHECK(pump([&] {
        for (auto& r : bob.drainActionResults()) bRes.push_back(std::move(r));
        return !bRes.empty();
    }));
    CHECK(bRes.back().error == ActionError::PermissionDenied);

    // Owner Alice switches parcel style to Monolith (2): Bob receives ParcelStyleUpdated live.
    aRes.clear();
    bDeltas.clear();
    CHECK(alice.setParcelStyle(hub, parcelId, 2) != 0);
    CHECK(pump([&] {
        for (auto& r : alice.drainActionResults()) aRes.push_back(std::move(r));
        for (auto& d : bob.drainDeltas()) bDeltas.push_back(std::move(d));
        return !aRes.empty() && !bDeltas.empty();
    }));
    CHECK(aRes.back().error == ActionError::Ok);
    CHECK(bDeltas.back().kind == DeltaKind::ParcelStyleUpdated &&
          bDeltas.back().styledParcelId == parcelId && bDeltas.back().parcelStyle == 2);

    // Newly joining Charlie receives the updated style in PlanetSnapshot.
    CHECK(charlie.connect("127.0.0.1", server.localPort(), "Charlie", 2, err));
    CHECK(pump([&] { return charlie.state() == ConnectionState::Connected; }));
    CHECK(charlie.subscribePlanet(hub));
    std::vector<PlanetSnapshotMsg> cSnaps;
    CHECK(pump([&] {
        for (auto& s : charlie.drainSnapshots()) cSnaps.push_back(std::move(s));
        return !cSnaps.empty();
    }));
    CHECK(cSnaps.back().parcels.size() == 1 && cSnaps.back().parcels[0].id == parcelId && cSnaps.back().parcels[0].style == 2);

    alice.disconnect();
    bob.disconnect();
    charlie.disconnect();
    server.stop();

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void testMarketProtocolRoundTrip() {
    CHECK(kProtoVersion >= 8);

    // MarketQuery round-trip & malformed rejection
    {
        MarketQueryMsg in{samplePlanet(3)}, out;
        auto bytes = encodeMarketQuery(in);
        CHECK(decodeMarketQuery(bytes.data(), bytes.size(), out));
        CHECK(out.planet == in.planet);
        bytes.pop_back();
        CHECK(!decodeMarketQuery(bytes.data(), bytes.size(), out));
    }

    // MarketSnapshot round-trip & bounds validation
    {
        MarketSnapshotMsg in;
        in.planet = samplePlanet(2);
        in.profile = uint8_t(MarketProfile::SciFiMetropolis);
        in.outpostModules = 4;
        in.marketName = "Neo Earth";
        in.updatedAt = 1700000123ULL;
        in.items.push_back({uint8_t(Commodity::Electronics), 42, 48, 1.15});
        in.items.push_back({uint8_t(Commodity::EnergyCores), 19, 32, 0.88});

        MarketSnapshotMsg out;
        auto bytes = encodeMarketSnapshot(in);
        CHECK(decodeMarketSnapshot(bytes.data(), bytes.size(), out));
        CHECK(out.planet == in.planet && out.profile == in.profile && out.outpostModules == 4);
        CHECK(out.marketName == "Neo Earth" && out.updatedAt == 1700000123ULL);
        CHECK(out.items.size() == 2);
        CHECK(out.items[0].commodityId == uint8_t(Commodity::Electronics) && out.items[0].stock == 42 &&
              out.items[0].targetStock == 48 && std::fabs(out.items[0].priceFactor - 1.15) < 1e-9);
        CHECK(out.items[1].commodityId == uint8_t(Commodity::EnergyCores) && out.items[1].stock == 19);

        // Invalid profile rejected
        MarketSnapshotMsg badProf = in;
        badProf.profile = 99;
        auto badBytes = encodeMarketSnapshot(badProf);
        CHECK(!decodeMarketSnapshot(badBytes.data(), badBytes.size(), out));

        // Out-of-bounds priceFactor rejected
        MarketSnapshotMsg badPrice = in;
        badPrice.items[0].priceFactor = 9.99;
        auto badPriceBytes = encodeMarketSnapshot(badPrice);
        CHECK(!decodeMarketSnapshot(badPriceBytes.data(), badPriceBytes.size(), out));

        // Invalid commodityId rejected
        MarketSnapshotMsg badCom = in;
        badCom.items[0].commodityId = uint8_t(kCommodityCount);
        auto badComBytes = encodeMarketSnapshot(badCom);
        CHECK(!decodeMarketSnapshot(badComBytes.data(), badComBytes.size(), out));
    }

    // MarketTrade round-trip
    {
        MarketTradeMsg in{77, samplePlanet(1), uint8_t(Commodity::RawOre), 12, true}, out;
        auto bytes = encodeMarketTrade(in);
        CHECK(decodeMarketTrade(bytes.data(), bytes.size(), out));
        CHECK(out.requestId == 77 && out.planet == in.planet && out.commodityId == uint8_t(Commodity::RawOre));
        CHECK(out.quantity == 12 && out.isBuy);
        bytes.push_back(0x01);
        CHECK(!decodeMarketTrade(bytes.data(), bytes.size(), out));
    }

    // MarketUpdate round-trip & bounds validation
    {
        MarketUpdateMsg in{samplePlanet(2), uint8_t(Commodity::CulturalRelics), 11, 22, 1.32, 1700000456ULL, "Alice"}, out;
        auto bytes = encodeMarketUpdate(in);
        CHECK(decodeMarketUpdate(bytes.data(), bytes.size(), out));
        CHECK(out.planet == in.planet && out.commodityId == uint8_t(Commodity::CulturalRelics));
        CHECK(out.stock == 11 && out.targetStock == 22 && std::fabs(out.priceFactor - 1.32) < 1e-9);
        CHECK(out.updatedAt == 1700000456ULL && out.traderName == "Alice");

        // Negative stock rejected on decode
        MarketUpdateMsg badStock = in;
        badStock.stock = -1;
        auto badBytes = encodeMarketUpdate(badStock);
        CHECK(!decodeMarketUpdate(badBytes.data(), badBytes.size(), out));
    }
}

void testWorldStoreMarketPersistenceAndValidation() {
    const std::filesystem::path dir = testDirectory("market-store");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string dbPath = (dir / "world.db").string();

    const uint64_t t0 = 1700000000ULL;
    PlanetKey hub;
    int stockAfterBuy = 0;
    double factorAfterBuy = 1.0;

    {
        WorldStore store;
        std::string err;
        CHECK(store.open(dbPath, kOfficialSeed, err));
        hub = store.hub();

        // Living settlement market (Hub / Earth -> SciFiMetropolis)
        MarketSnapshotMsg snap;
        CHECK(store.loadMarketSnapshot(hub, t0, snap, err) == ActionError::Ok);
        CHECK(snap.planet == hub);
        CHECK(snap.profile == uint8_t(MarketProfile::SciFiMetropolis));
        CHECK(int(snap.items.size()) == kCommodityCount);
        const int initElecStock = snap.items[size_t(Commodity::Electronics)].stock;
        CHECK(initElecStock >= 10);

        // Anti-exploit rejections
        MarketUpdateMsg upd;
        int64_t unitPrice = 0;
        CHECK(store.executeMarketTrade(hub, uint8_t(kCommodityCount), 1, true, "Mallory", t0, upd, unitPrice, err) ==
              ActionError::InvalidArgument);
        CHECK(store.executeMarketTrade(hub, uint8_t(Commodity::Electronics), 0, true, "Mallory", t0, upd, unitPrice, err) ==
              ActionError::InvalidArgument);
        CHECK(store.executeMarketTrade(hub, uint8_t(Commodity::Electronics), -5, true, "Mallory", t0, upd, unitPrice, err) ==
              ActionError::InvalidArgument);
        CHECK(store.executeMarketTrade(hub, uint8_t(Commodity::Electronics), kMaxTradeQuantityPerTx + 1, true, "Mallory",
                                       t0, upd, unitPrice, err) == ActionError::InvalidArgument);
        CHECK(store.executeMarketTrade(hub, uint8_t(Commodity::Electronics), initElecStock + 1, true, "Mallory", t0, upd,
                                       unitPrice, err) == ActionError::OutOfBounds);

        // Non-existent planet rejected
        const PlanetKey bogus{{999, 999, 999}, {{1, 0, 0, 0}, 0}, 99};
        CHECK(store.loadMarketSnapshot(bogus, t0, snap, err) == ActionError::NotFound);
        CHECK(store.executeMarketTrade(bogus, 0, 1, true, "Alice", t0, upd, unitPrice, err) == ActionError::NotFound);

        // Valid buy updates stock & priceFactor
        CHECK(store.executeMarketTrade(hub, uint8_t(Commodity::Electronics), 6, true, "Alice", t0, upd, unitPrice, err) ==
              ActionError::Ok);
        CHECK(unitPrice > 0);
        CHECK(upd.stock == initElecStock - 6);
        CHECK(upd.priceFactor > 1.0 && upd.priceFactor <= kMaxPriceFactor);
        CHECK(upd.traderName == "Alice");
        stockAfterBuy = upd.stock;
        factorAfterBuy = upd.priceFactor;
    }

    // Reopen SQLite DB from disk: market state persisted and mean-reverts over time
    {
        WorldStore store;
        std::string err;
        CHECK(store.open(dbPath, kOfficialSeed, err));

        MarketSnapshotMsg snap;
        CHECK(store.loadMarketSnapshot(hub, t0, snap, err) == ActionError::Ok);
        CHECK(snap.items[size_t(Commodity::Electronics)].stock == stockAfterBuy);
        CHECK(std::fabs(snap.items[size_t(Commodity::Electronics)].priceFactor - factorAfterBuy) < 1e-6);

        // Partial mean reversion after 30 minutes
        MarketSnapshotMsg snapLater;
        CHECK(store.loadMarketSnapshot(hub, t0 + 1800, snapLater, err) == ActionError::Ok);
        CHECK(snapLater.items[size_t(Commodity::Electronics)].stock > stockAfterBuy);
        CHECK(snapLater.items[size_t(Commodity::Electronics)].priceFactor < factorAfterBuy);
        CHECK(snapLater.items[size_t(Commodity::Electronics)].priceFactor >= 1.0);

        // Full mean reversion after 10 hours
        MarketSnapshotMsg snapEq;
        CHECK(store.loadMarketSnapshot(hub, t0 + 36000, snapEq, err) == ActionError::Ok);
        CHECK(snapEq.items[size_t(Commodity::Electronics)].stock ==
              snapEq.items[size_t(Commodity::Electronics)].targetStock);
        CHECK(std::fabs(snapEq.items[size_t(Commodity::Electronics)].priceFactor - 1.0) < 1e-3);

        // Player outpost market on Mars (uninhabited landable planet in Sol)
        const PlanetKey mars{kEarthPlanetKey.galaxy, kEarthPlanetKey.star, 3};
        const PlanetGeometry marsGeom = store.resolvePlanet(mars);
        if (marsGeom.valid && marsGeom.landable) {
            CHECK(store.loadMarketSnapshot(mars, t0, snap, err) == ActionError::NotFound);
            ParcelRecord pr;
            const dvec3 anchor = marsGeom.hasGateSite ? orthogonalUnit(marsGeom.gateSiteDir) : dvec3{0, 1, 0};
            CHECK(store.claimParcel(mars, 1, "Alice", "Ares Depot", anchor, 0.0, 96.0f, kParcelPublicVisit, t0 * 1000,
                                    pr, err) == ActionError::Ok);
            StructureRecord sReq;
            sReq.parcelId = pr.id;
            sReq.prefabId = 0;
            sReq.scale = 1.0f;
            StructureRecord sOut;
            CHECK(store.placeStructure(mars, 1, sReq, sOut, err) == ActionError::Ok);
            CHECK(store.loadMarketSnapshot(mars, t0, snap, err) == ActionError::Ok);
            CHECK(snap.profile == uint8_t(MarketProfile::PlayerOutpost));
            CHECK(snap.outpostModules == 1);
            CHECK(snap.marketName == "Ares Depot");
        }
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void testLiveMultiplayerMarketSync() {
    const std::filesystem::path dir = testDirectory("market-live");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    GameServer server;
    ServerConfig cfg;
    cfg.bindHost = "127.0.0.1";
    cfg.port = 0;
    cfg.seed = kOfficialSeed;
    cfg.dbPath = (dir / "server.db").string();
    std::string err;
    CHECK(server.start(cfg, err));

    NetClient alice, bob, charlie;
    CHECK(alice.connect("127.0.0.1", server.localPort(), "Alice", 0, err));
    CHECK(bob.connect("127.0.0.1", server.localPort(), "Bob", 1, err));

    auto pump = [&](auto pred, int maxIters = 150) {
        for (int i = 0; i < maxIters; ++i) {
            server.step(5);
            alice.poll(0.01);
            bob.poll(0.01);
            if (charlie.state() != ConnectionState::Disconnected) charlie.poll(0.01);
            if (pred()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return pred();
    };

    CHECK(pump([&] { return alice.state() == ConnectionState::Connected && bob.state() == ConnectionState::Connected; }));
    const PlanetKey hub = server.hubPlanet();

    CHECK(alice.subscribePlanet(hub));
    CHECK(bob.subscribePlanet(hub));
    CHECK(alice.queryMarket(hub));
    CHECK(bob.queryMarket(hub));

    std::vector<MarketSnapshotMsg> aSnaps, bSnaps;
    CHECK(pump([&] {
        for (auto& s : alice.drainMarketSnapshots()) aSnaps.push_back(std::move(s));
        for (auto& s : bob.drainMarketSnapshots()) bSnaps.push_back(std::move(s));
        return !aSnaps.empty() && !bSnaps.empty();
    }));
    CHECK(aSnaps.back().planet == hub && int(aSnaps.back().items.size()) == kCommodityCount);
    const int initStock = aSnaps.back().items[size_t(Commodity::Electronics)].stock;
    CHECK(initStock == bSnaps.back().items[size_t(Commodity::Electronics)].stock);
    CHECK(initStock >= 10);

    // Alice buys 5 Electronics -> Bob receives live MarketUpdate broadcast
    const uint32_t buyReqId = alice.marketTrade(hub, uint8_t(Commodity::Electronics), 5, true);
    CHECK(buyReqId != 0);

    std::vector<ActionResultMsg> aRes;
    std::vector<MarketUpdateMsg> aUpd, bUpd;
    CHECK(pump([&] {
        for (auto& r : alice.drainActionResults()) aRes.push_back(std::move(r));
        for (auto& u : alice.drainMarketUpdates()) aUpd.push_back(std::move(u));
        for (auto& u : bob.drainMarketUpdates()) bUpd.push_back(std::move(u));
        return !aRes.empty() && !aUpd.empty() && !bUpd.empty();
    }));
    CHECK(aRes.back().requestId == buyReqId && aRes.back().error == ActionError::Ok && aRes.back().createdId > 0);
    CHECK(bUpd.back().planet == hub && bUpd.back().commodityId == uint8_t(Commodity::Electronics));
    CHECK(bUpd.back().stock == initStock - 5);
    CHECK(bUpd.back().priceFactor > 1.0);
    CHECK(bUpd.back().traderName == "Alice");
    CHECK(aUpd.back().stock == bUpd.back().stock);

    const int stockAfterAlice = bUpd.back().stock;

    // Bob tries to buy more than remaining stock -> rejected with OutOfBounds + fresh snapshot sent
    std::vector<ActionResultMsg> bRes;
    bSnaps.clear();
    const uint32_t badReqId = bob.marketTrade(hub, uint8_t(Commodity::Electronics), stockAfterAlice + 5, true);
    CHECK(badReqId != 0);
    CHECK(pump([&] {
        for (auto& r : bob.drainActionResults()) bRes.push_back(std::move(r));
        for (auto& s : bob.drainMarketSnapshots()) bSnaps.push_back(std::move(s));
        return !bRes.empty() && !bSnaps.empty();
    }));
    CHECK(bRes.back().requestId == badReqId && bRes.back().error == ActionError::OutOfBounds);
    CHECK(bSnaps.back().items[size_t(Commodity::Electronics)].stock == stockAfterAlice);

    // Bob sells 3 Electronics -> Alice receives live MarketUpdate
    aUpd.clear();
    bRes.clear();
    const uint32_t sellReqId = bob.marketTrade(hub, uint8_t(Commodity::Electronics), 3, false);
    CHECK(sellReqId != 0);
    CHECK(pump([&] {
        for (auto& r : bob.drainActionResults()) bRes.push_back(std::move(r));
        for (auto& u : alice.drainMarketUpdates()) aUpd.push_back(std::move(u));
        return !bRes.empty() && !aUpd.empty();
    }));
    CHECK(bRes.back().requestId == sellReqId && bRes.back().error == ActionError::Ok && bRes.back().createdId > 0);
    CHECK(aUpd.back().stock == stockAfterAlice + 3);
    CHECK(aUpd.back().traderName == "Bob");

    const int finalStock = aUpd.back().stock;
    const double finalFactor = aUpd.back().priceFactor;

    // Charlie joins later and queries market -> sees persisted live state
    CHECK(charlie.connect("127.0.0.1", server.localPort(), "Charlie", 2, err));
    CHECK(pump([&] { return charlie.state() == ConnectionState::Connected; }));
    CHECK(charlie.queryMarket(hub));
    std::vector<MarketSnapshotMsg> cSnaps;
    CHECK(pump([&] {
        for (auto& s : charlie.drainMarketSnapshots()) cSnaps.push_back(std::move(s));
        return !cSnaps.empty();
    }));
    CHECK(cSnaps.back().items[size_t(Commodity::Electronics)].stock == finalStock);
    CHECK(std::fabs(cSnaps.back().items[size_t(Commodity::Electronics)].priceFactor - finalFactor) < 1e-6);

    alice.disconnect();
    bob.disconnect();
    charlie.disconnect();
    server.stop();

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

}  // namespace

int main() {
    testProtocolRoundTrip();
    testMarketProtocolRoundTrip();
    testInterpolator();
    testWorldStore();
    testWorldStoreFile();
    testWorldStoreLedger();
    testWorldStoreMarketPersistenceAndValidation();
    testPlanetCacheCap();
    testLoopbackServerAndClients();
    testIndexedBroadcastsAndCleanup();
    testParcelStylePersistenceAndBroadcast();
    testLiveMultiplayerMarketSync();
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all net tests passed\n");
    return 0;
}
