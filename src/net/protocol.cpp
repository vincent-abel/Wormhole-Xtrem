#include "net/protocol.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#include "build/prefabs.h"
#include "world/gameplay.h"

namespace wx::net {

namespace {

constexpr size_t kMaxRecordsPerMessage = 4096;
constexpr size_t kMaxStringBytes = 1024;

bool finiteVec3(const dvec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finiteQuat(const Quat& q) {
    return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
}

class ByteWriter {
public:
    ByteWriter() : buf_(owned_) {}
    explicit ByteWriter(std::vector<uint8_t>& external) : buf_(external) { buf_.clear(); }

    void u8(uint8_t v) { buf_.push_back(v); }
    void bool8(bool v) { u8(v ? 1u : 0u); }
    void u16(uint16_t v) {
        buf_.push_back(uint8_t(v & 0xFFu));
        buf_.push_back(uint8_t((v >> 8) & 0xFFu));
    }
    void u32(uint32_t v) {
        for (int i = 0; i < 4; ++i) buf_.push_back(uint8_t((v >> (8 * i)) & 0xFFu));
    }
    void u64(uint64_t v) {
        for (int i = 0; i < 8; ++i) buf_.push_back(uint8_t((v >> (8 * i)) & 0xFFu));
    }
    void i32(int32_t v) { u32(std::bit_cast<uint32_t>(v)); }
    void i64(int64_t v) { u64(std::bit_cast<uint64_t>(v)); }
    void f32(float v) { u32(std::bit_cast<uint32_t>(v)); }
    void f64(double v) { u64(std::bit_cast<uint64_t>(v)); }

    void str(const char* data, size_t len, size_t maxBytes = kMaxStringBytes) {
        const size_t n = std::min(len, maxBytes);
        u16(uint16_t(n));
        buf_.insert(buf_.end(), data, data + n);
    }
    void str(const std::string& s, size_t maxBytes = kMaxStringBytes) {
        str(s.data(), s.size(), maxBytes);
    }
    void vec3(const dvec3& v) {
        f64(v.x);
        f64(v.y);
        f64(v.z);
    }
    void quat(const Quat& q) {
        f64(q.w);
        f64(q.x);
        f64(q.y);
        f64(q.z);
    }
    void galaxyCell(const GalaxyCell& c) {
        i64(c.x);
        i64(c.y);
        i64(c.z);
    }
    void starId(const StarId& s) {
        i32(s.cell.level);
        i32(s.cell.x);
        i32(s.cell.y);
        i32(s.cell.z);
        u32(s.index);
    }
    void planetKey(const PlanetKey& p) {
        galaxyCell(p.galaxy);
        starId(p.star);
        i32(p.planet);
    }
    void zoneKey(const ZoneKey& z) {
        galaxyCell(z.galaxy);
        bool8(z.inSystem);
        starId(z.star);
        i32(z.planet);
    }
    void discovery(const DiscoveryRecord& d) {
        planetKey(d.planet);
        str(d.customName, kMaxTitleLen);
        str(d.discovererName, kMaxPlayerNameLen);
        u64(d.discoveredAt);
    }
    void parcel(const ParcelRecord& p) {
        u64(p.id);
        planetKey(p.planet);
        u64(p.ownerId);
        str(p.ownerName, kMaxPlayerNameLen);
        str(p.title, kMaxTitleLen);
        vec3(p.anchorDir);
        f64(p.anchorHeightKm);
        f32(p.radiusM);
        u32(p.flags);
        u64(p.createdAt);
        u8(p.style);
    }
    void structure(const StructureRecord& s) {
        u64(s.id);
        u64(s.parcelId);
        u16(s.prefabId);
        f32(s.x);
        f32(s.y);
        f32(s.z);
        f32(s.yaw);
        f32(s.scale);
        u8(s.material);
        u32(s.colorRgba);
        u64(s.ownerId);
    }
    void beacon(const BeaconRecord& b) {
        str(b.code, 32);
        planetKey(b.planet);
        str(b.title, kMaxTitleLen);
        str(b.ownerName, kMaxPlayerNameLen);
        u32(b.onlineCount);
        u32(b.visits);
        str(b.worldName, kMaxTitleLen);
        str(b.discoveredBy, kMaxPlayerNameLen);
    }
    void gate(const GateRecord& g) {
        planetKey(g.gate);
        u8(uint8_t(std::clamp(g.cores, 0, play::kCoresPerGate)));
        str(g.litBy, kMaxPlayerNameLen);
        u64(g.litAt);
    }
    void taken(const TakenRecord& t) {
        planetKey(t.planet);
        u32(t.resource);
        u64(t.at);
    }

    std::vector<uint8_t> take() { return std::move(owned_); }

private:
    std::vector<uint8_t> owned_;
    std::vector<uint8_t>& buf_;
};

class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t len) : data_(data), len_(len) {}

