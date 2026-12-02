#pragma once

#include <cmath>

namespace spatial
{

// A 3D vector in metres (positions) or without unit (directions).
// Coordinates follow docs/acoustic-model.md section 1: right-handed,
// x = width, y = depth, z = height (up).
struct Vec3
{
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    friend constexpr bool operator== (const Vec3&, const Vec3&) = default;

    constexpr Vec3& operator+= (const Vec3& other) noexcept
    {
        x += other.x;
        y += other.y;
        z += other.z;
        return *this;
    }

    constexpr Vec3& operator-= (const Vec3& other) noexcept
    {
        x -= other.x;
        y -= other.y;
        z -= other.z;
        return *this;
    }

    constexpr Vec3& operator*= (double factor) noexcept
    {
        x *= factor;
        y *= factor;
        z *= factor;
        return *this;
    }
};

[[nodiscard]] constexpr Vec3 operator+ (Vec3 a, const Vec3& b) noexcept { return a += b; }
[[nodiscard]] constexpr Vec3 operator- (Vec3 a, const Vec3& b) noexcept { return a -= b; }
[[nodiscard]] constexpr Vec3 operator- (const Vec3& a) noexcept { return { -a.x, -a.y, -a.z }; }
[[nodiscard]] constexpr Vec3 operator* (Vec3 a, double factor) noexcept { return a *= factor; }
[[nodiscard]] constexpr Vec3 operator* (double factor, Vec3 a) noexcept { return a *= factor; }
[[nodiscard]] constexpr Vec3 operator/ (const Vec3& a, double divisor) noexcept
{
    return { a.x / divisor, a.y / divisor, a.z / divisor };
}

[[nodiscard]] constexpr double dot (const Vec3& a, const Vec3& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] constexpr Vec3 cross (const Vec3& a, const Vec3& b) noexcept
{
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

[[nodiscard]] constexpr double lengthSquared (const Vec3& a) noexcept { return dot (a, a); }

[[nodiscard]] inline double length (const Vec3& a) noexcept { return std::sqrt (lengthSquared (a)); }

[[nodiscard]] inline double distance (const Vec3& a, const Vec3& b) noexcept { return length (a - b); }

// The vector scaled to length 1. The zero vector stays zero.
[[nodiscard]] inline Vec3 normalized (const Vec3& a) noexcept
{
    const auto len = length (a);
    return len > 0.0 ? a / len : Vec3 {};
}

} // namespace spatial
