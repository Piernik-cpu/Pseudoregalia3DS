#pragma once
#include <algorithm>
#include <cmath>

struct CurveKey {
    float t;
    float v;
    float arrive;
    float leave;
};

template <int N>
inline float evalHermiteCurve(const CurveKey (&keys)[N], float t) {
    if (t <= keys[0].t) return keys[0].v;
    if (t >= keys[N - 1].t) return keys[N - 1].v;

    for (int i = 0; i < N - 1; ++i) {
        if (t <= keys[i + 1].t) {
            float dt = keys[i + 1].t - keys[i].t;
            if (dt < 1e-6f) return keys[i].v;
            float u = (t - keys[i].t) / dt;
            float u2 = u * u;
            float u3 = u2 * u;

            float h00 = 2.0f * u3 - 3.0f * u2 + 1.0f;
            float h10 = u3 - 2.0f * u2 + u;
            float h01 = -2.0f * u3 + 3.0f * u2;
            float h11 = u3 - u2;

            return h00 * keys[i].v +
                   h10 * (keys[i].leave * dt) +
                   h01 * keys[i + 1].v +
                   h11 * (keys[i + 1].arrive * dt);
        }
    }
    return keys[N - 1].v;
}

// Exact extracted keyframes from docs/extracted_logic/curves.json (cm -> m where velocity/length)
namespace Curves {

inline float jumpVelStandard(float t) {
    static constexpr CurveKey kKeys[4] = {
        {0.0f,  10.0f,   0.0f,       0.0f},
        {0.2f,  4.0f,  -21.11111f, -21.11111f},
        {0.45f, 0.5f,   -2.79363f,  -2.79363f},
        {0.6f, -1.0f,  -16.58105f, -16.58105f},
    };
    return evalHermiteCurve(kKeys, t);
}

inline float slideSpeed(float t) {
    static constexpr CurveKey kKeys[3] = {
        {0.0f,  6.0f,  46.84002f,  46.84002f},
        {0.2f, 12.0f,  -1.30809f,  -1.30809f},
        {0.7f,  5.0f,   0.0f,       0.0f},
    };
    return evalHermiteCurve(kKeys, t);
}

inline float wallRunHoriz(float t) {
    static constexpr CurveKey kKeys[5] = {
        {0.0f,  6.0f,  0.0f,      0.0f},
        {0.15f, 10.0f, -0.57143f, -0.57143f},
        {1.75f, 5.0f,  -2.97872f, -2.97872f},
        {2.5f,  3.0f,  -3.08381f, -3.08381f},
        {4.0f,  1.0f,   0.0f,      0.0f},
    };
    return evalHermiteCurve(kKeys, t);
}

inline float wallRunVert(float t) {
    static constexpr CurveKey kKeys[5] = {
        {0.0f,   0.5f,   2.34498f,  2.34498f},
        {0.15f,  1.0f,   0.0f,      0.0f},
        {0.5f,   0.5f,  -2.41379f, -2.41379f},
        {1.6f,  -2.5f,  -3.0f,     -3.0f},
        {4.0f, -10.0f,   0.0f,      0.0f},
    };
    return evalHermiteCurve(kKeys, t);
}

inline float armVsPitchDeg(float pitchDegFromTop) {
    static constexpr CurveKey kKeys[4] = {
        { 10.0f, 7.5f, -0.00055f, -0.00055f},
        { 45.0f, 5.5f, -0.03649f, -0.03649f},
        { 90.0f, 4.5f, -0.00162f, -0.00162f},
        {110.0f, 3.5f, -0.00452f, -0.00452f},
    };
    return evalHermiteCurve(kKeys, pitchDegFromTop);
}

inline float speedVsFov(float speedMps) {
    static constexpr CurveKey kKeys[3] = {
        { 5.0f,  90.0f, 0.04747f, 0.04747f},
        { 9.347f, 95.0f, 0.21364f, 0.21364f},
        {12.0f, 110.0f, 0.01013f, 0.01013f},
    };
    return evalHermiteCurve(kKeys, speedMps);
}

} // namespace Curves