    size_t remaining() const { return len_ - pos_; }
    bool ok() const { return ok_; }
    bool done() const { return ok_ && pos_ == len_; }

    uint8_t u8() {
        if (!require(1)) return 0;
        return data_[pos_++];
    }
    bool bool8() {
        const uint8_t v = u8();
        if (v > 1) ok_ = false;
        return v != 0;
    }
    uint16_t u16() {
        if (!require(2)) return 0;
        const uint16_t v = uint16_t(data_[pos_]) | (uint16_t(data_[pos_ + 1]) << 8);
        pos_ += 2;
        return v;
    }
    uint32_t u32() {
        if (!require(4)) return 0;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= uint32_t(data_[pos_ + i]) << (8 * i);
        pos_ += 4;
        return v;
    }
    uint64_t u64() {
        if (!require(8)) return 0;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= uint64_t(data_[pos_ + i]) << (8 * i);
        pos_ += 8;
        return v;
    }
    int32_t i32() { return std::bit_cast<int32_t>(u32()); }
    int64_t i64() { return std::bit_cast<int64_t>(u64()); }
    float f32() {
        const float v = std::bit_cast<float>(u32());
        if (!std::isfinite(v)) ok_ = false;
        return v;
    }
    double f64() {
        const double v = std::bit_cast<double>(u64());
        if (!std::isfinite(v)) ok_ = false;
        return v;
    }
    std::string str(size_t maxBytes = kMaxStringBytes) {
        const uint16_t n = u16();
        if (!ok_ || n > maxBytes || !require(n)) {
            ok_ = false;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(data_ + pos_), n);
        pos_ += n;
        return s;
    }
    dvec3 vec3() {
        dvec3 v{f64(), f64(), f64()};
        if (!finiteVec3(v)) ok_ = false;
        return v;
    }
    Quat quat() {
        Quat q{f64(), f64(), f64(), f64()};
        if (!finiteQuat(q)) ok_ = false;
        return q;
    }
    GalaxyCell galaxyCell() { return {i64(), i64(), i64()}; }
    StarId starId() {
        StarId s;
        s.cell.level = i32();
        s.cell.x = i32();
        s.cell.y = i32();
        s.cell.z = i32();
        s.index = u32();
        return s;
    }
    PlanetKey planetKey() {
        PlanetKey p;
        p.galaxy = galaxyCell();
        p.star = starId();
        p.planet = i32();
        return p;
    }
    ZoneKey zoneKey() {
        ZoneKey z;
        z.galaxy = galaxyCell();
        z.inSystem = bool8();
        z.star = starId();
        z.planet = i32();
        return z;
    }
    DiscoveryRecord discovery() {
        DiscoveryRecord d;
        d.planet = planetKey();
        d.customName = str(kMaxTitleLen);
        d.discovererName = str(kMaxPlayerNameLen);
        d.discoveredAt = u64();
        return d;
    }
    ParcelRecord parcel() {
        ParcelRecord p;
        p.id = u64();
        p.planet = planetKey();
        p.ownerId = u64();
        p.ownerName = str(kMaxPlayerNameLen);
        p.title = str(kMaxTitleLen);
        p.anchorDir = vec3();
        p.anchorHeightKm = f64();
        p.radiusM = f32();
        p.flags = u32();
        p.createdAt = u64();
        p.style = u8();
        if (!build::isValidOutpostStyle(p.style)) ok_ = false;
        return p;
    }
    StructureRecord structure() {
        StructureRecord s;
        s.id = u64();
        s.parcelId = u64();
        s.prefabId = u16();
        s.x = f32();
        s.y = f32();
        s.z = f32();
        s.yaw = f32();
        s.scale = f32();
        s.material = u8();
        s.colorRgba = u32();
        s.ownerId = u64();
        return s;
    }
    BeaconRecord beacon() {
        BeaconRecord b;
        b.code = str(32);
        b.planet = planetKey();
        b.title = str(kMaxTitleLen);
        b.ownerName = str(kMaxPlayerNameLen);
        b.onlineCount = u32();
        b.visits = u32();
        b.worldName = str(kMaxTitleLen);
        b.discoveredBy = str(kMaxPlayerNameLen);
        return b;
    }
    GateRecord gate() {
        GateRecord g;
        g.gate = planetKey();
        g.cores = u8();
        if (g.cores > play::kCoresPerGate) ok_ = false;
        g.litBy = str(kMaxPlayerNameLen);
        g.litAt = u64();
        return g;
    }
    TakenRecord taken() {
        TakenRecord t;
        t.planet = planetKey();
        t.resource = u32();
        t.at = u64();
        return t;
    }

private:
    bool require(size_t n) {
        if (!ok_ || n > len_ - pos_) {
            ok_ = false;
            return false;
        }
        return true;
    }

