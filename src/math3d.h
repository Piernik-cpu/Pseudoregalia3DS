#pragma once
#include <citro3d.h>
#include <cmath>
#include <algorithm>

constexpr u32 rgb565Clear(u8 r, u8 g, u8 b) {
    u32 c = ((u32(r) >> 3) << 11) | ((u32(g) >> 2) << 5) | (u32(b) >> 3);
    return c | (c << 16);
}

struct Vec3 {
    float x, y, z;
    Vec3() = default;
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    Vec3& operator-=(const Vec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
};

inline float dot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

inline float lengthSq(const Vec3& v) { return dot(v, v); }
inline float length(const Vec3& v) { return std::sqrt(lengthSq(v)); }

inline Vec3 normalize(const Vec3& v) {
    float l = length(v);
    return (l > 1e-6f) ? v * (1.0f / l) : Vec3{0.0f, 1.0f, 0.0f};
}

struct Quat {
    float x, y, z, w;
};

inline Quat nlerp(const Quat& a, const Quat& b, float t) {
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    float s = (d < 0.0f) ? -1.0f : 1.0f;
    Quat r{
        a.x + (s * b.x - a.x) * t,
        a.y + (s * b.y - a.y) * t,
        a.z + (s * b.z - a.z) * t,
        a.w + (s * b.w - a.w) * t,
    };
    float inv = 1.0f / std::max(1e-6f, std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w));
    return {r.x * inv, r.y * inv, r.z * inv, r.w * inv};
}

struct Mat3x4 {
    float m[12]; // row-major 3x4
};

inline Mat3x4 mat3x4FromTR(const Vec3& t, const Quat& q) {
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    Mat3x4 out;
    out.m[0] = 1.0f - 2.0f * (yy + zz); out.m[1] = 2.0f * (xy - wz);        out.m[2] = 2.0f * (xz + wy);        out.m[3] = t.x;
    out.m[4] = 2.0f * (xy + wz);        out.m[5] = 1.0f - 2.0f * (xx + zz); out.m[6] = 2.0f * (yz - wx);        out.m[7] = t.y;
    out.m[8] = 2.0f * (xz - wy);        out.m[9] = 2.0f * (yz + wx);        out.m[10] = 1.0f - 2.0f * (xx + yy); out.m[11] = t.z;
    return out;
}

inline Mat3x4 mat3x4FromTRS(const Vec3& t, const Quat& q, const Vec3& s) {
    Mat3x4 out = mat3x4FromTR(t, q);
    out.m[0] *= s.x; out.m[1] *= s.y; out.m[2]  *= s.z;
    out.m[4] *= s.x; out.m[5] *= s.y; out.m[6]  *= s.z;
    out.m[8] *= s.x; out.m[9] *= s.y; out.m[10] *= s.z;
    return out;
}

inline Mat3x4 mulMat3x4(const Mat3x4& a, const Mat3x4& b) {
    Mat3x4 r;
    for (int i = 0; i < 3; ++i) {
        const float* ar = &a.m[i * 4];
        r.m[i * 4 + 0] = ar[0] * b.m[0] + ar[1] * b.m[4] + ar[2] * b.m[8];
        r.m[i * 4 + 1] = ar[0] * b.m[1] + ar[1] * b.m[5] + ar[2] * b.m[9];
        r.m[i * 4 + 2] = ar[0] * b.m[2] + ar[1] * b.m[6] + ar[2] * b.m[10];
        r.m[i * 4 + 3] = ar[0] * b.m[3] + ar[1] * b.m[7] + ar[2] * b.m[11] + ar[3];
    }
    return r;
}

struct Frustum {
    // 6 planes: (nx, ny, nz, d) where dot(n, p) + d >= 0 is inside
    float planes[6][4];

