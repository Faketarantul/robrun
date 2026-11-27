// nzl/math3d.h — Vec3 + world-to-screen (portable, tested on Linux).
#pragma once
#include <cmath>

namespace nzl {

struct Vec3 { float x=0, y=0, z=0; };
struct Vec2 { float x=0, y=0; };
struct Quat { float x=0, y=0, z=0, w=1; };

inline float length(const Vec3& v) { return std::sqrt(v.x*v.x + v.y*v.y + v.z*v.z); }
inline Vec3 add(const Vec3& a, const Vec3& b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
inline Vec3 sub(const Vec3& a, const Vec3& b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
inline Vec3 mul(const Vec3& a, float s) { return {a.x*s, a.y*s, a.z*s}; }
inline bool finite(const Vec3& v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline bool finite(const Quat& q) {
  return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}
inline float quat_len(const Quat& q) {
  return std::sqrt(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
}

// Build view basis from a LookAt quaternion (original "Basis: LookAt quat").
// Returns false if the quaternion is degenerate.
bool quat_to_basis(const Quat& q, Vec3& fwd, Vec3& right, Vec3& up);

// Project world -> screen. Returns false if behind camera or degenerate.
// cam_pos: camera world position; basis from quat_to_basis; fov_deg: vertical FOV.
bool w2s(const Vec3& world, const Vec3& cam_pos,
         const Vec3& fwd, const Vec3& right, const Vec3& up,
         float fov_deg, int screen_w, int screen_h, Vec2& out);

} // namespace nzl