    const uint8_t* data_;
    size_t len_;
    size_t pos_ = 0;
    bool ok_ = true;
};

}  // namespace

void encodeFrameInto(MsgType type, const uint8_t* payload, size_t payloadLen, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(kFrameHeaderBytes + payloadLen);
    ByteWriter w(out);
    w.u16(kFrameMagic);
    w.u16(uint16_t(type));
    w.u32(uint32_t(payloadLen));
    if (payloadLen > 0) out.insert(out.end(), payload, payload + payloadLen);
}

std::vector<uint8_t> encodeFrame(MsgType type, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> frame;
    encodeFrameInto(type, payload.data(), payload.size(), frame);
    return frame;
}

FrameStatus tryDecodeFrame(const uint8_t* data, size_t len, MsgType& outType, std::vector<uint8_t>& outPayload, size_t& consumed) {
    consumed = 0;
    if (len < kFrameHeaderBytes) return FrameStatus::NeedMoreData;
    const uint16_t magic = uint16_t(data[0]) | (uint16_t(data[1]) << 8);
    if (magic != kFrameMagic) return FrameStatus::Invalid;
    const uint16_t rawType = uint16_t(data[2]) | (uint16_t(data[3]) << 8);
    const uint32_t payloadLen = uint32_t(data[4]) | (uint32_t(data[5]) << 8) | (uint32_t(data[6]) << 16) | (uint32_t(data[7]) << 24);
    if (payloadLen > kMaxFrameBytes) return FrameStatus::Invalid;
    const size_t total = kFrameHeaderBytes + size_t(payloadLen);
    if (len < total) return FrameStatus::NeedMoreData;
    outType = MsgType(rawType);
    outPayload.assign(data + kFrameHeaderBytes, data + total);
    consumed = total;
    return FrameStatus::Ok;
}

std::vector<uint8_t> encodeHello(const HelloMsg& m) {
    ByteWriter w;
    w.u16(m.version);
    w.str(m.playerName, kMaxPlayerNameLen);
    w.u8(m.avatarVariant);
    return w.take();
}

bool decodeHello(const uint8_t* data, size_t len, HelloMsg& out) {
    ByteReader r(data, len);
    out.version = r.u16();
    out.playerName = r.str(kMaxPlayerNameLen);
    out.avatarVariant = r.u8();
    return r.done();
}

std::vector<uint8_t> encodeWelcome(const WelcomeMsg& m) {
    ByteWriter w;
    w.u64(m.playerId);
    w.u64(m.seed);
    w.planetKey(m.hubPlanet);
    w.u64(m.serverTimeMs);
    w.f64(m.worldClock);
    return w.take();
}

bool decodeWelcome(const uint8_t* data, size_t len, WelcomeMsg& out) {
    ByteReader r(data, len);
    out.playerId = r.u64();
    out.seed = r.u64();
    out.hubPlanet = r.planetKey();
    out.serverTimeMs = r.u64();
    out.worldClock = r.f64();
    return r.done();
}