    void extractFromUntiltVP(const C3D_Mtx& vp) {
        // Gribb-Hartmann extraction on row-major C3D_Mtx (r[0..3].c[0..3])
        // Note: citro3d C3D_Mtx stores row i in vp.r[i], column j in c[3-j] or c[j]?
        // In citro3d, C3D_Mtx is union { C3D_FVec r[4]; float m[16]; }, where r[0].x=m[3], r[0].y=m[2], r[0].z=m[1], r[0].w=m[0]!
        // Safer: access via r[i].x, r[i].y, r[i].z, r[i].w!
        const C3D_FVec& r0 = vp.r[0];
        const C3D_FVec& r1 = vp.r[1];
        const C3D_FVec& r2 = vp.r[2];
        const C3D_FVec& r3 = vp.r[3];

        // Left: r3 + r0
        planes[0][0] = r3.x + r0.x; planes[0][1] = r3.y + r0.y; planes[0][2] = r3.z + r0.z; planes[0][3] = r3.w + r0.w;
        // Right: r3 - r0
        planes[1][0] = r3.x - r0.x; planes[1][1] = r3.y - r0.y; planes[1][2] = r3.z - r0.z; planes[1][3] = r3.w - r0.w;
        // Bottom: r3 + r1
        planes[2][0] = r3.x + r1.x; planes[2][1] = r3.y + r1.y; planes[2][2] = r3.z + r1.z; planes[2][3] = r3.w + r1.w;
        // Top: r3 - r1
        planes[3][0] = r3.x - r1.x; planes[3][1] = r3.y - r1.y; planes[3][2] = r3.z - r1.z; planes[3][3] = r3.w - r1.w;
        // Near (citro3d z_ndc in [-1, 0]): r3 + r2? Actually z_ndc <= 0 => -r2 >= 0, and z_ndc >= -1 => r3 + r2 >= 0
        planes[4][0] = r3.x + r2.x; planes[4][1] = r3.y + r2.y; planes[4][2] = r3.z + r2.z; planes[4][3] = r3.w + r2.w;
        // Far: -r2 >= 0
        planes[5][0] = -r2.x; planes[5][1] = -r2.y; planes[5][2] = -r2.z; planes[5][3] = -r2.w;

        for (int i = 0; i < 6; ++i) {
            float l = std::sqrt(planes[i][0] * planes[i][0] + planes[i][1] * planes[i][1] + planes[i][2] * planes[i][2]);
            if (l > 1e-6f) {
                float inv = 1.0f / l;
                planes[i][0] *= inv; planes[i][1] *= inv; planes[i][2] *= inv; planes[i][3] *= inv;
            }
        }
    }

    bool testSphere(const float center[3], float radius) const {
        for (int i = 0; i < 6; ++i) {
            float d = planes[i][0] * center[0] + planes[i][1] * center[1] + planes[i][2] * center[2] + planes[i][3];
            if (d < -radius) return false;
        }
        return true;
    }

    bool testAABB(const float bmin[3], const float bmax[3]) const {
        for (int i = 0; i < 6; ++i) {
            float px = (planes[i][0] >= 0.0f) ? bmax[0] : bmin[0];
            float py = (planes[i][1] >= 0.0f) ? bmax[1] : bmin[1];
            float pz = (planes[i][2] >= 0.0f) ? bmax[2] : bmin[2];
            if (planes[i][0] * px + planes[i][1] * py + planes[i][2] * pz + planes[i][3] < 0.0f) {
                return false;
            }
        }
        return true;
    }
};

inline float pointToAABBDistSq(const Vec3& p, const float bmin[3], const float bmax[3]) {
    float dx = (p.x < bmin[0]) ? (bmin[0] - p.x) : ((p.x > bmax[0]) ? (p.x - bmax[0]) : 0.0f);
    float dy = (p.y < bmin[1]) ? (bmin[1] - p.y) : ((p.y > bmax[1]) ? (p.y - bmax[1]) : 0.0f);
    float dz = (p.z < bmin[2]) ? (bmin[2] - p.z) : ((p.z > bmax[2]) ? (p.z - bmax[2]) : 0.0f);
    return dx * dx + dy * dy + dz * dz;
}
