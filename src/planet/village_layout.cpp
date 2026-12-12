#include "planet/village_layout.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace wx {

namespace {

struct Polyline {
    std::vector<double> x, z;
    double halfWidth = 2.0;
};

double segmentDistance(double px, double pz, double ax, double az, double bx, double bz) {
    const double dx = bx - ax, dz = bz - az, len2 = dx * dx + dz * dz;
    const double t = len2 > 1e-12 ? std::clamp(((px - ax) * dx + (pz - az) * dz) / len2, 0.0, 1.0) : 0.0;
    return std::hypot(px - ax - dx * t, pz - az - dz * t);
}

// Distance from a point to the middle of a polyline.
double polylineDistance(const Polyline& p, double x, double z, size_t from = 0) {
    double best = 1e30;
    for (size_t i = from; i + 1 < p.x.size(); ++i) best = std::min(best, segmentDistance(x, z, p.x[i], p.z[i], p.x[i + 1], p.z[i + 1]));
    return best;
}

// Whether two turned rectangles overlap, each grown by `margin` (separating axes).
bool overlap(const Building& a, const Building& b, double margin) {
    const double dx = double(b.x - a.x), dz = double(b.z - a.z);
    const double ra = std::hypot(double(a.halfW), double(a.halfD)), rb = std::hypot(double(b.halfW), double(b.halfD));
    if (dx * dx + dz * dz > (ra + rb + 2 * margin) * (ra + rb + 2 * margin)) return false;
    const double ca = std::cos(double(a.yaw)), sa = std::sin(double(a.yaw)), cb = std::cos(double(b.yaw)), sb = std::sin(double(b.yaw));
    const double axes[4][2] = {{ca, sa}, {-sa, ca}, {cb, sb}, {-sb, cb}};
    for (const auto& ax : axes) {
        const double pa = (double(a.halfW) + margin) * std::fabs(ca * ax[0] + sa * ax[1]) + (double(a.halfD) + margin) * std::fabs(-sa * ax[0] + ca * ax[1]);
        const double pb = (double(b.halfW) + margin) * std::fabs(cb * ax[0] + sb * ax[1]) + (double(b.halfD) + margin) * std::fabs(-sb * ax[0] + cb * ax[1]);
        if (std::fabs(dx * ax[0] + dz * ax[1]) > pa + pb) return false;
    }
    return true;
}

}  // namespace

double laneDistance(const Lane& lane, double x, double z) {
    return segmentDistance(x, z, lane.ax, lane.az, lane.bx, lane.bz) - double(lane.halfWidth);
}