void encodePlayerStateInto(const RemotePlayerState& m, std::vector<uint8_t>& out) {
    ByteWriter w(out);
    w.u64(m.id);
    const size_t nameLen = strnlen(m.name, sizeof(m.name));
    w.str(m.name, nameLen, kMaxPlayerNameLen);
    w.zoneKey(m.zone);
    w.bool8(m.onFoot);
    w.vec3(m.posKm);
    w.quat(m.rot);
    w.vec3(m.velKmS);
    w.f32(m.thrust);
    w.f32(m.gear);
    w.f32(m.walked);
    w.u8(m.avatarVariant);
    w.bool8(m.shipHere);
    w.vec3(m.shipKm);
    w.quat(m.shipRot);
    w.u8(m.shipDesign);
    for (float leg : m.legM) {
        const double step = std::isfinite(leg) ? std::round((double(leg) - kLegShortestM) / kLegStepM) : 0.0;
        w.u8(uint8_t(std::clamp(step, 0.0, 255.0)));
    }
    w.u64(m.serverTimeMs);
}

std::vector<uint8_t> encodePlayerState(const RemotePlayerState& m) {
    std::vector<uint8_t> out;
    encodePlayerStateInto(m, out);
    return out;
}

bool decodePlayerState(const uint8_t* data, size_t len, RemotePlayerState& out) {
    ByteReader r(data, len);
    out = RemotePlayerState{};
    out.id = r.u64();
    const std::string name = r.str(kMaxPlayerNameLen);
    std::memset(out.name, 0, sizeof(out.name));
    const size_t copyLen = std::min(name.size(), sizeof(out.name) - 1);
    std::memcpy(out.name, name.data(), copyLen);
    out.zone = r.zoneKey();
    out.onFoot = r.bool8();
    out.posKm = r.vec3();
    out.rot = r.quat();
    out.velKmS = r.vec3();
    out.thrust = r.f32();
    out.gear = r.f32();
    out.walked = r.f32();
    out.avatarVariant = r.u8();
    out.shipHere = r.bool8();
    out.shipKm = r.vec3();
    out.shipRot = r.quat();
    out.shipDesign = r.u8();
    for (float& leg : out.legM) leg = float(kLegShortestM + kLegStepM * r.u8());
    out.serverTimeMs = r.u64();
    return r.done();
}

std::vector<uint8_t> encodePlayerLeft(const PlayerLeftMsg& m) {
    ByteWriter w;
    w.u64(m.playerId);
    return w.take();
}

bool decodePlayerLeft(const uint8_t* data, size_t len, PlayerLeftMsg& out) {
    ByteReader r(data, len);
    out.playerId = r.u64();
    return r.done();
}

std::vector<uint8_t> encodeChatSend(const ChatSendMsg& m) {
    ByteWriter w;
    w.bool8(m.global);
    w.zoneKey(m.zone);
    w.str(m.text, kMaxChatLen);
    return w.take();
}

bool decodeChatSend(const uint8_t* data, size_t len, ChatSendMsg& out) {
    ByteReader r(data, len);
    out.global = r.bool8();
    out.zone = r.zoneKey();
    out.text = r.str(kMaxChatLen);
    return r.done();
}

std::vector<uint8_t> encodeGateEvent(const GateEventMsg& m) {
    ByteWriter w;
    w.planetKey(m.from);
    w.planetKey(m.to);
    w.u8(uint8_t(m.kind));
    w.u8(m.locks);
    return w.take();
}

bool decodeGateEvent(const uint8_t* data, size_t len, GateEventMsg& out) {
    ByteReader r(data, len);
    out.from = r.planetKey();
    out.to = r.planetKey();
    const uint8_t kind = r.u8();
    out.locks = r.u8();
    if (kind > uint8_t(GateEventKind::Close) || out.locks > 7) return false;
    out.kind = GateEventKind(kind);
    return r.done();
}

std::vector<uint8_t> encodeChatRecv(const ChatMessage& m) {
    ByteWriter w;
    w.u64(m.senderId);
    w.str(m.senderName, kMaxPlayerNameLen);
    w.bool8(m.global);
    w.zoneKey(m.zone);
    w.str(m.text, kMaxChatLen);
    w.u64(m.timestampMs);
    return w.take();
}

bool decodeChatRecv(const uint8_t* data, size_t len, ChatMessage& out) {
    ByteReader r(data, len);
    out.senderId = r.u64();
    out.senderName = r.str(kMaxPlayerNameLen);
    out.global = r.bool8();
    out.zone = r.zoneKey();
    out.text = r.str(kMaxChatLen);
    out.timestampMs = r.u64();
    return r.done();
}

