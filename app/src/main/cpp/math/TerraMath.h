// TERRA AR Studio Pro — matematika: M4/Quat/V3, NEON, Mahony fusion, Kalman-1D.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <android/log.h>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#define TLOG_TAG "TerraARPro"
#define TLOGI(...) __android_log_print(ANDROID_LOG_INFO,  TLOG_TAG, __VA_ARGS__)
#define TLOGE(...) __android_log_print(ANDROID_LOG_ERROR, TLOG_TAG, __VA_ARGS__)

namespace terra {

struct V3 {
    float x = 0, y = 0, z = 0;
    V3 operator+(const V3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    V3 operator-(const V3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    V3 operator*(float s) const { return {x * s, y * s, z * s}; }
    V3& operator+=(const V3& o) { x += o.x; y += o.y; z += o.z; return *this; }
};
inline float dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(const V3& a, const V3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float len(const V3& a) { return std::sqrt(dot(a, a)); }
inline V3 norm(const V3& a) { float l = len(a); return l > 1e-8f ? a * (1.0f / l) : V3{0, 1, 0}; }
inline float clampf(float v, float a, float b) { return std::max(a, std::min(b, v)); }

struct Quat { float x = 0, y = 0, z = 0, w = 1; };
inline Quat qMul(const Quat& a, const Quat& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat qConj(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Quat qNorm(Quat q) {
    float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l < 1e-8f) return {};
    q.x /= l; q.y /= l; q.z /= l; q.w /= l; return q;
}
inline V3 qRot(const Quat& q, const V3& v) {
    V3 u{q.x, q.y, q.z};
    V3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}
inline Quat qAxisAngle(const V3& axis, float ang) {
    float h = ang * 0.5f, s = std::sin(h);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(h)};
}

struct M4 { float m[16]; };
inline M4 mIdentity() { M4 r{}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f; return r; }
inline M4 mMul(const M4& a, const M4& b) {
    M4 o{};
#if defined(__ARM_NEON)
    for (int c = 0; c < 4; ++c) {
        float32x4_t col = vmulq_n_f32(vld1q_f32(a.m + 0),  b.m[c * 4 + 0]);
        col = vmlaq_n_f32(col, vld1q_f32(a.m + 4),  b.m[c * 4 + 1]);
        col = vmlaq_n_f32(col, vld1q_f32(a.m + 8),  b.m[c * 4 + 2]);
        col = vmlaq_n_f32(col, vld1q_f32(a.m + 12), b.m[c * 4 + 3]);
        vst1q_f32(o.m + c * 4, col);
    }
#else
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + r] * b.m[c * 4 + k];
            o.m[c * 4 + r] = s;
        }
#endif
    return o;
}
inline M4 mTranslate(float x, float y, float z) { M4 r = mIdentity(); r.m[12] = x; r.m[13] = y; r.m[14] = z; return r; }
inline M4 mScale(float x, float y, float z) { M4 r{}; r.m[0] = x; r.m[5] = y; r.m[10] = z; r.m[15] = 1.0f; return r; }
inline M4 mRotY(float rad) {
    M4 r = mIdentity(); float c = std::cos(rad), s = std::sin(rad);
    r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c; return r;
}
inline M4 mRotZ(float rad) {
    M4 r = mIdentity(); float c = std::cos(rad), s = std::sin(rad);
    r.m[0] = c; r.m[1] = s; r.m[4] = -s; r.m[5] = c; return r;
}
inline M4 mFromQuatPos(const Quat& q, const V3& p) {
    M4 r{};
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    r.m[0] = 1 - 2 * (yy + zz); r.m[1] = 2 * (xy + wz);     r.m[2] = 2 * (xz - wy);
    r.m[4] = 2 * (xy - wz);     r.m[5] = 1 - 2 * (xx + zz); r.m[6] = 2 * (yz + wx);
    r.m[8] = 2 * (xz + wy);     r.m[9] = 2 * (yz - wx);     r.m[10] = 1 - 2 * (xx + yy);
    r.m[12] = p.x; r.m[13] = p.y; r.m[14] = p.z; r.m[15] = 1;
    return r;
}
inline Quat qFromM4(const M4& a) {
    const float* m = a.m;
    float m00 = m[0], m01 = m[4], m02 = m[8];
    float m10 = m[1], m11 = m[5], m12 = m[9];
    float m20 = m[2], m21 = m[6], m22 = m[10];
    float tr = m00 + m11 + m22; Quat q;
    if (tr > 0) { float s = std::sqrt(tr + 1) * 2; q.w = 0.25f * s; q.x = (m21 - m12) / s; q.y = (m02 - m20) / s; q.z = (m10 - m01) / s; }
    else if (m00 > m11 && m00 > m22) { float s = std::sqrt(1 + m00 - m11 - m22) * 2; q.w = (m21 - m12) / s; q.x = 0.25f * s; q.y = (m01 + m10) / s; q.z = (m02 + m20) / s; }
    else if (m11 > m22) { float s = std::sqrt(1 + m11 - m00 - m22) * 2; q.w = (m02 - m20) / s; q.x = (m01 + m10) / s; q.y = 0.25f * s; q.z = (m12 + m21) / s; }
    else { float s = std::sqrt(1 + m22 - m00 - m11) * 2; q.w = (m10 - m01) / s; q.x = (m02 + m20) / s; q.y = (m12 + m21) / s; q.z = 0.25f * s; }
    return qNorm(q);
}
inline V3 mTransformPoint(const M4& a, const V3& p) {
    return {a.m[0] * p.x + a.m[4] * p.y + a.m[8] * p.z + a.m[12],
            a.m[1] * p.x + a.m[5] * p.y + a.m[9] * p.z + a.m[13],
            a.m[2] * p.x + a.m[6] * p.y + a.m[10] * p.z + a.m[14]};
}
inline V3 mTransformDir(const M4& a, const V3& p) {
    return {a.m[0] * p.x + a.m[4] * p.y + a.m[8] * p.z,
            a.m[1] * p.x + a.m[5] * p.y + a.m[9] * p.z,
            a.m[2] * p.x + a.m[6] * p.y + a.m[10] * p.z};
}
inline M4 mRigidInverse(const M4& a) {
    M4 r{};
    r.m[0] = a.m[0]; r.m[1] = a.m[4]; r.m[2] = a.m[8];
    r.m[4] = a.m[1]; r.m[5] = a.m[5]; r.m[6] = a.m[9];
    r.m[8] = a.m[2]; r.m[9] = a.m[6]; r.m[10] = a.m[10];
    V3 t{a.m[12], a.m[13], a.m[14]};
    r.m[12] = -(r.m[0] * t.x + r.m[4] * t.y + r.m[8] * t.z);
    r.m[13] = -(r.m[1] * t.x + r.m[5] * t.y + r.m[9] * t.z);
    r.m[14] = -(r.m[2] * t.x + r.m[6] * t.y + r.m[10] * t.z);
    r.m[15] = 1;
    return r;
}
inline M4 mLookAt(const V3& eye, const V3& center, const V3& up) {
    V3 f = norm(center - eye), s = norm(cross(f, up)), u = cross(s, f);
    M4 r{};
    r.m[0] = s.x; r.m[1] = u.x; r.m[2] = -f.x;
    r.m[4] = s.y; r.m[5] = u.y; r.m[6] = -f.y;
    r.m[8] = s.z; r.m[9] = u.z; r.m[10] = -f.z;
    r.m[12] = -dot(s, eye); r.m[13] = -dot(u, eye); r.m[14] = dot(f, eye); r.m[15] = 1;
    return r;
}
inline M4 mOrtho(float l, float r, float b, float t, float n, float f) {
    M4 o{};
    o.m[0] = 2 / (r - l); o.m[5] = 2 / (t - b); o.m[10] = -2 / (f - n);
    o.m[12] = -(r + l) / (r - l); o.m[13] = -(t + b) / (t - b); o.m[14] = -(f + n) / (f - n); o.m[15] = 1;
    return o;
}
inline M4 mPerspective(float fovYRad, float aspect, float n, float f) {
    M4 o{};
    float t = 1.0f / std::tan(fovYRad * 0.5f);
    o.m[0] = t / aspect; o.m[5] = t;
    o.m[10] = -(f + n) / (f - n); o.m[11] = -1.0f;
    o.m[14] = -2.0f * f * n / (f - n);
    return o;
}
inline void mNormalMatrix(const M4& a, float* out9) {
    float a00 = a.m[0], a01 = a.m[1], a02 = a.m[2];
    float a10 = a.m[4], a11 = a.m[5], a12 = a.m[6];
    float a20 = a.m[8], a21 = a.m[9], a22 = a.m[10];
    float c00 = a11 * a22 - a12 * a21, c01 = a12 * a20 - a10 * a22, c02 = a10 * a21 - a11 * a20;
    float c10 = a02 * a21 - a01 * a22, c11 = a00 * a22 - a02 * a20, c12 = a01 * a20 - a00 * a21;
    float c20 = a01 * a12 - a02 * a11, c21 = a02 * a10 - a00 * a12, c22 = a00 * a11 - a01 * a10;
    float det = a00 * c00 + a01 * c01 + a02 * c02;
    float id = std::fabs(det) > 1e-12f ? 1.0f / det : 0.0f;
    out9[0] = c00 * id; out9[1] = c10 * id; out9[2] = c20 * id;
    out9[3] = c01 * id; out9[4] = c11 * id; out9[5] = c21 * id;
    out9[6] = c02 * id; out9[7] = c12 * id; out9[8] = c22 * id;
}

inline uint16_t f2h(float f) {
    uint32_t x; std::memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = int32_t((x >> 23) & 0xFF) - 127 + 15;
    uint32_t man = x & 0x7FFFFFu;
    if (exp <= 0) return uint16_t(sign);
    if (exp >= 31) return uint16_t(sign | 0x7C00u);
    return uint16_t(sign | (uint32_t(exp) << 10) | (man >> 13));
}

inline void depthRowToRG16F(const uint16_t* src, const uint8_t* conf, int w, uint16_t* dst) {
    int x = 0;
#if defined(__ARM_NEON)
    const float32x4_t mm = vdupq_n_f32(0.001f);
    const float32x4_t ci = vdupq_n_f32(1.0f / 255.0f);
    for (; x + 8 <= w; x += 8) {
        uint16x8_t d = vld1q_u16(src + x);
        float32x4_t d0 = vmulq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(d))), mm);
        float32x4_t d1 = vmulq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(d))), mm);
        float16x4_t h0 = vcvt_f16_f32(d0), h1 = vcvt_f16_f32(d1);
        float16x4_t c0, c1;
        if (conf) {
            uint16x8_t c = vmovl_u8(vld1_u8(conf + x));
            c0 = vcvt_f16_f32(vmulq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(c))), ci));
            c1 = vcvt_f16_f32(vmulq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(c))), ci));
        } else { c0 = vdup_n_f16(1.0f); c1 = vdup_n_f16(1.0f); }
        float16x4x2_t o0, o1;
        o0.val[0] = h0; o0.val[1] = c0;
        o1.val[0] = h1; o1.val[1] = c1;
        vst2_f16(reinterpret_cast<__fp16*>(dst) + x * 2, o0);
        vst2_f16(reinterpret_cast<__fp16*>(dst) + x * 2 + 8, o1);
    }
