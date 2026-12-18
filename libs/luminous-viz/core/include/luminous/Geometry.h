#pragma once
// ============================================================================
// Luminous/Core/Geometry.h — 坐标系与基础几何
//
// 口径（与 Louduck / ITU-R BS.2127 完全一致，见 WORKPLAN.md 2.2）：
//   +X 右   +Y 正前   +Z 上
//   方位角 az：0 = 正前方(+Y)，逆时针为正（az>0 → x<0，即左侧）
//   仰角   el：向上为正(+Z)
//
//   x = -sin(az)·cos(el)·d
//   y =  cos(az)·cos(el)·d
//   z =  sin(el)·d
//
// 注意：渲染空间（Y-up、+Z 深入屏幕）与本空间不同，转换只允许发生在
//       render/src/RenderCoreGl.cpp 的 toGlSpace()。
// ============================================================================

#include <cmath>

namespace luminous {

/// 双精度三维向量。核心层一律使用 double；转 float 只发生在 GPU uniform 边界。
struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    constexpr Vec3() = default;
    constexpr Vec3(double x_, double y_, double z_) : x(x_), y(y_), z(z_) {}

    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
};

inline double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double lengthSquared(const Vec3& v) { return dot(v, v); }
inline double length(const Vec3& v) { return std::sqrt(lengthSquared(v)); }

inline Vec3 normalized(const Vec3& v) {
    const double len = length(v);
    return len > 1e-12 ? v * (1.0 / len) : Vec3{0.0, 1.0, 0.0};
}

constexpr double kPi = 3.14159265358979323846;
inline double degToRad(double deg) { return deg * (kPi / 180.0); }
inline double radToDeg(double rad) { return rad * (180.0 / kPi); }

/// 极坐标 → 笛卡尔。角度为度。distance 默认 1（单位球）。
inline Vec3 cart(double azimuthDeg, double elevationDeg, double distance = 1.0) {
    const double az = degToRad(azimuthDeg);
    const double el = degToRad(elevationDeg);
    const double ce = std::cos(el);
    return {-std::sin(az) * ce * distance,
             std::cos(az) * ce * distance,
             std::sin(el) * distance};
}

/// 笛卡尔 → 方位角（度），范围 [-180, 180]。原点返回 0。
inline double azimuthOf(const Vec3& p) {
    if (std::abs(p.x) < 1e-12 && std::abs(p.y) < 1e-12) return 0.0;
    return radToDeg(-std::atan2(p.x, p.y));
}

/// 笛卡尔 → 仰角（度），范围 [-90, 90]。原点返回 0。
inline double elevationOf(const Vec3& p) {
    const double horizontal = std::sqrt(p.x * p.x + p.y * p.y);
    if (horizontal < 1e-12 && std::abs(p.z) < 1e-12) return 0.0;
    return radToDeg(std::atan2(p.z, horizontal));
}

} // namespace luminous