std::vector<uint8_t> encodeSubscribePlanet(const SubscribePlanetMsg& m) {
    ByteWriter w;
    w.planetKey(m.planet);
    return w.take();
}

bool decodeSubscribePlanet(const uint8_t* data, size_t len, SubscribePlanetMsg& out) {
    ByteReader r(data, len);
    out.planet = r.planetKey();
    return r.done();
}

std::vector<uint8_t> encodePlanetSnapshot(const PlanetSnapshotMsg& m) {
    ByteWriter w;
    w.planetKey(m.planet);
    w.bool8(m.hasDiscovery);
    if (m.hasDiscovery) w.discovery(m.discovery);
    const uint32_t parcelCount = uint32_t(std::min(m.parcels.size(), kMaxRecordsPerMessage));
    w.u32(parcelCount);
    for (uint32_t i = 0; i < parcelCount; ++i) w.parcel(m.parcels[i]);
    const uint32_t structCount = uint32_t(std::min(m.structures.size(), kMaxRecordsPerMessage));
    w.u32(structCount);
    for (uint32_t i = 0; i < structCount; ++i) w.structure(m.structures[i]);
    return w.take();
}

bool decodePlanetSnapshot(const uint8_t* data, size_t len, PlanetSnapshotMsg& out) {
    ByteReader r(data, len);
    out = PlanetSnapshotMsg{};
    out.planet = r.planetKey();
    out.hasDiscovery = r.bool8();
    if (out.hasDiscovery) out.discovery = r.discovery();
    const uint32_t parcelCount = r.u32();
    if (!r.ok() || parcelCount > kMaxRecordsPerMessage) return false;
    out.parcels.reserve(parcelCount);
    for (uint32_t i = 0; i < parcelCount; ++i) {
        out.parcels.push_back(r.parcel());
        if (!r.ok()) return false;
    }
    const uint32_t structCount = r.u32();
    if (!r.ok() || structCount > kMaxRecordsPerMessage) return false;
    out.structures.reserve(structCount);
    for (uint32_t i = 0; i < structCount; ++i) {
        out.structures.push_back(r.structure());
        if (!r.ok()) return false;
    }
    return r.done();
}

std::vector<uint8_t> encodeClaimPlanet(const ClaimPlanetMsg& m) {
    ByteWriter w;
    w.u32(m.requestId);
    w.planetKey(m.planet);
    w.str(m.customName, kMaxTitleLen);
    return w.take();
}

bool decodeClaimPlanet(const uint8_t* data, size_t len, ClaimPlanetMsg& out) {
    ByteReader r(data, len);
    out.requestId = r.u32();
    out.planet = r.planetKey();
    out.customName = r.str(kMaxTitleLen);
    return r.done();
}

std::vector<uint8_t> encodePublishScan(const PublishScanMsg& m) {
    ByteWriter w;
    w.u32(m.requestId);
    w.planetKey(m.planet);
    return w.take();
}

bool decodePublishScan(const uint8_t* data, size_t len, PublishScanMsg& out) {
    ByteReader r(data, len);
    out.requestId = r.u32();
    out.planet = r.planetKey();
    return r.done();
}

std::vector<uint8_t> encodeClaimParcel(const ClaimParcelMsg& m) {
    ByteWriter w;
    w.u32(m.requestId);
    w.planetKey(m.planet);
    w.str(m.title, kMaxTitleLen);
    w.vec3(m.anchorDir);
    w.f64(m.anchorHeightKm);
    w.f32(m.radiusM);
    w.u32(m.flags);
    w.u8(m.style);
    return w.take();
}

bool decodeClaimParcel(const uint8_t* data, size_t len, ClaimParcelMsg& out) {
    ByteReader r(data, len);
    out.requestId = r.u32();
    out.planet = r.planetKey();
    out.title = r.str(kMaxTitleLen);
    out.anchorDir = r.vec3();
    out.anchorHeightKm = r.f64();
    out.radiusM = r.f32();
    out.flags = r.u32();
    out.style = r.u8();
    if (!build::isValidOutpostStyle(out.style)) return false;
    return r.done();
}

std::vector<uint8_t> encodeSetParcelStyle(const SetParcelStyleMsg& m) {
    ByteWriter w;
    w.u32(m.requestId);
    w.planetKey(m.planet);
    w.u64(m.parcelId);
    w.u8(m.style);
    return w.take();
}