#endif
    for (; x < w; ++x) {
        dst[x * 2] = f2h(float(src[x]) * 0.001f);
        dst[x * 2 + 1] = f2h(conf ? float(conf[x]) / 255.0f : 1.0f);
    }
}

// Mahony complementary fusion (sensor->dunyo, Y+ tepa), 1000 Hz da ishlaydi.
struct ImuFusion {
    Quat q{};
    V3 integral{};
    float speed = 0;
    bool valid = false;
    float kp = 1.4f, ki = 0.04f;
    void update(const float g[3], const float a[3], float dt) {
        if (dt <= 0 || dt > 0.25f) return;
        V3 w{g[0], g[1], g[2]};
        speed = len(w);
        float an = len(V3{a[0], a[1], a[2]});
        if (an > 1e-3f) {
            V3 av{a[0] / an, a[1] / an, a[2] / an};
            V3 est = qRot(qConj(q), V3{0, 1, 0});
            V3 err = cross(av, est);
            float trust = clampf(1.0f - std::fabs(an - 9.81f) / 3.5f, 0.0f, 1.0f);
            integral += err * (ki * trust * dt);
            w += err * (kp * trust) + integral;
        }
        Quat dq{w.x * dt * 0.5f, w.y * dt * 0.5f, w.z * dt * 0.5f, 0.0f};
        Quat d = qMul(q, dq);
        q.x += d.x; q.y += d.y; q.z += d.z; q.w += d.w;
        q = qNorm(q);
        valid = true;
    }
};

struct Kalman1D {
    float x = 0, p = 1, q = 0.06f, r = 0.02f;
    bool init = false;
    float update(float z) {
        if (!init) { x = z; init = true; return x; }
        p += q;
        float k = p / (p + r);
        x += k * (z - x);
        p *= (1.0f - k);
        return x;
    }
};

} // namespace terra
