#include "galaxy/universe.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"

namespace wx {

namespace {

constexpr double kOccupancy = 0.65;   // share of the cells that hold a galaxy

double roundUpToBrightCell(double v) { return std::ceil(v / kCellSize[kLevels - 1]) * kCellSize[kLevels - 1]; }

void makeDisk(GalaxyParams& p, Rng& rng, double thickness) {
    p.diskDensity = rng.range(0.03, 0.09);
    p.diskScaleLength = p.radius / rng.range(5.5, 8.0);
    p.diskScaleHeight = p.radius * thickness;
}

void makeBulge(GalaxyParams& p, Rng& rng, double sizeLo, double sizeHi) {
    p.bulgeDensity = rng.range(0.05, 0.25);
    p.bulgeScale = p.radius * rng.range(sizeLo, sizeHi);
    p.bulgeFlattening = rng.range(0.5, 0.85);
    p.bulgeElongation = 1.0;
}

std::string spiralStage(double pitchFactor) {
    // Tightly wound arms (large factor) are early types.
    return pitchFactor > 4.6 ? "a" : pitchFactor > 3.2 ? "b" : pitchFactor > 2.5 ? "c" : "d";
}

}  // namespace

size_t GalaxyCellHash::operator()(const GalaxyCell& c) const {
    return size_t(hashCombine(uint64_t(c.x), uint64_t(c.y), uint64_t(c.z)));
}

std::optional<GalaxyDesc> Universe::galaxyAt(const GalaxyCell& cell) const {
    GalaxyDesc d;
    d.cell = cell;
    const bool home = cell == GalaxyCell{0, 0, 0};
    if (home) {
        d.offset = dvec3(0.5, 0.5, 0.5) * kCellLy;
        d.rot = Quat{};
        d.params = Galaxy::homeParams(seed_);
        d.name = "Home galaxy";
        d.classLabel = "Sb";
        return d;
    }
    Rng rng(hashCombine(seed_, uint64_t(cell.x), uint64_t(cell.y), uint64_t(cell.z), 0x47414C58ull));
    if (rng.uniform() >= kOccupancy) return std::nullopt;

    // Kept well inside the cell, so no galaxy ever reaches a neighbouring cell.
    d.offset = dvec3(rng.range(0.2, 0.8), rng.range(0.2, 0.8), rng.range(0.2, 0.8)) * kCellLy;
    dvec3 axis = normalize(dvec3(rng.range(-1, 1), rng.range(-1, 1), rng.range(-1, 1)));
    d.rot = Quat::axisAngle(axis, rng.range(0, 2 * kPi));

    GalaxyParams& p = d.params;
    p = GalaxyParams{};
    p.seed = hashCombine(seed_, uint64_t(cell.x), uint64_t(cell.y), uint64_t(cell.z), 0x53454544ull);
    p.diskDensity = p.bulgeDensity = p.barDensity = 0.0;
    p.arms = 0;
    double kind = rng.uniform();
    if (kind < 0.30) {
        p.type = GalaxyType::Spiral;
        p.radius = rng.range(25000, 90000);
        makeDisk(p, rng, rng.range(0.010, 0.020));
        makeBulge(p, rng, 0.02, 0.06);
        double arms = rng.uniform();
        p.arms = arms < 0.45 ? 2 : arms < 0.60 ? 3 : arms < 0.85 ? 4 : arms < 0.93 ? 5 : 6;
        p.armPitchFactor = 1.0 / std::tan(rng.range(8.0, 24.0) * kPi / 180.0);
        d.classLabel = "S" + spiralStage(p.armPitchFactor);
    } else if (kind < 0.52) {
        p.type = GalaxyType::BarredSpiral;
        p.radius = rng.range(25000, 90000);
        makeDisk(p, rng, rng.range(0.010, 0.020));
        makeBulge(p, rng, 0.015, 0.03);
        p.arms = 2;
        p.armPitchFactor = 1.0 / std::tan(rng.range(10.0, 24.0) * kPi / 180.0);
        p.barDensity = rng.range(0.08, 0.20);
        p.barLength = p.radius * rng.range(0.04, 0.08);
        p.barWidth = p.barLength * rng.range(0.25, 0.4);
        d.classLabel = "SB" + spiralStage(p.armPitchFactor);
    } else if (kind < 0.67) {
        p.type = GalaxyType::Elliptical;
        p.radius = rng.range(15000, 90000);
        p.bulgeDensity = rng.range(0.15, 0.30);
        p.bulgeScale = p.radius / rng.range(8.0, 11.0);
        p.bulgeFlattening = rng.range(0.3, 1.0);
        p.bulgeElongation = rng.range(0.7, 1.0);
        d.classLabel = "E" + std::to_string(int(std::lround(10.0 * (1.0 - p.bulgeFlattening))));
    } else if (kind < 0.77) {
        p.type = GalaxyType::Lenticular;
        p.radius = rng.range(20000, 70000);
        makeDisk(p, rng, rng.range(0.020, 0.035));
        makeBulge(p, rng, 0.05, 0.09);
        d.classLabel = "S0";
    } else if (kind < 0.85) {
        p.type = GalaxyType::Irregular;
        p.radius = rng.range(5000, 20000);
        p.diskDensity = rng.range(0.02, 0.05);
        p.diskScaleLength = p.radius / 4.0;
        p.diskScaleHeight = p.radius * rng.range(0.06, 0.10);
        p.clumpiness = rng.range(0.7, 1.0);
        p.clumpScale = p.radius / rng.range(4.0, 7.0);
        p.centralBlackHole = false;
        d.classLabel = "Irr";
    } else if (kind < 0.88) {
        p.type = GalaxyType::Ring;
        p.radius = rng.range(30000, 80000);
        makeDisk(p, rng, rng.range(0.010, 0.018));
        p.ringRadius = p.radius * rng.range(0.50, 0.70);
        p.ringWidth = p.radius * rng.range(0.05, 0.09);
        makeBulge(p, rng, 0.02, 0.04);
        d.classLabel = "(R)S0";
    } else if (kind < 0.95) {
        p.type = GalaxyType::DwarfElliptical;
        p.radius = rng.range(2000, 8000);
        p.bulgeDensity = rng.range(0.03, 0.10);
        p.bulgeScale = p.radius / rng.range(6.0, 9.0);
        p.bulgeFlattening = rng.range(0.5, 1.0);
        p.bulgeElongation = rng.range(0.8, 1.0);
        d.classLabel = "dE";
    } else {
        p.type = GalaxyType::DwarfIrregular;
        p.radius = rng.range(1500, 6000);
        p.diskDensity = rng.range(0.01, 0.04);
        p.diskScaleLength = p.radius / 3.5;
        p.diskScaleHeight = p.radius * rng.range(0.08, 0.14);
        p.clumpiness = rng.range(0.7, 1.0);
        p.clumpScale = p.radius / rng.range(3.0, 5.0);
        p.centralBlackHole = false;
        d.classLabel = "dIrr";
    }
    if (p.diskDensity > 0) {
        double reach = std::max(9.0 * p.diskScaleHeight, 5.0 * p.bulgeScale * p.bulgeFlattening);
        p.halfHeight = roundUpToBrightCell(std::min(reach, p.radius));
    } else {
        p.halfHeight = roundUpToBrightCell(p.radius * p.bulgeFlattening);
    }
    d.name = proceduralName(hashCombine(p.seed, 0x4E414D45ull), 2, 4);
    return d;
}

dvec3 Universe::separation(const GalaxyDesc& from, const GalaxyDesc& to) {
    // Integer cell difference first: the result only depends on how far apart the two galaxies are,
    // not on how far they are from the origin of the universe.
    dvec3 cells(double(to.cell.x - from.cell.x), double(to.cell.y - from.cell.y), double(to.cell.z - from.cell.z));
    return cells * kCellLy + (to.offset - from.offset);
}

dvec3 Universe::convertDirection(const GalaxyDesc& from, const GalaxyDesc& to, const dvec3& v) {
    return to.rot.conjugate().rotate(from.rot.rotate(v));
}

dvec3 Universe::convertPoint(const GalaxyDesc& from, const GalaxyDesc& to, const dvec3& p) {
    return to.rot.conjugate().rotate(from.rot.rotate(p) - separation(from, to));
}

Quat Universe::convertOrientation(const GalaxyDesc& from, const GalaxyDesc& to, const Quat& q) {
    return (to.rot.conjugate() * from.rot * q).normalized();
}

GalaxyCell Universe::cellOfPoint(const GalaxyDesc& frame, const dvec3& p) {
    dvec3 inCell = frame.offset + frame.rot.rotate(p);
    return {frame.cell.x + int64_t(std::floor(inCell.x / kCellLy)), frame.cell.y + int64_t(std::floor(inCell.y / kCellLy)),
            frame.cell.z + int64_t(std::floor(inCell.z / kCellLy))};
}

}  // namespace wx
