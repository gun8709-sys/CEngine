#include "ce/WaterVolume.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "ce/WaterRipple.h"

namespace ce {

namespace {

// 분리형 가우스 평활 (정규화는 호출자가 가중치 배열을 같이 평활해서 한다). 가장자리는 0 으로 본다
// 정규화 가우스 커널 (반경 r = 3σ 올림, 길이 2r+1)
void MakeKernel(std::vector<float>& k, float sigmaCells)
{
    const int r = std::max(1, static_cast<int>(std::ceil(sigmaCells * 3.0f)));
    k.assign(static_cast<size_t>(2 * r + 1), 0.0f);
    float sum = 0;
    for (int i = -r; i <= r; ++i) sum += (k[static_cast<size_t>(i + r)] = std::exp(-0.5f * static_cast<float>(i * i) / (sigmaCells * sigmaCells)));
    for (float& v : k) v /= sum;
}

// 커널은 호출자가 캐시해 넘긴다 (프레임당 힙 할당 방지)
void BlurSeparable(std::vector<float>& a, std::vector<float>& tmp, const std::vector<float>& k, int n)
{
    const int r = static_cast<int>(k.size() / 2);
    tmp.assign(a.size(), 0.0f);
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            float s = 0;
            for (int i = -r; i <= r; ++i) {
                const int xx = x + i;
                if (xx >= 0 && xx < n) s += a[static_cast<size_t>(z * n + xx)] * k[static_cast<size_t>(i + r)];
            }
            tmp[static_cast<size_t>(z * n + x)] = s;
        }
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            float s = 0;
            for (int i = -r; i <= r; ++i) {
                const int zz = z + i;
                if (zz >= 0 && zz < n) s += tmp[static_cast<size_t>(zz * n + x)] * k[static_cast<size_t>(i + r)];
            }
            a[static_cast<size_t>(z * n + x)] = s;
        }
}

SkinnedVertex MakeVertex(const Vec3& p, const Vec3& n, float u)
{
    SkinnedVertex v{};
    v.pos[0] = p.x; v.pos[1] = p.y; v.pos[2] = p.z;
    v.normal[0] = n.x; v.normal[1] = n.y; v.normal[2] = n.z;
    v.uv[0] = u;
    v.weights[0] = 1.0f;
    return v;
}

} // namespace