bool decodeSetParcelStyle(const uint8_t* data, size_t len, SetParcelStyleMsg& out) {
    ByteReader r(data, len);
    out.requestId = r.u32();
    out.planet = r.planetKey();
    out.parcelId = r.u64();
    out.style = r.u8();
    if (!build::isValidOutpostStyle(out.style)) return false;
    return r.done();
}

std::vector<uint8_t> encodePlaceStructure(const PlaceStructureMsg& m) {
    ByteWriter w;
    w.u32(m.requestId);
    w.planetKey(m.planet);
    w.structure(m.structure);
    return w.take();
}

bool decodePlaceStructure(const uint8_t* data, size_t len, PlaceStructureMsg& out) {
    ByteReader r(data, len);
    out.requestId = r.u32();
    out.planet = r.planetKey();
    out.structure = r.structure();
    return r.done();
}

std::vector<uint8_t> encodeRemoveStructure(const RemoveStructureMsg& m) {
    ByteWriter w;
    w.u32(m.requestId);
    w.planetKey(m.planet);
    w.u64(m.structureId);
    return w.take();
}

bool decodeRemoveStructure(const uint8_t* data, size_t len, RemoveStructureMsg& out) {
    ByteReader r(data, len);
    out.requestId = r.u32();
    out.planet = r.planetKey();
    out.structureId = r.u64();
    return r.done();
}

std::vector<uint8_t> encodeDeltaBroadcast(const DeltaBroadcastMsg& m) {
    ByteWriter w;
    w.planetKey(m.planet);
    w.u8(uint8_t(m.kind));
    switch (m.kind) {
        case DeltaKind::DiscoveryAdded: w.discovery(m.discovery); break;
        case DeltaKind::ParcelAdded: w.parcel(m.parcel); break;
        case DeltaKind::StructureAdded: w.structure(m.structure); break;
        case DeltaKind::StructureRemoved: w.u64(m.removedStructureId); break;
        case DeltaKind::ParcelStyleUpdated:
            w.u64(m.styledParcelId);
            w.u8(m.parcelStyle);
            break;
    }
    return w.take();
}

bool decodeDeltaBroadcast(const uint8_t* data, size_t len, DeltaBroadcastMsg& out) {
    ByteReader r(data, len);
    out = DeltaBroadcastMsg{};
    out.planet = r.planetKey();
    const uint8_t rawKind = r.u8();
    if (!r.ok() || rawKind < uint8_t(DeltaKind::DiscoveryAdded) || rawKind > uint8_t(DeltaKind::ParcelStyleUpdated)) return false;
    out.kind = DeltaKind(rawKind);
    switch (out.kind) {
        case DeltaKind::DiscoveryAdded: out.discovery = r.discovery(); break;
        case DeltaKind::ParcelAdded: out.parcel = r.parcel(); break;
        case DeltaKind::StructureAdded: out.structure = r.structure(); break;
        case DeltaKind::StructureRemoved: out.removedStructureId = r.u64(); break;
        case DeltaKind::ParcelStyleUpdated:
            out.styledParcelId = r.u64();
            out.parcelStyle = r.u8();
            if (!build::isValidOutpostStyle(out.parcelStyle)) return false;
            break;
    }
    return r.done();
}

std::vector<uint8_t> encodeActionResult(const ActionResultMsg& m) {
    ByteWriter w;
    w.u32(m.requestId);
    w.u16(uint16_t(m.error));
    w.u64(m.createdId);
    w.str(m.message, kMaxStringBytes);
    return w.take();
}

bool decodeActionResult(const uint8_t* data, size_t len, ActionResultMsg& out) {
    ByteReader r(data, len);
    out.requestId = r.u32();
    const uint16_t err = r.u16();
    if (err > uint16_t(ActionError::InternalError)) return false;
    out.error = ActionError(err);
    out.createdId = r.u64();
    out.message = r.str(kMaxStringBytes);
    return r.done();
}

std::vector<uint8_t> encodeDirectoryRequest(const DirectoryRequestMsg& m) {
    ByteWriter w;
    w.u32(m.maxEntries);
    return w.take();
}

