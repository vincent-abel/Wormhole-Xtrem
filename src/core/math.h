// Small double-precision vector, quaternion and matrix helpers.
#pragma once
#include <cmath>

namespace wx {

constexpr double kPi = 3.14159265358979323846;
constexpr double kLyKm = 9.4607304725808e12;   // kilometres in one light-year
constexpr double kAuKm = 1.495978707e8;        // kilometres in one astronomical unit

struct dvec3 {
    double x = 0, y = 0, z = 0;
    dvec3() = default;
    dvec3(double x_, double y_, double z_) : x(x_), y(y_), z(z_) {}
    dvec3 operator+(const dvec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    dvec3 operator-(const dvec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    dvec3 operator-() const { return {-x, -y, -z}; }
    dvec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    dvec3 operator/(double s) const { return {x / s, y / s, z / s}; }
    dvec3& operator+=(const dvec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    dvec3& operator-=(const dvec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
};
inline dvec3 operator*(double s, const dvec3& v) { return v * s; }
inline double dot(const dvec3& a, const dvec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline dvec3 cross(const dvec3& a, const dvec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double length(const dvec3& v) { return std::sqrt(dot(v, v)); }
inline dvec3 normalize(const dvec3& v) {
    double l = length(v);
    return l > 0 ? v / l : dvec3(0, 0, 1);
}
inline double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline double saturate(double v) { return clampd(v, 0.0, 1.0); }
inline double smoothstep(double a, double b, double x) {
    double t = saturate((x - a) / (b - a));
    return t * t * (3 - 2 * t);
}
inline double lerp(double a, double b, double t) { return a + (b - a) * t; }

struct Quat {
    double w = 1, x = 0, y = 0, z = 0;
    static Quat axisAngle(const dvec3& axis, double angle) {
        double s = std::sin(angle * 0.5);
        return {std::cos(angle * 0.5), axis.x * s, axis.y * s, axis.z * s};
    }
    Quat operator*(const Quat& o) const {
        return {w * o.w - x * o.x - y * o.y - z * o.z, w * o.x + x * o.w + y * o.z - z * o.y,
                w * o.y - x * o.z + y * o.w + z * o.x, w * o.z + x * o.y - y * o.x + z * o.w};
    }
    Quat conjugate() const { return {w, -x, -y, -z}; }
    Quat normalized() const {
        double l = std::sqrt(w * w + x * x + y * y + z * z);
        return {w / l, x / l, y / l, z / l};
    }
    dvec3 rotate(const dvec3& v) const {
        dvec3 q(x, y, z);
        dvec3 t = 2.0 * cross(q, v);
        return v + w * t + cross(q, t);
    }
};

// Orthonormal camera frame. The camera looks along `fwd`.
struct Basis {
    dvec3 right{1, 0, 0}, up{0, 1, 0}, fwd{0, 0, -1};
};
inline Basis basisFromQuat(const Quat& q) {
    return {q.rotate({1, 0, 0}), q.rotate({0, 1, 0}), q.rotate({0, 0, -1})};
}
// Quaternion whose frame looks along `fwd` with `up` as close as possible to the given hint.
inline Quat quatLookAt(const dvec3& fwdIn, const dvec3& upHint) {
    dvec3 f = normalize(fwdIn);
    dvec3 r = cross(f, upHint);
    if (length(r) < 1e-9) r = cross(f, dvec3(1, 0, 0));
    r = normalize(r);
    dvec3 u = cross(r, f);
    // Rotation matrix columns: r, u, -f. Convert to a quaternion.
    double m00 = r.x, m01 = u.x, m02 = -f.x, m10 = r.y, m11 = u.y, m12 = -f.y, m20 = r.z, m21 = u.z, m22 = -f.z;
    double tr = m00 + m11 + m22;
    Quat q;
    if (tr > 0) {
        double s = std::sqrt(tr + 1.0) * 2;
        q = {0.25 * s, (m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s};
    } else if (m00 > m11 && m00 > m22) {
        double s = std::sqrt(1.0 + m00 - m11 - m22) * 2;
        q = {(m21 - m12) / s, 0.25 * s, (m01 + m10) / s, (m02 + m20) / s};
    } else if (m11 > m22) {
        double s = std::sqrt(1.0 + m11 - m00 - m22) * 2;
        q = {(m02 - m20) / s, (m01 + m10) / s, 0.25 * s, (m12 + m21) / s};
    } else {
        double s = std::sqrt(1.0 + m22 - m00 - m11) * 2;
        q = {(m10 - m01) / s, (m02 + m20) / s, (m12 + m21) / s, 0.25 * s};
    }
    return q.normalized();
}

// Column-major 4x4 float matrix: rotation-only view (the camera is always the origin)
// multiplied by a reversed-Z, infinite-far perspective projection.
struct Mat4 {
    float m[16] = {};
};
inline Mat4 viewProjection(const Basis& b, double fovY, double aspect, double zNear) {
    double f = 1.0 / std::tan(fovY * 0.5);
    // view rows: right, up, -fwd. clip = P * V * p
    double v[3][3] = {{b.right.x, b.right.y, b.right.z}, {b.up.x, b.up.y, b.up.z}, {-b.fwd.x, -b.fwd.y, -b.fwd.z}};
    Mat4 r;
    for (int c = 0; c < 3; ++c) {
        r.m[c * 4 + 0] = float(f / aspect * v[0][c]);
        r.m[c * 4 + 1] = float(f * v[1][c]);
        r.m[c * 4 + 2] = 0.0f;
        r.m[c * 4 + 3] = float(-v[2][c]);
    }
    r.m[12] = 0; r.m[13] = 0; r.m[14] = float(zNear); r.m[15] = 0;
    return r;
}

}  // namespace wx