void layOutVillage(Site& site, const SiteShape& shape, bool metro) {
    Rng rng(hashCombine(shape.seed, 0x56494C4Cull /* "VILL" */));
    const SettlementKind kind = shape.kind;
    const bool town = kind >= SettlementKind::Town, hamlet = kind == SettlementKind::Hamlet;
    const bool ruins = site.state == SettlementState::Ruins;
    const CivilizationEra era = site.era;
    const double R = double(site.cityRadius);
    // The older peoples never laid out blocks: their towns grew along the lanes to the last house. A
    // later town has such a core in the middle of its newer quarters, into which its lanes run on.
    const bool grown = town && era <= CivilizationEra::Medieval;
    const double coreR = grown ? R * 0.92 : town ? R * 0.55 : R;
    site.organicRadius = float(town && !grown ? coreR : R * 1.3);
    const double squareR = hamlet ? 0.0 : town ? rng.range(18.0, 26.0) : rng.range(10.0, 15.0);
    const double mainHalf = roadHalfWidthM(kind), laneHalf = town ? 2.3 : 1.7;
    const uint32_t seed = groundSeed(shape.seed);

    // The roads out, winding as the far fields show them, and on to the edge of the fields.
    std::vector<float> exits = shape.exits;
    if (exits.empty()) {
        const double a = rng.range(-kPi, kPi);
        exits = {float(a), float(a + kPi + rng.range(-0.5, 0.5))};
    }
    std::vector<Polyline> lines;
    const double reach = R * 1.3;
    for (size_t k = 0; k < exits.size(); ++k) {
        const double c = std::cos(double(exits[k])), s = std::sin(double(exits[k]));
        Polyline p;
        p.halfWidth = mainHalf;
        for (double t = squareR * 0.6; t <= reach + 1e-6; t += 8.0) {
            const double off = roadOffsetM(seed, int(k), t);
            p.x.push_back(t * c - s * off);
            p.z.push_back(t * s + c * off);
        }
        lines.push_back(std::move(p));
    }

    // Streets from the square into the widest gaps between the roads, so that the houses grow all
    // round it and not only on the side the roads leave from.
    if (!hamlet) {
        std::vector<double> ways(exits.begin(), exits.end());
        const double widest = town ? 1.25 : 2.0;
        while (ways.size() < 8) {
            std::sort(ways.begin(), ways.end());
            double gap = 0, from = 0;
            for (size_t i = 0; i < ways.size(); ++i) {
                const double next = i + 1 < ways.size() ? ways[i + 1] : ways[0] + 2 * kPi;
                if (next - ways[i] > gap) gap = next - ways[i], from = ways[i];
            }
            if (gap < widest) break;
            double heading = from + gap * rng.range(0.4, 0.6);
            ways.push_back(heading > kPi ? heading - 2 * kPi : heading);
            Polyline p;
            p.halfWidth = laneHalf;
            double x = squareR * 0.6 * std::cos(heading), z = squareR * 0.6 * std::sin(heading);
            const double longest = grown ? R * rng.range(0.7, 0.98) : town ? R * rng.range(0.6, 0.9) : coreR * rng.range(0.45, 0.75);
            for (double walked = 0; walked < longest; walked += 7.0) {
                p.x.push_back(x);
                p.z.push_back(z);
                heading += std::clamp(std::remainder(ways.back() - heading, 2 * kPi) * 0.15, -0.1, 0.1) + rng.range(-0.2, 0.2);
                x += 7.0 * std::cos(heading);
                z += 7.0 * std::sin(heading);
            }
            if (p.x.size() >= 3) lines.push_back(std::move(p));
        }
    }
    const size_t roads = lines.size();

    // Lanes branching off the roads and off each other, wandering, ending where they meet another.
    const int branches = hamlet ? rng.rangeInt(0, 1) : grown ? 34 + rng.rangeInt(0, 8) : town ? 18 + rng.rangeInt(0, 6) : 3 + rng.rangeInt(0, 3);
    for (int b = 0, tries = 0; b < branches && tries < branches * 8; ++tries) {
        const size_t parent = (lines.size() > roads && rng.uniform() < 0.35) ? roads + size_t(rng.uniform() * double(lines.size() - roads)) : size_t(rng.uniform() * double(roads));
        const Polyline& from = lines[std::min(parent, lines.size() - 1)];
        if (from.x.size() < 3) continue;
        const size_t at = 1 + size_t(rng.uniform() * double(from.x.size() - 2));
        const double r0 = std::hypot(from.x[at], from.z[at]);
        if (r0 < squareR + 10.0 || r0 > coreR * 0.8) continue;
        double heading = std::atan2(from.z[at + 1 < from.x.size() ? at + 1 : at] - from.z[at - 1], from.x[at + 1 < from.x.size() ? at + 1 : at] - from.x[at - 1]);
        heading += (rng.uniform() < 0.5 ? -1.0 : 1.0) * (kPi / 2 + rng.range(-0.45, 0.45));
        Polyline lane;
        lane.halfWidth = laneHalf;
        double x = from.x[at], z = from.z[at];
        lane.x.push_back(x);
        lane.z.push_back(z);
        const double longest = rng.range(40.0, std::max(60.0, coreR * (grown ? 0.5 : 0.75)));
        double walked = 0;
        while (walked < longest) {
            heading += rng.range(-0.22, 0.22);
            x += 7.0 * std::cos(heading);
            z += 7.0 * std::sin(heading);
            walked += 7.0;
            if (std::hypot(x, z) > coreR * (town && !grown ? 1.35 : 0.95)) break;
            lane.x.push_back(x);
            lane.z.push_back(z);
            // It ends where it meets another lane (a T junction), once clear of its own parent.
            bool met = false;
            for (size_t o = 0; o < lines.size() && !met; ++o)
                if (o != parent || walked > 20.0) met = polylineDistance(lines[o], x, z) < lines[o].halfWidth + laneHalf + 3.0 && walked > 12.0;
            if (met) break;
        }
        if (walked < 20.0 || lane.x.size() < 3) continue;
        lines.push_back(std::move(lane));
        ++b;
    }

    // The square, then every lane as stretches.
    if (squareR > 0) site.lanes.push_back({0.0f, 0.0f, 0.0f, 0.0f, float(squareR)});
    for (const Polyline& p : lines)
        for (size_t i = 0; i + 1 < p.x.size(); ++i) site.lanes.push_back({float(p.x[i]), float(p.z[i]), float(p.x[i + 1]), float(p.z[i + 1]), float(p.halfWidth)});

    // The houses: along both sides of each road and lane, facing it, with gardens between them.
    const double grow = town ? 1.3 : 1.0, lower = town ? 0.8 : 0.62;
    const double lobeA = double(site.lobeA), lobeB = double(site.lobeB);
    auto outline = [&](double x, double z) {
        const double a = std::atan2(z, x);
        return std::min(R * 0.97, R * 1.12 * (0.78 + 0.14 * std::sin(3 * a + lobeA) + 0.08 * std::sin(5 * a + lobeB)));
    };
    const size_t firstHouse = site.buildings.size();
    auto clear = [&](const Building& b, double margin) {
        const double r = std::hypot(double(b.x), double(b.z));
        if (r + std::hypot(double(b.halfW), double(b.halfD)) > outline(b.x, b.z) + 6.0) return false;
        if (town && !grown && r > organicEdgeM(site, std::atan2(double(b.z), double(b.x))) + 10.0) return false;
        for (size_t i = firstHouse; i < site.buildings.size(); ++i)
            if (overlap(b, site.buildings[i], margin)) return false;
        // Off every lane: its corners and the middles of its sides.
        const double c = std::cos(double(b.yaw)), s = std::sin(double(b.yaw));
        for (int iu = -1; iu <= 1; ++iu)
            for (int iv = -1; iv <= 1; ++iv) {
                const double u = iu * double(b.halfW), v = iv * double(b.halfD);
                const double px = b.x + u * c - v * s, pz = b.z + u * s + v * c;
                for (const Lane& lane : site.lanes)
                    if (laneDistance(lane, px, pz) < 0.5) return false;
            }
        return true;
    };
    auto house = [&](double x, double z, double focal) {
        Building b{};
        const double r = std::hypot(x, z);
        const double central = std::exp(-r / std::max(160.0, R * 0.30)), u = rng.uniform();
        b.style = uint8_t(rng.rangeInt(0, 3));
        b.seed = rng.next32();
        double hw, hd, h;
        switch (era) {
        case CivilizationEra::Prehistoric:
            hw = hd = rng.range(3.4, 5.6) * (focal > 0 ? 1.45 : 1.0);
            h = (5.2 + 5.6 * u) * (focal > 0 ? 1.3 : 1.0);
            break;
        case CivilizationEra::Medieval:
            hw = focal > 0 ? rng.range(8.0, 11.0) : rng.range(4.5, 7.5);
            hd = focal > 0 ? rng.range(5.5, 8.0) : rng.range(3.8, 6.0);
            h = focal > 0 ? 28.0 + 38.0 * u * (metro ? 1.15 : 0.85) : 7.5 + 11.5 * u + 8.0 * central;
            break;
        case CivilizationEra::Industrial:
            hw = focal > 0 ? rng.range(9.0, 13.0) : rng.range(5.5, 9.0);
            hd = focal > 0 ? rng.range(7.0, 10.0) : rng.range(4.5, 7.0);
            h = 12.0 + 22.0 * u + (focal > 0 ? 20.0 : 16.0 * central);
            break;
        default:
            hw = focal > 0 ? rng.range(9.0, 13.0) : rng.range(6.0, 10.0);
            hd = focal > 0 ? rng.range(8.0, 10.0) : rng.range(5.0, 8.0);
            h = 9.0 + 22.0 * u + 52.0 * central * u * u + (focal > 0 ? 12.0 : 0.0);
            break;
        }
        // Castles, churches, domed halls, gas holders and rings of stones stand alone on the square;
        // along the lanes there are houses.
        if (era != CivilizationEra::SciFi) {
            if (focal <= 0) b.style = uint8_t(rng.uniform() < 0.75 ? 0 : 1);
            else if (era == CivilizationEra::Medieval) b.style = uint8_t(town && rng.uniform() < 0.4 ? 2 : 3);
        }
        if (era == CivilizationEra::Medieval && focal > 0 && b.style == 3) {
            // A church is long and narrow, its front on the square.
            hw *= 0.85;
            hd *= 2.15;
        }
        b.halfW = float(hw * grow);
        b.halfD = float(hd * grow);
        b.height = float(h * lower * (ruins ? rng.range(0.4, 0.7) : 1.0));
        b.x = float(x);
        b.z = float(z);
        return b;
    };
    auto keep = [&](const Building& b) {
        if (ruins && rng.uniform() > 0.46) return;
        site.buildings.push_back(b);
    };

    // A hall, a church or a great hut on the square, facing its middle.
    if (squareR > 0) {
        for (int tries = 0; tries < 24; ++tries) {
            const double a = rng.range(-kPi, kPi);
            Building b = house(0, 0, 1.0);
            const double r = squareR + double(b.halfD) + 2.0;
            b.x = float(r * std::cos(a));
            b.z = float(r * std::sin(a));
            b.yaw = float(std::atan2(std::cos(a), -std::sin(a)));   // its front (+z) towards the middle
            if (clear(b, 2.0)) {
                keep(b);
                break;
            }
        }
    }
    const double gardens = hamlet ? 0.35 : town ? 0.08 : 0.22;
    for (const Polyline& p : lines) {
        // Lengths along the line, to walk it by the metre.
        std::vector<double> at(p.x.size(), 0.0);
        for (size_t i = 1; i < p.x.size(); ++i) at[i] = at[i - 1] + std::hypot(p.x[i] - p.x[i - 1], p.z[i] - p.z[i - 1]);
        if (at.size() < 2) continue;
        for (double side : {-1.0, 1.0}) {
            double s = rng.range(0.0, 6.0);
            size_t seg = 0;
            while (s < at.back()) {
                while (seg + 2 < at.size() && at[seg + 1] < s) ++seg;
                const double len = std::max(at[seg + 1] - at[seg], 1e-6), f = std::clamp((s - at[seg]) / len, 0.0, 1.0);
                const double tx = (p.x[seg + 1] - p.x[seg]) / len, tz = (p.z[seg + 1] - p.z[seg]) / len;
                const double px = p.x[seg] + (p.x[seg + 1] - p.x[seg]) * f, pz = p.z[seg] + (p.z[seg + 1] - p.z[seg]) * f;
                if (std::hypot(px, pz) > outline(px, pz) || (town && !grown && std::hypot(px, pz) > organicEdgeM(site, std::atan2(pz, px)))) {
                    s += 6.0;
                    continue;
                }
                // More room between the houses of a grown town towards its last lanes.
                if (rng.uniform() < gardens + (grown ? 0.25 * smoothstep(0.45, 0.95, std::hypot(px, pz) / R) : 0.0)) {
                    s += rng.range(6.0, 16.0);
                    continue;
                }
                Building b = house(0, 0, 0.0);
                // To the left of the way (nx, nz), times the side; its front faces the lane.
                const double nx = -tz * side, nz = tx * side;
                const double setback = p.halfWidth + (town ? rng.range(0.4, 1.4) : rng.range(0.8, 3.2)) + double(b.halfD);
                b.x = float(px + nx * setback);
                b.z = float(pz + nz * setback);
                b.yaw = float(std::atan2(nx, -nz) + rng.range(-0.12, 0.12));
                if (clear(b, town ? 0.6 : 1.2)) {
                    keep(b);
                    s += 2.0 * double(b.halfW) + (town ? rng.range(0.5, 2.0) : rng.range(1.5, 5.5));
                    // A second row behind it, in a town and near a village's middle.
                    if (town || (std::hypot(px, pz) < R * 0.5 && rng.uniform() < 0.35)) {
                        Building back = house(0, 0, 0.0);
                        const double behind = setback + double(b.halfD) + double(back.halfD) + rng.range(1.5, 4.0);
                        back.x = float(px + nx * behind);
                        back.z = float(pz + nz * behind);
                        back.yaw = b.yaw + float(rng.range(-0.15, 0.15));
                        if (clear(back, town ? 0.8 : 1.4)) keep(back);
                    }
                } else {
                    s += 3.0;
                }
            }
        }
    }
}