bool decodeDirectoryRequest(const uint8_t* data, size_t len, DirectoryRequestMsg& out) {
    ByteReader r(data, len);
    out.maxEntries = r.u32();
    return r.done();
}

std::vector<uint8_t> encodeDirectoryResponse(const DirectoryResponseMsg& m) {
    ByteWriter w;
    const uint32_t count = uint32_t(std::min(m.entries.size(), kMaxRecordsPerMessage));
    w.u32(count);
    for (uint32_t i = 0; i < count; ++i) w.beacon(m.entries[i]);
    return w.take();
}

bool decodeDirectoryResponse(const uint8_t* data, size_t len, DirectoryResponseMsg& out) {
    ByteReader r(data, len);
    out.entries.clear();
    const uint32_t count = r.u32();
    if (!r.ok() || count > kMaxRecordsPerMessage) return false;
    out.entries.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        out.entries.push_back(r.beacon());
        if (!r.ok()) return false;
    }
    return r.done();
}

std::vector<uint8_t> encodeWorldUpdate(const WorldUpdateMsg& m) {
    ByteWriter w;
    const uint32_t gates = uint32_t(std::min(m.gates.size(), kWorldUpdateRecords));
    w.u32(gates);
    for (uint32_t i = 0; i < gates; ++i) w.gate(m.gates[i]);
    const uint32_t taken = uint32_t(std::min(m.taken.size(), kWorldUpdateRecords));
    w.u32(taken);
    for (uint32_t i = 0; i < taken; ++i) w.taken(m.taken[i]);
    return w.take();
}

bool decodeWorldUpdate(const uint8_t* data, size_t len, WorldUpdateMsg& out) {
    ByteReader r(data, len);
    out = WorldUpdateMsg{};
    const uint32_t gates = r.u32();
    if (!r.ok() || gates > kWorldUpdateRecords) return false;
    for (uint32_t i = 0; i < gates; ++i) {
        out.gates.push_back(r.gate());
        if (!r.ok()) return false;
    }
    const uint32_t taken = r.u32();
    if (!r.ok() || taken > kWorldUpdateRecords) return false;
    for (uint32_t i = 0; i < taken; ++i) {
        out.taken.push_back(r.taken());
        if (!r.ok()) return false;
    }
    return r.done();
}

std::vector<uint8_t> encodeInstallCore(const InstallCoreMsg& m) {
    ByteWriter w;
    w.u32(m.requestId);
    w.planetKey(m.gate);
    return w.take();
}

bool decodeInstallCore(const uint8_t* data, size_t len, InstallCoreMsg& out) {
    ByteReader r(data, len);
    out.requestId = r.u32();
    out.gate = r.planetKey();
    return r.done();
}

std::vector<uint8_t> encodeTakeResource(const TakeResourceMsg& m) {
    ByteWriter w;
    w.u32(m.requestId);
    w.planetKey(m.planet);
    w.u32(m.resource);
    return w.take();
}

bool decodeTakeResource(const uint8_t* data, size_t len, TakeResourceMsg& out) {
    ByteReader r(data, len);
    out.requestId = r.u32();
    out.planet = r.planetKey();
    out.resource = r.u32();
    return r.done();
}

std::vector<uint8_t> encodeLeaderboardRequest(const LeaderboardRequestMsg& m) {
    ByteWriter w;
    w.u32(m.maxEntries);
    return w.take();
}

bool decodeLeaderboardRequest(const uint8_t* data, size_t len, LeaderboardRequestMsg& out) {
    ByteReader r(data, len);
    out.maxEntries = r.u32();
    return r.done();
}

std::vector<uint8_t> encodeLeaderboardResponse(const LeaderboardResponseMsg& m) {
    ByteWriter w;
    const uint32_t count = uint32_t(std::min(m.rows.size(), kMaxRecordsPerMessage));
    w.u32(count);
    for (uint32_t i = 0; i < count; ++i) {
        w.str(m.rows[i].name, kMaxPlayerNameLen);
        w.u32(m.rows[i].worlds);
        w.u32(m.rows[i].gates);
    }
    return w.take();
}

bool decodeLeaderboardResponse(const uint8_t* data, size_t len, LeaderboardResponseMsg& out) {
    ByteReader r(data, len);
    out.rows.clear();
    const uint32_t count = r.u32();
    if (!r.ok() || count > kMaxRecordsPerMessage) return false;
    for (uint32_t i = 0; i < count; ++i) {
        DiscovererRecord row;
        row.name = r.str(kMaxPlayerNameLen);
        row.worlds = r.u32();
        row.gates = r.u32();
        if (!r.ok()) return false;
        out.rows.push_back(std::move(row));
    }
    return r.done();
}

