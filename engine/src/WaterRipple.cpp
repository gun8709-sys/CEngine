#include "ce/WaterRipple.h"

#include <algorithm>
#include <cmath>

namespace ce {

void WaterRipple::Init(const WaterRippleParams& p)
{
    m_p = p;
    m_p.cell = std::max(p.cell, 1e-3f);
    m_nx = std::max(2, static_cast<int>(std::ceil(p.sizeX / m_p.cell)) + 1);
    m_nz = std::max(2, static_cast<int>(std::ceil(p.sizeZ / m_p.cell)) + 1);
    const size_t n = static_cast<size_t>(m_nx) * m_nz;
    m_h.assign(n, 0.0f);
    m_v.assign(n, 0.0f);
    m_lap.assign(n, 0.0f);
    m_stamp.assign(n, 0.0f);
}

void WaterRipple::Reset()
{
    std::fill(m_h.begin(), m_h.end(), 0.0f);
    std::fill(m_v.begin(), m_v.end(), 0.0f);
}

void WaterRipple::Stamp(float x, float z, float radius, std::vector<float>& acc)
{
    // 종 모양 (0.5 + 0.5 cos) — 가장자리에서 매끄럽게 0. acc 에는 칸마다 최대값을 모은다 (겹친 도장이 깊어지지 않게)
    const float r = std::max(radius, m_p.cell);
    const float fx = (x + m_p.sizeX * 0.5f) / m_p.cell, fz = (z + m_p.sizeZ * 0.5f) / m_p.cell;
    const int   rr = static_cast<int>(std::ceil(r / m_p.cell));
    const int   i0 = std::max(0, static_cast<int>(fx) - rr), i1 = std::min(m_nx - 1, static_cast<int>(fx) + rr + 1);
    const int   k0 = std::max(0, static_cast<int>(fz) - rr), k1 = std::min(m_nz - 1, static_cast<int>(fz) + rr + 1);
    for (int k = k0; k <= k1; ++k)
        for (int i = i0; i <= i1; ++i) {
            const float d = std::sqrt((i - fx) * (i - fx) + (k - fz) * (k - fz)) * m_p.cell;
            if (d >= r) continue;
            const float w = 0.5f + 0.5f * std::cos(kPi * d / r);
            float& a = acc[static_cast<size_t>(k) * m_nx + i];
            a = std::max(a, w);
        }
}

void WaterRipple::AddDrop(float x, float z, float radius, float depth)
{
    AddStroke(x, z, x, z, radius, depth);
}

void WaterRipple::AddStroke(float x0, float z0, float x1, float z1, float radius, float depth)
{
    if (m_h.empty() || !(radius > 0.0f) || !std::isfinite(depth) || !std::isfinite(x0 + z0 + x1 + z1)) return;
    std::fill(m_stamp.begin(), m_stamp.end(), 0.0f);
    const float len = std::sqrt((x1 - x0) * (x1 - x0) + (z1 - z0) * (z1 - z0));
    const float stepLen = std::max(radius * 0.5f, m_p.cell);
    const int   n = std::min(4096, static_cast<int>(std::ceil(len / stepLen)));
    for (int s = 0; s <= n; ++s) {
        const float t = n ? static_cast<float>(s) / n : 0.0f;
        Stamp(x0 + (x1 - x0) * t, z0 + (z1 - z0) * t, radius, m_stamp);
    }
    const float mh = m_p.maxHeight;
    for (size_t i = 0; i < m_h.size(); ++i)
        if (m_stamp[i] > 0.0f) m_h[i] = std::clamp(std::min(m_h[i], -depth * m_stamp[i]), -mh, mh); // 그 깊이까지 누른다 (이미 더 낮으면 그대로 — 연속 드래그·연타가 쌓여 깊어지지 않게)
}

void WaterRipple::Step(float dt)
{
    if (m_h.empty() || !(dt > 0.0f) || !std::isfinite(dt)) return;
    dt = std::min(dt, 0.1f);
    const float c = std::max(m_p.waveSpeed, 1e-3f);
    const float h = m_p.cell;
    // 반암시 오일러(속도 먼저)는 c·dt/h < 1/√2 에서 안정 — 여유 있게 0.5
    const int   sub = std::max(1, static_cast<int>(std::ceil(dt * c / (0.5f * h))));
    const float sdt = dt / static_cast<float>(sub);
    const float c2 = c * c / (h * h);
    const float decay = std::exp(-m_p.damping * sdt);
    const float visc = 0.08f; // 격자 크기 잔떨림을 지우는 약한 점성 (칸 단위, 0.25 미만이면 안정)
    const float mh = m_p.maxHeight;
    for (int s = 0; s < sub; ++s) {
        // 라플라시안 (벽: 바깥 칸 = 안쪽 칸 → 반사)
        for (int k = 0; k < m_nz; ++k) {
            const int km = std::max(k - 1, 0), kp = std::min(k + 1, m_nz - 1);
            for (int i = 0; i < m_nx; ++i) {
                const int im = std::max(i - 1, 0), ip = std::min(i + 1, m_nx - 1);
                m_lap[static_cast<size_t>(k) * m_nx + i] = At(im, k) + At(ip, k) + At(i, km) + At(i, kp) - 4.0f * At(i, k);
            }
        }
        double sum = 0;
        for (size_t i = 0; i < m_h.size(); ++i) {
            m_v[i] = (m_v[i] + c2 * m_lap[i] * sdt) * decay;
            sum += m_h[i] += m_v[i] * sdt;
        }
        // 잔물결 층은 평균 높이 0 (전체 수위는 유체가 맡는다) + 점성 + 상한
        const float mean = static_cast<float>(sum / static_cast<double>(m_h.size()));
        for (int k = 0; k < m_nz; ++k) {
            const int km = std::max(k - 1, 0), kp = std::min(k + 1, m_nz - 1);
            for (int i = 0; i < m_nx; ++i) {
                const int    im = std::max(i - 1, 0), ip = std::min(i + 1, m_nx - 1);
                const size_t id = static_cast<size_t>(k) * m_nx + i;
                const float  lv = m_v[static_cast<size_t>(k) * m_nx + im] + m_v[static_cast<size_t>(k) * m_nx + ip] + m_v[static_cast<size_t>(km) * m_nx + i] +
                                 m_v[static_cast<size_t>(kp) * m_nx + i] - 4.0f * m_v[id];
                m_lap[id] = lv;
            }
        }
        for (size_t i = 0; i < m_h.size(); ++i) {
            m_v[i] += visc * m_lap[i];
            m_h[i] = std::clamp(m_h[i] - mean, -mh, mh);
        }
    }
}

float WaterRipple::Height(float x, float z) const
{
    if (m_h.empty()) return 0.0f;
    const float fx = std::clamp((x + m_p.sizeX * 0.5f) / m_p.cell, 0.0f, static_cast<float>(m_nx - 1));
    const float fz = std::clamp((z + m_p.sizeZ * 0.5f) / m_p.cell, 0.0f, static_cast<float>(m_nz - 1));
    const int   i = std::min(static_cast<int>(fx), m_nx - 2), k = std::min(static_cast<int>(fz), m_nz - 2);
    const float tx = fx - i, tz = fz - k;
    return (At(i, k) * (1 - tx) + At(i + 1, k) * tx) * (1 - tz) + (At(i, k + 1) * (1 - tx) + At(i + 1, k + 1) * tx) * tz;
}

Vec3 WaterRipple::Normal(float x, float z) const
{
    const float e = m_p.cell;
    const float dx = (Height(x + e, z) - Height(x - e, z)) / (2 * e);
    const float dz = (Height(x, z + e) - Height(x, z - e)) / (2 * e);
    const Vec3  n{ -dx, 1.0f, -dz };
    return n * (1.0f / Length(n));
}

float WaterRipple::Energy() const
{
    const float c = std::max(m_p.waveSpeed, 1e-3f);
    double      e = 0;
    for (size_t i = 0; i < m_h.size(); ++i) e += m_h[i] * m_h[i] + (m_v[i] / c) * (m_v[i] / c);
    return static_cast<float>(e * m_p.cell * m_p.cell);
}

} // namespace ce