size_t WaterVolumeBuilder::Build(const std::vector<Vec3>& particles, const Mat4& M, const WaterVolumeParams& p,
                                 const std::function<float(float, float)>& terrain, const WaterRipple* ripple, MeshAsset& mesh, WaterShading* shading)
{
    const auto t0 = std::chrono::steady_clock::now();
    const Vec3 hb = p.boxHalf;
    const Vec3 ax = M.GetAxis(0), ay = M.GetAxis(1), az = M.GetAxis(2), org = M.GetTranslation();
    m_rest = p.restLevel;

    // ── 1) 월드 수평 격자에 입자 상단 높이 표본 ──
    const float radius = Length(hb) + 0.05f;
    m_wCell = std::max(p.sampleCell, 0.01f);
    m_wn = std::max(8, static_cast<int>(std::ceil(2.0f * radius / m_wCell)));
    m_wOrgX = org.x - radius;
    m_wOrgZ = org.z - radius;
    const size_t WN = static_cast<size_t>(m_wn) * static_cast<size_t>(m_wn);
    m_top1.assign(WN, -1e9f);
    m_top2.assign(WN, -1e9f);
    m_top3.assign(WN, -1e9f);
    m_cnt.assign(WN, 0.0f);
    // 입자 간격(보통 10 cm 안팎)이 표본 격자(5 cm)보다 성기므로, 입자 한 개가 반경 captureRadius 안의 칸에 모두 «상단 후보» 로 번진다 (그 칸 기둥의 최고 입자 = 표면 높이)
    const float capR = std::max(p.particleSpacing * 0.9f, m_wCell * 1.5f);
    const int capCells = static_cast<int>(std::ceil(capR / m_wCell));
    for (const Vec3& q : particles) {
        const int ix0 = static_cast<int>(std::floor((q.x - m_wOrgX) / m_wCell)), iz0 = static_cast<int>(std::floor((q.z - m_wOrgZ) / m_wCell));
        for (int dz = -capCells; dz <= capCells; ++dz)
            for (int dx = -capCells; dx <= capCells; ++dx) {
                const int ix = ix0 + dx, iz = iz0 + dz;
                if (ix < 0 || iz < 0 || ix >= m_wn || iz >= m_wn) continue;
                const float cx = m_wOrgX + (static_cast<float>(ix) + 0.5f) * m_wCell - q.x, cz = m_wOrgZ + (static_cast<float>(iz) + 0.5f) * m_wCell - q.z;
                if (cx * cx + cz * cz > capR * capR) continue;
                const size_t c = static_cast<size_t>(iz) * static_cast<size_t>(m_wn) + static_cast<size_t>(ix);
                m_cnt[c] += 1.0f;
                if (q.y > m_top1[c]) { m_top3[c] = m_top2[c]; m_top2[c] = m_top1[c]; m_top1[c] = q.y; }
                else if (q.y > m_top2[c]) { m_top3[c] = m_top2[c]; m_top2[c] = q.y; }
                else if (q.y > m_top3[c]) m_top3[c] = q.y;
            }
    }
    const float surfOffset = p.particleSpacing * p.surfaceOffsetScale; // 최상단 입자 중심 → 수면 (입자 반 칸 정도 위)
    auto cellX = [&](int ix) { return m_wOrgX + (static_cast<float>(ix) + 0.5f) * m_wCell; };
    auto cellZ = [&](int iz) { return m_wOrgZ + (static_cast<float>(iz) + 0.5f) * m_wCell; };
    // 위 3 입자 평균 (물보라로 튄 외톨이 입자 하나가 수면을 끌어올리지 않게). 3 개 미만인 칸(물보라)은 최상단을 쓰되 가중치를 낮춘다
    auto cellH = [&](size_t c) { return (m_cnt[c] >= 3.0f ? (m_top1[c] + m_top2[c] + m_top3[c]) * (1.0f / 3.0f) : m_top1[c]) + surfOffset; };
    auto cellW = [&](size_t c) { return m_cnt[c] >= 6.0f ? 1.0f : (m_cnt[c] >= 3.0f ? 0.6f : 0.08f); };

    // ── 2) 강건한 평면 맞춤 y = c0 + a x + b z (이상치 제거 두 번) ──
    double pa = 0, pb = 0, pc = static_cast<double>(M.TransformPoint({ 0, m_rest, 0 }).y);
    {
        float tol = 1e9f;
        for (int iter = 0; iter < 3; ++iter) {
            double sw = 0, sx = 0, sz = 0, st = 0, sxx = 0, szz = 0, sxz = 0, sxt = 0, szt = 0;
            for (int iz = 0; iz < m_wn; ++iz)
                for (int ix = 0; ix < m_wn; ++ix) {
                    const size_t c = static_cast<size_t>(iz) * static_cast<size_t>(m_wn) + static_cast<size_t>(ix);
                    if (m_cnt[c] < 3.0f) continue;
                    const double x = cellX(ix) - org.x, z = cellZ(iz) - org.z, t = cellH(c);
                    if (iter > 0 && std::fabs(t - (pc + pa * x + pb * z)) > tol) continue;
                    const double w = static_cast<double>(cellW(c));
                    sw += w; sx += w * x; sz += w * z; st += w * t;
                    sxx += w * x * x; szz += w * z * z; sxz += w * x * z; sxt += w * x * t; szt += w * z * t;
                }
            if (sw < 6.0) break;
            // 정규방정식 [sw sx sz; sx sxx sxz; sz sxz szz] [c a b]^T = [st sxt szt]^T (크래머)
            const double d = sw * (sxx * szz - sxz * sxz) - sx * (sx * szz - sxz * sz) + sz * (sx * sxz - sxx * sz);
            if (std::fabs(d) < 1e-9) break;
            const double dc = st * (sxx * szz - sxz * sxz) - sx * (sxt * szz - sxz * szt) + sz * (sxt * sxz - sxx * szt);
            const double da = sw * (sxt * szz - sxz * szt) - st * (sx * szz - sxz * sz) + sz * (sx * szt - sxt * sz);
            const double db = sw * (sxx * szt - sxt * sxz) - sx * (sx * szt - sxt * sz) + st * (sx * sxz - sxx * sz);
            pc = dc / d; pa = da / d; pb = db / d;
            tol = iter == 0 ? 0.10f : 0.05f;
        }
        // org 기준 좌표로 맞췄으므로 월드 원점 기준 c0 로 바꾼다
        pc = pc - pa * org.x - pb * org.z;
    }
    float A = static_cast<float>(pa), B = static_cast<float>(pb), C0 = static_cast<float>(pc);
    // 정지 상태 평탄화 (restFlatten > 0): 입자 높이장의 잔 떨림(수 cm)은 평면 기울기·수위 오프셋·잔차 모두 «작으면 0, 크면 그대로» 로 부드럽게 걸러
    // 가만히 있을 때는 정확히 수평인 수위 평면이 되고, 흔들림·출렁임이 커지면 높이장 그대로 나타난다 (경계에서 연속)
    const float flat = std::max(p.restFlatten, 0.0f);
    auto gate = [](float v, float d0, float d1) {
        const float t = std::clamp((std::fabs(v) - d0) / std::max(d1 - d0, 1e-6f), 0.0f, 1.0f);
        return v * (t * t * (3.0f - 2.0f * t));
    };
    if (flat > 0.0f) {
        const float restWorldY = M.TransformPoint({ 0, m_rest, 0 }).y;
        const float yOrg = C0 + A * org.x + B * org.z;
        A = gate(A, 0.8f * flat, 2.4f * flat);
        B = gate(B, 0.8f * flat, 2.4f * flat);
        C0 = restWorldY + gate(yOrg - restWorldY, flat, 3.0f * flat) - A * org.x - B * org.z;
    }

    // ── 3) 평면 대비 잔차를 정규화 가우스 합성곱으로 평활 (빈 칸은 0 쪽으로 서서히) ──
    m_res.assign(WN, 0.0f);
    m_wgt.assign(WN, 0.0f);
    for (int iz = 0; iz < m_wn; ++iz)
        for (int ix = 0; ix < m_wn; ++ix) {
            const size_t c = static_cast<size_t>(iz) * static_cast<size_t>(m_wn) + static_cast<size_t>(ix);
            if (m_cnt[c] < 1.0f) continue;
            const float w = cellW(c);
            m_res[c] = (cellH(c) - (C0 + A * cellX(ix) + B * cellZ(iz))) * w;
            m_wgt[c] = w;
        }
    const float sigma = std::max(p.smoothSigma, 0.6f * p.particleSpacing) / m_wCell;
    if (m_kernel.empty() || sigma != m_kernelSigma) { MakeKernel(m_kernel, sigma); m_kernelSigma = sigma; }
    BlurSeparable(m_res, m_tmpA, m_kernel, m_wn);
    BlurSeparable(m_wgt, m_tmpA, m_kernel, m_wn);
    m_residualMax = 0;
    for (size_t c = 0; c < WN; ++c) {
        m_res[c] = m_res[c] / std::max(m_wgt[c], 0.25f);
        if (flat > 0.0f) m_res[c] = gate(m_res[c], flat, 3.0f * flat);
        m_residualMax = std::max(m_residualMax, std::fabs(m_res[c]));
    }
    auto residualAt = [&](float x, float z) {
        const float fx = (x - m_wOrgX) / m_wCell - 0.5f, fz = (z - m_wOrgZ) / m_wCell - 0.5f;
        const int ix = static_cast<int>(std::floor(fx)), iz = static_cast<int>(std::floor(fz));
        if (ix < 0 || iz < 0 || ix + 1 >= m_wn || iz + 1 >= m_wn) return 0.0f;
        const float tx = fx - static_cast<float>(ix), tz = fz - static_cast<float>(iz);
        auto R = [&](int i, int k) { return m_res[static_cast<size_t>(k) * static_cast<size_t>(m_wn) + static_cast<size_t>(i)]; };
        return (R(ix, iz) * (1 - tx) + R(ix + 1, iz) * tx) * (1 - tz) + (R(ix, iz + 1) * (1 - tx) + R(ix + 1, iz + 1) * tx) * tz;
    };

    // ── 4) 로컬 (x,z) 격자마다 수면 y 를 푼다 ──
    const float dx0 = 2.0f * hb.x / static_cast<float>(std::max(2, static_cast<int>(std::lround(2.0f * hb.x / std::max(p.meshCell, 0.01f)))));
    const float dz0 = 2.0f * hb.z / static_cast<float>(std::max(2, static_cast<int>(std::lround(2.0f * hb.z / std::max(p.meshCell, 0.01f)))));
    m_nx = static_cast<int>(std::lround(2.0f * hb.x / dx0)) + 1;
    m_nz = static_cast<int>(std::lround(2.0f * hb.z / dz0)) + 1;
    m_x0 = -hb.x;
    m_z0 = -hb.z;
    m_cell = dx0;
    m_dz = dz0;
    m_y.assign(static_cast<size_t>(m_nx) * static_cast<size_t>(m_nz), 0.0f);
    const float denMin = 0.2f;
    // den = 로컬 y 를 따라 1 m 가면 (월드 높이 - 수면 평면 높이) 가 변하는 양. 상수라 상자 전체가 같은 부호:
    //   den>0 → 물은 로컬 y 아래쪽 [-hb.y, 수면], den<0 (90° 넘게 기울임·뒤집힘) → 위쪽 [수면, +hb.y]. 부호는 보존하고 크기만 denMin 으로 묶는다
    const float denRaw = ay.y - A * ay.x - B * ay.z;
    const bool flip = denRaw < 0.0f;
    const float den = flip ? std::min(denRaw, -denMin) : std::max(denRaw, denMin);
    for (int k = 0; k < m_nz; ++k)
        for (int i = 0; i < m_nx; ++i) {
            const float x = m_x0 + static_cast<float>(i) * dx0, z = m_z0 + static_cast<float>(k) * dz0;
            const float baseW = org.x + ax.x * x + az.x * z, baseWz = org.z + ax.z * x + az.z * z, baseY = org.y + ax.y * x + az.y * z;
            float y = (C0 + A * baseW + B * baseWz - baseY) / den; // 평면과 만나는 y
            for (int it = 0; it < 3; ++it) {
                const float wx = baseW + ay.x * y, wz = baseWz + ay.z * y, wy = baseY + ay.y * y;
                const float target = C0 + A * wx + B * wz + residualAt(wx, wz);
                y += (target - wy) / den;
            }
            if (ripple) y += ripple->Height(x, z) * p.rippleGain;
            m_y[static_cast<size_t>(k) * static_cast<size_t>(m_nx) + static_cast<size_t>(i)] = std::clamp(y, -hb.y, hb.y);
        }
    auto Y = [&](int i, int k) { return m_y[static_cast<size_t>(std::clamp(k, 0, m_nz - 1)) * static_cast<size_t>(m_nx) + static_cast<size_t>(std::clamp(i, 0, m_nx - 1))]; };

    // ── 5) 메시 ──
    std::vector<SkinnedVertex>& V = mesh.vertices;
    std::vector<uint32_t>& I = mesh.indices;
    V.clear();
    I.clear();
    const float floorEps = 0.001f;
    // 닫는 쪽 면(벽 끝·바닥)의 높이: 정상은 -hb.y, 뒤집힘은 +hb.y
    const float capY = flip ? hb.y : -hb.y;
    auto hasWater = [&](float y) { return flip ? y < hb.y - floorEps : y > -hb.y + floorEps; };
    // 윗면 (뒤집힘이면 수면이 아래를 보므로 법선·감김 방향을 반전)
    for (int k = 0; k < m_nz; ++k)
        for (int i = 0; i < m_nx; ++i) {
            const float gx = (Y(i + 1, k) - Y(i - 1, k)) / (static_cast<float>(std::min(i + 1, m_nx - 1) - std::max(i - 1, 0)) * dx0);
            const float gz = (Y(i, k + 1) - Y(i, k - 1)) / (static_cast<float>(std::min(k + 1, m_nz - 1) - std::max(k - 1, 0)) * dz0);
            const Vec3 nTop = Normalize(Vec3{ -gx, 1.0f, -gz });
            V.push_back(MakeVertex({ m_x0 + static_cast<float>(i) * dx0, Y(i, k), m_z0 + static_cast<float>(k) * dz0 }, flip ? nTop * -1.0f : nTop, 1.0f));
        }
    for (int k = 0; k + 1 < m_nz; ++k)
        for (int i = 0; i + 1 < m_nx; ++i) {
            const float y00 = Y(i, k), y10 = Y(i + 1, k), y01 = Y(i, k + 1), y11 = Y(i + 1, k + 1);
            if (!hasWater(flip ? std::min(std::min(y00, y10), std::min(y01, y11)) : std::max(std::max(y00, y10), std::max(y01, y11)))) continue; // 물 없는 칸
            const uint32_t a = static_cast<uint32_t>(k * m_nx + i), b = a + 1, c = a + static_cast<uint32_t>(m_nx), d = c + 1;
            if (flip) I.insert(I.end(), { a, b, c, b, d, c });
            else I.insert(I.end(), { a, c, b, b, c, d });
        }
    // 옆면 4개 (벽까지, 지형이 있으면 지형 높이까지). 윗변은 윗면과 같은 높이
    auto addWall = [&](int count, const std::function<Vec3(int)>& topAt, const std::function<float(int)>& floorAt, const Vec3& n) {
        const uint32_t base = static_cast<uint32_t>(V.size());
        // 감김: 격자 진행 방향이 +x(+z 벽)·-z 방향 법선에 따라 달라 -z·+x 벽은 반대로 감아야 바깥을 향한다. 뒤집힘이면 위아래가 바뀌어 한 번 더 반전
        const bool rev = (n.z < 0.0f || n.x > 0.0f) != flip;
        for (int s = 0; s < count; ++s) {
            Vec3 t = topAt(s);
            const float fl = flip ? std::max(hb.y, t.y) : std::min(std::max(floorAt(s), -hb.y), t.y);
            V.push_back(MakeVertex(t, n, 0.0f));
            V.push_back(MakeVertex({ t.x, fl, t.z }, n, 0.0f));
        }
        for (int s = 0; s + 1 < count; ++s) {
            const uint32_t a = base + static_cast<uint32_t>(s) * 2, b = a + 1, c = a + 2, d = a + 3;
            if (std::fabs(V[a].pos[1] - V[b].pos[1]) < 1e-4f && std::fabs(V[c].pos[1] - V[d].pos[1]) < 1e-4f) continue; // 높이 0
            if (rev) I.insert(I.end(), { a, c, b, c, d, b });
            else I.insert(I.end(), { a, b, c, c, b, d });
        }
    };
    auto terrainAt = [&](float x, float z) { return terrain && !flip ? terrain(x, z) : -hb.y; };
    if (!p.surfaceOnly) {
    addWall(m_nx, [&](int i) { return Vec3{ m_x0 + static_cast<float>(i) * dx0, Y(i, m_nz - 1), hb.z }; }, [&](int i) { return terrainAt(m_x0 + static_cast<float>(i) * dx0, hb.z); }, { 0, 0, 1 });
    addWall(m_nx, [&](int i) { return Vec3{ m_x0 + static_cast<float>(i) * dx0, Y(i, 0), -hb.z }; }, [&](int i) { return terrainAt(m_x0 + static_cast<float>(i) * dx0, -hb.z); }, { 0, 0, -1 });
    addWall(m_nz, [&](int k) { return Vec3{ hb.x, Y(m_nx - 1, k), m_z0 + static_cast<float>(k) * dz0 }; }, [&](int k) { return terrainAt(hb.x, m_z0 + static_cast<float>(k) * dz0); }, { 1, 0, 0 });
    addWall(m_nz, [&](int k) { return Vec3{ -hb.x, Y(0, k), m_z0 + static_cast<float>(k) * dz0 }; }, [&](int k) { return terrainAt(-hb.x, m_z0 + static_cast<float>(k) * dz0); }, { -1, 0, 0 });
    // 바닥 (성긴 격자, 지형에 덮이거나 물이 없는 칸은 뺀다)
    {
        const int stride = 4;
        const uint32_t base = static_cast<uint32_t>(V.size());
        const int fx = (m_nx - 1 + stride - 1) / stride, fz = (m_nz - 1 + stride - 1) / stride;
        for (int k = 0; k <= fz; ++k)
            for (int i = 0; i <= fx; ++i)
                V.push_back(MakeVertex({ m_x0 + std::min(static_cast<float>(i * stride), static_cast<float>(m_nx - 1)) * dx0, capY,
                                         m_z0 + std::min(static_cast<float>(k * stride), static_cast<float>(m_nz - 1)) * dz0 }, { 0, flip ? 1.0f : -1.0f, 0 }, 0.0f));
        for (int k = 0; k < fz; ++k)
            for (int i = 0; i < fx; ++i) {
                const int ci = std::min(i * stride + stride / 2, m_nx - 1), ck = std::min(k * stride + stride / 2, m_nz - 1);
                const float cx = m_x0 + static_cast<float>(ci) * dx0, cz = m_z0 + static_cast<float>(ck) * dz0;
                if (!hasWater(Y(ci, ck))) continue;
                if (terrainAt(cx, cz) > -hb.y + 0.01f) continue;
                const uint32_t a = base + static_cast<uint32_t>(k * (fx + 1) + i), b = a + 1, c = a + static_cast<uint32_t>(fx + 1), d = c + 1;
                if (flip) I.insert(I.end(), { a, c, b, b, c, d });
                else I.insert(I.end(), { a, b, c, b, d, c });
            }
    }
    } // !surfaceOnly
    if (mesh.submeshes.empty()) {
        SubMesh sm;
        sm.name = "water";
        mesh.submeshes.push_back(sm);
    }
    mesh.submeshes[0].indexStart = 0;
    mesh.submeshes[0].indexCount = static_cast<uint32_t>(I.size());
    mesh.boundsMin = { -hb.x, -hb.y, -hb.z };
    mesh.boundsMax = { hb.x, hb.y, hb.z };
    ++mesh.revision;

    // ── 6) 셰이더용 부피 ──
    if (shading) {
        shading->boxHalf = hb;
        const Vec3 nw = Normalize(Vec3{ -A, 1.0f, -B });
        const Vec3 nl{ Dot(ax, nw), Dot(ay, nw), Dot(az, nw) };
        const Vec3 q{ org.x, C0 + A * org.x + B * org.z, org.z };
        const Vec3 qr = q - org;
        const Vec3 ql{ Dot(ax, qr), Dot(ay, qr), Dot(az, qr) };
        shading->planeN = nl;
        shading->planeD = Dot(nl, ql);
    }
    m_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return V.size();
}

float WaterVolumeBuilder::SurfaceY(float x, float z) const
{
    if (m_y.empty()) return m_rest;
    const float fx = std::clamp((x - m_x0) / m_cell, 0.0f, static_cast<float>(m_nx - 1)), fz = std::clamp((z - m_z0) / m_dz, 0.0f, static_cast<float>(m_nz - 1));
    const int i = std::min(static_cast<int>(fx), m_nx - 2), k = std::min(static_cast<int>(fz), m_nz - 2);
    const float tx = fx - static_cast<float>(i), tz = fz - static_cast<float>(k);
    auto Y = [&](int a, int b) { return m_y[static_cast<size_t>(b) * static_cast<size_t>(m_nx) + static_cast<size_t>(a)]; };
    return (Y(i, k) * (1 - tx) + Y(i + 1, k) * tx) * (1 - tz) + (Y(i, k + 1) * (1 - tx) + Y(i + 1, k + 1) * tx) * tz;
}

} // namespace ce
