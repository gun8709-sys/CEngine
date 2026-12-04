#include "ce/WaterRipple.h"

#include <algorithm>
#include <cmath>

namespace ce {

namespace {
float Finite(float v, float fb) { return std::isfinite(v) ? v : fb; }
} // namespace

void WaterRipple::Init(const WaterRippleParams& p)
{
    m_p = p;
    m_p.sizeX = std::clamp(Finite(p.sizeX, 1.0f), 1e-3f, 100.0f);
    m_p.sizeZ = std::clamp(Finite(p.sizeZ, 1.0f), 1e-3f, 100.0f);
    m_p.cell = std::clamp(Finite(p.cell, 0.01f), 1e-3f, 1.0f);
    m_p.waveSpeed = std::clamp(Finite(p.waveSpeed, 0.6f), 1e-3f, 20.0f);
    m_p.damping = std::max(Finite(p.damping, 0.8f), 0.0f);
    m_p.maxHeight = std::max(Finite(p.maxHeight, 0.04f), 1e-4f);
    // 칸 수 상한 약 4M (넘으면 cell 을 키운다)
    while ((m_p.sizeX / m_p.cell + 2) * (m_p.sizeZ / m_p.cell + 2) > 4.0e6f) m_p.cell *= 1.25f;
    m_nx = std::max(2, static_cast<int>(std::ceil(m_p.sizeX / m_p.cell)) + 1);
    m_nz = std::max(2, static_cast<int>(std::ceil(m_p.sizeZ / m_p.cell)) + 1);
    // 고정 하위 스텝: 반암시 오일러 안정 조건 c·dt/h < 1/√2 에 여유 (0.5), 최대 1/240 초 — 프레임레이트와 무관한 결과
    m_subDt = std::min(1.0f / 240.0f, 0.5f * m_p.cell / m_p.waveSpeed);
    m_acc = 0;
    const size_t n = static_cast<size_t>(m_nx) * m_nz;
    m_h.assign(n, 0.0f);
    m_v.assign(n, 0.0f);
    m_lap.assign(n, 0.0f);
    m_press.assign(n, 0.0f);
    m_pressT.assign(n, 0.0f);
    m_pressed = false;
}

void WaterRipple::Reset()
{
    std::fill(m_h.begin(), m_h.end(), 0.0f);
    std::fill(m_v.begin(), m_v.end(), 0.0f);
    std::fill(m_press.begin(), m_press.end(), 0.0f);
    std::fill(m_pressT.begin(), m_pressT.end(), 0.0f);
    m_pressed = false;
    m_acc = 0;
}

void WaterRipple::Stamp(float x, float z, float radius, float depth)
{
    // 종 모양 (0.5 + 0.5 cos) — 가장자리에서 매끄럽게 0. 칸마다 누르는 깊이의 최대값을 모은다 (겹쳐도 깊어지지 않게)
    const float fx = (x + m_p.sizeX * 0.5f) / m_p.cell, fz = (z + m_p.sizeZ * 0.5f) / m_p.cell;
    const int   rr = static_cast<int>(std::ceil(radius / m_p.cell));
    const int   i0 = std::max(0, static_cast<int>(fx) - rr), i1 = std::min(m_nx - 1, static_cast<int>(fx) + rr + 1);
    const int   k0 = std::max(0, static_cast<int>(fz) - rr), k1 = std::min(m_nz - 1, static_cast<int>(fz) + rr + 1);
    for (int k = k0; k <= k1; ++k)
        for (int i = i0; i <= i1; ++i) {
            const float d = std::sqrt((i - fx) * (i - fx) + (k - fz) * (k - fz)) * m_p.cell;
            if (d >= radius) continue;
            const size_t id = static_cast<size_t>(k) * m_nx + i;
            const float  w = depth * (0.5f + 0.5f * std::cos(kPi * d / radius));
            if (m_pressT[id] <= 0.0f) m_press[id] = 0.0f; // 지난 누름이 끝난 칸은 새로
            m_press[id] = std::max(m_press[id], w);
            m_pressT[id] = kPressHold;
        }
}

void WaterRipple::AddDrop(float x, float z, float radius, float depth)
{
    AddStroke(x, z, x, z, radius, depth);
}

void WaterRipple::AddStroke(float x0, float z0, float x1, float z1, float radius, float depth)
{
    if (m_h.empty() || !std::isfinite(radius) || !(radius > 0.0f) || !std::isfinite(depth) || !std::isfinite(x0 + z0 + x1 + z1)) return;
    depth = std::min(std::fabs(depth), m_p.maxHeight);
    radius = std::clamp(radius, m_p.cell, std::min(m_p.sizeX, m_p.sizeZ));
    // 끝점을 수면(+반지름) 범위로 자른다 — 수면과 거의 평행한 시선의 먼 교점이 들어와도 넘치지 않게
    const float ex = m_p.sizeX * 0.5f + radius, ez = m_p.sizeZ * 0.5f + radius;
    x0 = std::clamp(x0, -ex, ex);
    x1 = std::clamp(x1, -ex, ex);
    z0 = std::clamp(z0, -ez, ez);
    z1 = std::clamp(z1, -ez, ez);
    const float len = std::sqrt((x1 - x0) * (x1 - x0) + (z1 - z0) * (z1 - z0));
    const int   n = static_cast<int>(std::ceil(len / std::max(radius * 0.5f, m_p.cell)));
    for (int s = 0; s <= n; ++s) {
        const float t = n ? static_cast<float>(s) / n : 0.0f;
        Stamp(x0 + (x1 - x0) * t, z0 + (z1 - z0) * t, radius, depth);
    }
    m_pressed = true;
}

void WaterRipple::ApplyPress(float elapsed)
{
    // 눌린 칸 (남은 누름 시간 > 0): 그 깊이 아래로만 있게, 위로 솟는 속도는 지운다 (가만히 누르고 있어도 에너지가 쌓이지 않는다)
    const float mh = m_p.maxHeight;
    bool any = false;
    for (size_t i = 0; i < m_h.size(); ++i)
        if (m_pressT[i] > 0.0f) {
            if (m_h[i] > -m_press[i]) m_h[i] = std::max(-m_press[i], -mh);
            m_v[i] = std::min(m_v[i], 0.0f);
            m_pressT[i] -= elapsed;
            any = true;
        }
    m_pressed = any;
}

void WaterRipple::Step(float dt)
{
    if (m_h.empty() || !(dt > 0.0f) || !std::isfinite(dt)) return;
    m_acc = std::min(m_acc + dt, 0.1f); // 0.1 초 넘게 밀린 시간은 버린다
    const float sdt = m_subDt;
    const float c2 = m_p.waveSpeed * m_p.waveSpeed / (m_p.cell * m_p.cell);
    const float decay = std::exp(-m_p.damping * sdt);
    const float visc = 0.08f; // 고정 하위 스텝마다 — 격자 크기 잔떨림 제거 (0.25 미만이면 안정)
    const float mh = m_p.maxHeight;
    if (m_pressed) ApplyPress(0.0f);
    while (m_acc >= sdt) {
        m_acc -= sdt;
        // 라플라시안 (벽: 바깥 칸 = 안쪽 칸 → 반사)
        for (int k = 0; k < m_nz; ++k) {
            const int km = std::max(k - 1, 0), kp = std::min(k + 1, m_nz - 1);
            for (int i = 0; i < m_nx; ++i) {
                const int im = std::max(i - 1, 0), ip = std::min(i + 1, m_nx - 1);
                m_lap[static_cast<size_t>(k) * m_nx + i] = At(im, k) + At(ip, k) + At(i, km) + At(i, kp) - 4.0f * At(i, k);
            }
        }
        for (size_t i = 0; i < m_h.size(); ++i) {
            m_v[i] = (m_v[i] + c2 * m_lap[i] * sdt) * decay;
            m_h[i] += m_v[i] * sdt;
        }
        // 점성 (속도의 라플라시안)
        for (int k = 0; k < m_nz; ++k) {
            const int km = std::max(k - 1, 0), kp = std::min(k + 1, m_nz - 1);
            for (int i = 0; i < m_nx; ++i) {
                const int    im = std::max(i - 1, 0), ip = std::min(i + 1, m_nx - 1);
                const size_t id = static_cast<size_t>(k) * m_nx + i;
                m_lap[id] = m_v[static_cast<size_t>(k) * m_nx + im] + m_v[static_cast<size_t>(k) * m_nx + ip] + m_v[static_cast<size_t>(km) * m_nx + i] +
                            m_v[static_cast<size_t>(kp) * m_nx + i] - 4.0f * m_v[id];
            }
        }
        double sum = 0;
        for (size_t i = 0; i < m_h.size(); ++i) {
            m_v[i] += visc * m_lap[i];
            m_h[i] = std::clamp(m_h[i], -mh, mh);
            sum += m_h[i];
        }
        // 잔물결 층은 평균 높이 0 (전체 수위는 유체가 맡는다). 자른 뒤 빼서 상한에 걸려도 평균이 새지 않게
        const float mean = static_cast<float>(sum / static_cast<double>(m_h.size()));
        for (float& v : m_h) v -= mean;
        if (m_pressed) ApplyPress(sdt);
    }
}

float WaterRipple::Height(float x, float z) const
{
    if (m_h.empty() || !std::isfinite(x) || !std::isfinite(z)) return 0.0f;
    const float fx = std::clamp((x + m_p.sizeX * 0.5f) / m_p.cell, 0.0f, static_cast<float>(m_nx - 1));
    const float fz = std::clamp((z + m_p.sizeZ * 0.5f) / m_p.cell, 0.0f, static_cast<float>(m_nz - 1));
    const int   i = std::min(static_cast<int>(fx), m_nx - 2), k = std::min(static_cast<int>(fz), m_nz - 2);
    const float tx = fx - i, tz = fz - k;
    return (At(i, k) * (1 - tx) + At(i + 1, k) * tx) * (1 - tz) + (At(i, k + 1) * (1 - tx) + At(i + 1, k + 1) * tx) * tz;
}

Vec3 WaterRipple::Normal(float x, float z) const
{
    // 벽에서는 한쪽 차분 (가장자리 바깥을 잘라 기울기가 절반이 되지 않게)
    const float e = m_p.cell, hx = m_p.sizeX * 0.5f, hz = m_p.sizeZ * 0.5f;
    const float xa = std::max(x - e, -hx), xb = std::min(x + e, hx), za = std::max(z - e, -hz), zb = std::min(z + e, hz);
    const float dx = xb > xa ? (Height(xb, z) - Height(xa, z)) / (xb - xa) : 0.0f;
    const float dz = zb > za ? (Height(x, zb) - Height(x, za)) / (zb - za) : 0.0f;
    const Vec3  n{ -dx, 1.0f, -dz };
    return n * (1.0f / Length(n));
}

float WaterRipple::Energy() const
{
    const float c = m_p.waveSpeed;
    double      e = 0;
    for (size_t i = 0; i < m_h.size(); ++i) e += m_h[i] * m_h[i] + (m_v[i] / c) * (m_v[i] / c);
    return static_cast<float>(e * m_p.cell * m_p.cell);
}

} // namespace ce