bool laneStretch(const Site& site, Rng& rng, float& ax, float& az, float& bx, float& bz) {
    const std::vector<Lane>& lanes = site.lanes;
    if (lanes.empty()) return false;
    for (int tries = 0; tries < 24; ++tries) {
        size_t i = size_t(rng.uniform() * double(lanes.size()));
        if (lanes[i].ax == lanes[i].bx && lanes[i].az == lanes[i].bz) continue;   // the square
        const double half = double(lanes[i].halfWidth);
        size_t j = i;
        // On along the same line while the chord stays on the lane.
        while (j + 1 < lanes.size() && lanes[j + 1].ax == lanes[j].bx && lanes[j + 1].az == lanes[j].bz) {
            const double x0 = lanes[i].ax, z0 = lanes[i].az, x1 = lanes[j + 1].bx, z1 = lanes[j + 1].bz;
            if (std::hypot(x1 - x0, z1 - z0) > 60.0) break;
            bool straight = true;
            for (size_t k = i; k <= j + 1 && straight; ++k) straight = segmentDistance(lanes[k].bx, lanes[k].bz, x0, z0, x1, z1) < half * 0.6;
            if (!straight) break;
            ++j;
        }
        ax = lanes[i].ax;
        az = lanes[i].az;
        bx = lanes[j].bx;
        bz = lanes[j].bz;
        if (std::hypot(double(bx - ax), double(bz - az)) >= 12.0) return true;
    }
    return false;
}

}  // namespace wx
