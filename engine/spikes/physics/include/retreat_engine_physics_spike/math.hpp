#pragma once

// Deterministic vector math for the physics spike. Only + - * / and sqrt are used, which are
// correctly rounded on x86-64 and wasm32. No libm transcendentals, no std::fmin/fmax, no SIMD.
// The library is built with -ffp-contract=off (retreat_targets.cmake).

#include <cmath>

namespace retreat::physics {

struct Vec3 {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;

    constexpr Vec3() = default;
    constexpr Vec3(float x_value, float y_value, float z_value) : x(x_value), y(y_value), z(z_value) {}

    float operator[](int axis) const {
        return axis == 0 ? x : (axis == 1 ? y : z);
    }
};

inline Vec3 operator+(Vec3 a, Vec3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec3 operator-(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 operator-(Vec3 a) {
    return {-a.x, -a.y, -a.z};
}
inline Vec3 operator*(Vec3 a, float s) {
    return {a.x * s, a.y * s, a.z * s};
}
inline Vec3 operator*(float s, Vec3 a) {
    return a * s;
}
inline Vec3& operator+=(Vec3& a, Vec3 b) {
    a = a + b;
    return a;
}
inline Vec3& operator-=(Vec3& a, Vec3 b) {
    a = a - b;
    return a;
}
inline float dot(Vec3 a, Vec3 b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}
inline float length_squared(Vec3 a) {
    return dot(a, a);
}
inline float length(Vec3 a) {
    return std::sqrt(dot(a, a));
}
/// The unit vector of `a`, or `fallback` when `a` is (nearly) zero.
inline Vec3 normalize_or(Vec3 a, Vec3 fallback) {
    const float len = length(a);
    return len > 1e-9F ? a * (1.0F / len) : fallback;
}
inline Vec3 abs(Vec3 a) {
    return {std::fabs(a.x), std::fabs(a.y), std::fabs(a.z)};
}
// Own min/max: std::min/max/fmin differ in what they return for NaN and signed zeros.
inline float min_of(float a, float b) {
    return b < a ? b : a;
}
inline float max_of(float a, float b) {
    return a < b ? b : a;
}
inline float clamp(float v, float low, float high) {
    return v < low ? low : (v > high ? high : v);
}

struct Quat {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float w = 1.0F;

    constexpr Quat() = default;
    constexpr Quat(float x_value, float y_value, float z_value, float w_value)
        : x(x_value), y(y_value), z(z_value), w(w_value) {}
};

inline Quat operator*(Quat a, Quat b) {
    return {
        (a.w * b.x) + (a.x * b.w) + (a.y * b.z) - (a.z * b.y), (a.w * b.y) - (a.x * b.z) + (a.y * b.w) + (a.z * b.x),
        (a.w * b.z) + (a.x * b.y) - (a.y * b.x) + (a.z * b.w), (a.w * b.w) - (a.x * b.x) - (a.y * b.y) - (a.z * b.z)};
}
inline Quat conjugate(Quat q) {
    return {-q.x, -q.y, -q.z, q.w};
}
inline Quat normalize(Quat q) {
    const float len = std::sqrt((q.x * q.x) + (q.y * q.y) + (q.z * q.z) + (q.w * q.w));
    const float inv = 1.0F / len;
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}
inline Vec3 rotate(Quat q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = cross(u, v) * 2.0F;
    return v + (t * q.w) + cross(u, t);
}
inline Vec3 inverse_rotate(Quat q, Vec3 v) {
    return rotate(conjugate(q), v);
}
/// `q` after turning for `dt` seconds at angular velocity `w` (linearized, renormalized).
inline Quat integrate(Quat q, Vec3 w, float dt) {
    const float half = 0.5F * dt;
    const Quat spin{w.x * half, w.y * half, w.z * half, 0.0F};
    const Quat delta = spin * q;
    return normalize({q.x + delta.x, q.y + delta.y, q.z + delta.z, q.w + delta.w});
}

/// Row-major 3x3 matrix; rows r0, r1, r2.
struct Mat3 {
    Vec3 r0;
    Vec3 r1;
    Vec3 r2;
};

inline Vec3 operator*(const Mat3& m, Vec3 v) {
    return {dot(m.r0, v), dot(m.r1, v), dot(m.r2, v)};
}
/// The columns of the rotation matrix of `q`, i.e. the local axes in world space.
struct Axes {
    Vec3 x;
    Vec3 y;
    Vec3 z;
    Vec3 operator[](int axis) const {
        return axis == 0 ? x : (axis == 1 ? y : z);
    }
};
inline Axes axes_of(Quat q) {
    return {rotate(q, {1.0F, 0.0F, 0.0F}), rotate(q, {0.0F, 1.0F, 0.0F}), rotate(q, {0.0F, 0.0F, 1.0F})};
}
/// R * diag(d) * R^T: a diagonal inertia (inverse) tensor turned into world space.
inline Mat3 rotate_diagonal(Quat q, Vec3 d) {
    const Axes a = axes_of(q);
    const auto row = [&](float rx, float ry, float rz) {
        return (a.x * (d.x * rx)) + (a.y * (d.y * ry)) + (a.z * (d.z * rz));
    };
    return {row(a.x.x, a.y.x, a.z.x), row(a.x.y, a.y.y, a.z.y), row(a.x.z, a.y.z, a.z.z)};
}

/// sin and cos in radians, accurate to about 1e-6 for |angle| up to ~1e4 (own polynomials: the
/// C library's differ between native and wasm).
float sine(float angle);
float cosine(float angle);
/// atan2(y, x) in (-pi, pi], accurate to about 1e-5.
float arctangent2(float y, float x);

/// The rotation of `radians` about a unit `axis`.
inline Quat quat_from_axis_angle(Vec3 axis, float radians) {
    const float half = 0.5F * radians;
    const float s = sine(half);
    return {axis.x * s, axis.y * s, axis.z * s, cosine(half)};
}

}  // namespace retreat::physics