std::vector<uint8_t> encodeMarketQuery(const MarketQueryMsg& m) {
    ByteWriter w;
    w.planetKey(m.planet);
    return w.take();
}

bool decodeMarketQuery(const uint8_t* data, size_t len, MarketQueryMsg& out) {
    ByteReader r(data, len);
    out.planet = r.planetKey();
    return r.done();
}

std::vector<uint8_t> encodeMarketSnapshot(const MarketSnapshotMsg& m) {
    ByteWriter w;
    w.planetKey(m.planet);
    w.u8(m.profile);
    w.i32(m.outpostModules);
    w.str(m.marketName, kMaxTitleLen);
    w.u64(m.updatedAt);
    const uint32_t count = uint32_t(std::min(m.items.size(), size_t(kCommodityCount)));
    w.u32(count);
    for (uint32_t i = 0; i < count; ++i) {
        const MarketItemWire& it = m.items[i];
        w.u8(it.commodityId);
        w.i32(it.stock);
        w.i32(it.targetStock);
        w.f64(it.priceFactor);
    }
    return w.take();
}

bool decodeMarketSnapshot(const uint8_t* data, size_t len, MarketSnapshotMsg& out) {
    ByteReader r(data, len);
    out = MarketSnapshotMsg{};
    out.planet = r.planetKey();
    out.profile = r.u8();
    out.outpostModules = r.i32();
    out.marketName = r.str(kMaxTitleLen);
    out.updatedAt = r.u64();
    const uint32_t count = r.u32();
    if (!r.ok() || !isValidMarketProfile(out.profile) || out.outpostModules < 0 || count > uint32_t(kCommodityCount)) {
        return false;
    }
    out.items.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        MarketItemWire it;
        it.commodityId = r.u8();
        it.stock = r.i32();
        it.targetStock = r.i32();
        it.priceFactor = r.f64();
        if (!r.ok() || !isValidCommodityId(it.commodityId) || it.stock < 0 || it.targetStock < 0 ||
            it.priceFactor < kMinPriceFactor || it.priceFactor > kMaxPriceFactor) {
            return false;
        }
        out.items.push_back(it);
    }
    return r.done();
}

std::vector<uint8_t> encodeMarketTrade(const MarketTradeMsg& m) {
    ByteWriter w;
    w.u32(m.requestId);
    w.planetKey(m.planet);
    w.u8(m.commodityId);
    w.i32(m.quantity);
    w.bool8(m.isBuy);
    return w.take();
}

bool decodeMarketTrade(const uint8_t* data, size_t len, MarketTradeMsg& out) {
    ByteReader r(data, len);
    out = MarketTradeMsg{};
    out.requestId = r.u32();
    out.planet = r.planetKey();
    out.commodityId = r.u8();
    out.quantity = r.i32();
    out.isBuy = r.bool8();
    return r.done();
}

std::vector<uint8_t> encodeMarketUpdate(const MarketUpdateMsg& m) {
    ByteWriter w;
    w.planetKey(m.planet);
    w.u8(m.commodityId);
    w.i32(m.stock);
    w.i32(m.targetStock);
    w.f64(m.priceFactor);
    w.u64(m.updatedAt);
    w.str(m.traderName, kMaxPlayerNameLen);
    return w.take();
}

bool decodeMarketUpdate(const uint8_t* data, size_t len, MarketUpdateMsg& out) {
    ByteReader r(data, len);
    out = MarketUpdateMsg{};
    out.planet = r.planetKey();
    out.commodityId = r.u8();
    out.stock = r.i32();
    out.targetStock = r.i32();
    out.priceFactor = r.f64();
    out.updatedAt = r.u64();
    out.traderName = r.str(kMaxPlayerNameLen);
    if (!r.ok() || !isValidCommodityId(out.commodityId) || out.stock < 0 || out.targetStock < 0 ||
        out.priceFactor < kMinPriceFactor || out.priceFactor > kMaxPriceFactor) {
        return false;
    }
    return r.done();
}

}  // namespace wx::net
