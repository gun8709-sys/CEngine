#include "ce/FluidSurface.h"

#include <algorithm>
#include <chrono>
#include <cmath>

// 유체 표면 메시: 컨테이너 로컬 밀도장(입자 스플랫) → Surface Nets 등위면.
//   벽 근처 입자는 벽 건너편에 거울상을 같이 스플랫해서 필드가 벽에서 끊기지 않게 하고,
//   벽 밖으로 나간 정점은 벽 평면에 붙인다 (벽에 완전히 붙은 삼각형은 버린다 — 보이지 않는 면).
namespace ce {

namespace {

inline float Clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

struct Rot3
{
    Vec3 c[3];
    Vec3 MulT(const Vec3& v) const { return { Dot(c[0], v), Dot(c[1], v), Dot(c[2], v) }; }
};

Rot3 MakeRot(Quat q)
{
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l > 1e-8f) { q.x /= l; q.y /= l; q.z /= l; q.w /= l; }
    else q = Quat{};
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    Rot3 m;
    m.c[0] = { 1 - 2 * (yy + zz), 2 * (xy + wz), 2 * (xz - wy) };
    m.c[1] = { 2 * (xy - wz), 1 - 2 * (xx + zz), 2 * (yz + wx) };
    m.c[2] = { 2 * (xz + wy), 2 * (yz - wx), 1 - 2 * (xx + yy) };
    return m;
}

} // namespace

size_t FluidSurfaceBuilder::Build(const Fluid& fluid, const FluidSurfaceParams& params, MeshAsset& mesh)
{
    const auto t0 = std::chrono::steady_clock::now();
    mesh.vertices.clear();
    mesh.indices.clear();

    const std::vector<Vec3>& wp = fluid.Positions();
    const size_t N = wp.size();
    const float spacing = fluid.ParticleSpacing();
    const Vec3 half = fluid.ContainerHalf();
    const FluidPose& pose = fluid.ContainerPose();
    const float cell = params.cellSize > 0 ? params.cellSize : spacing * 0.6f;
    const float R = std::max(params.radiusScale, 0.5f) * spacing;
    const float iso = params.isoLevel;

    auto finish = [&]() {
        if (!mesh.vertices.empty()) {
            Vec3 mn{ 1e30f, 1e30f, 1e30f }, mx{ -1e30f, -1e30f, -1e30f };
            for (const SkinnedVertex& v : mesh.vertices) {
                mn.x = std::min(mn.x, v.pos[0]); mn.y = std::min(mn.y, v.pos[1]); mn.z = std::min(mn.z, v.pos[2]);
                mx.x = std::max(mx.x, v.pos[0]); mx.y = std::max(mx.y, v.pos[1]); mx.z = std::max(mx.z, v.pos[2]);
            }
            mesh.boundsMin = mn;
            mesh.boundsMax = mx;
        } else {
            mesh.boundsMin = { 0, 0, 0 }; // 빈 메시는 이전 경계를 끌고 가지 않는다
            mesh.boundsMax = { 0, 0, 0 };
        }
        if (mesh.submeshes.empty()) {
            SubMesh sm;
            sm.name = "water";
            sm.color = { 0.25f, 0.55f, 0.9f, 0.6f };
            mesh.submeshes.push_back(sm);
        }
        mesh.submeshes[0].indexStart = 0;
        mesh.submeshes[0].indexCount = static_cast<uint32_t>(mesh.indices.size());
        ++mesh.revision;
        m_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };

    if (N == 0 || spacing <= 0 || cell <= 0) { finish(); return 0; }

    // 로컬 입자 위치와 AABB
    const Rot3 rot = MakeRot(pose.rot);
    std::vector<Vec3>& lp = m_lp;
    lp.resize(N);
    Vec3 pmn{ 1e30f, 1e30f, 1e30f }, pmx{ -1e30f, -1e30f, -1e30f };
    for (size_t i = 0; i < N; ++i) {
        lp[i] = rot.MulT(wp[i] - pose.pos);
        for (int a = 0; a < 3; ++a) { pmn[a] = std::min(pmn[a], lp[i][a]); pmx[a] = std::max(pmx[a], lp[i][a]); }
    }
    // 격자 영역: 입자 AABB + 기여 반경 + 2칸 (벽을 닫을 때는 컨테이너 ± 2칸 안으로 제한)
    float c = cell;
    Vec3 org;
    int n[3];
    for (;;) {
        for (int a = 0; a < 3; ++a) {
            float lo = pmn[a] - R - 2 * c, hi = pmx[a] + R + 2 * c;
            if (params.closeAtWalls) { lo = std::max(lo, -half[a] - 2 * c); hi = std::min(hi, half[a] + 2 * c); }
            if (hi < lo) hi = lo;
            org[a] = lo;
            n[a] = std::max(static_cast<int>(std::ceil((hi - lo) / c)) + 1, 4);
        }
        if (static_cast<double>(n[0]) * n[1] * n[2] <= 3.0e6) break;
        c *= 1.3f;
    }
    const float inv = 1.0f / c;
    const size_t total = static_cast<size_t>(n[0]) * static_cast<size_t>(n[1]) * static_cast<size_t>(n[2]);
    m_field.assign(total, 0.0f);

    // 정규화: 간격 s 정육면체 격자의 합이 1
    double lat = 0;
    {
        const int k = static_cast<int>(std::ceil(R / spacing));
        for (int z = -k; z <= k; ++z)
            for (int y = -k; y <= k; ++y)
                for (int x = -k; x <= k; ++x) {
                    const float d2 = static_cast<float>(x * x + y * y + z * z) * spacing * spacing;
                    if (d2 < R * R) { const float q = 1.0f - d2 / (R * R); lat += static_cast<double>(q * q * q); }
                }
    }
    const float norm = lat > 0 ? static_cast<float>(1.0 / lat) : 1.0f;
    const float R2 = R * R;

    auto splat = [&](const Vec3& p) {
        int lo[3], hi[3];
        for (int a = 0; a < 3; ++a) {
            lo[a] = std::max(static_cast<int>(std::ceil((p[a] - R - org[a]) * inv)), 0);
            hi[a] = std::min(static_cast<int>(std::floor((p[a] + R - org[a]) * inv)), n[a] - 1);
            if (lo[a] > hi[a]) return;
        }
        for (int z = lo[2]; z <= hi[2]; ++z) {
            const float dz = org.z + static_cast<float>(z) * c - p.z;
            for (int y = lo[1]; y <= hi[1]; ++y) {
                const float dy = org.y + static_cast<float>(y) * c - p.y;
                const float dyz = dy * dy + dz * dz;
                if (dyz >= R2) continue;
                float* row = &m_field[static_cast<size_t>(n[0]) * (static_cast<size_t>(y) + static_cast<size_t>(n[1]) * static_cast<size_t>(z))];
                for (int x = lo[0]; x <= hi[0]; ++x) {
                    const float dx = org.x + static_cast<float>(x) * c - p.x;
                    const float d2 = dx * dx + dyz;
                    if (d2 < R2) { const float q = 1.0f - d2 / R2; row[x] += q * q * q * norm; }
                }
            }
        }
    };
    for (size_t i = 0; i < N; ++i) {
        const Vec3 p = lp[i];
        splat(p);
        if (params.closeAtWalls) {
            bool nearWall[3];
            for (int a = 0; a < 3; ++a) nearWall[a] = (half[a] - std::fabs(p[a])) < R;
            for (int mask = 1; mask < 8; ++mask) {
                bool ok = true;
                Vec3 q = p;
                for (int a = 0; a < 3; ++a)
                    if (mask & (1 << a)) {
                        if (!nearWall[a]) { ok = false; break; }
                        q[a] = (p[a] >= 0 ? 2.0f * half[a] : -2.0f * half[a]) - p[a];
                    }
                if (ok) splat(q);
            }
        }
    }

    // 벽 단면: 벽 바깥 샘플을 0 으로 비우면 등위면이 벽 평면에서 닫힌 면(옆면·바닥면)이 된다. 안쪽 샘플은 거울 스플랫 덕에 벽까지 밀도가 유지된다
    const float wallEps = 1e-5f;
    auto inBox = [&](int a, int i) {
        const float v = org[a] + static_cast<float>(i) * c;
        return v >= -half[a] - wallEps && v <= half[a] + wallEps;
    };
    const bool cap = params.closeAtWalls && params.capWalls;
    if (cap) {
        for (int z = 0; z < n[2]; ++z)
            for (int y = 0; y < n[1]; ++y) {
                const bool yzIn = inBox(1, y) && inBox(2, z);
                float* row = &m_field[static_cast<size_t>(n[0]) * (static_cast<size_t>(y) + static_cast<size_t>(n[1]) * static_cast<size_t>(z))];
                for (int x = 0; x < n[0]; ++x)
                    if (!yzIn || !inBox(0, x)) row[x] = 0.0f;
            }
    }

    auto F = [&](int x, int y, int z) {
        x = std::clamp(x, 0, n[0] - 1);
        y = std::clamp(y, 0, n[1] - 1);
        z = std::clamp(z, 0, n[2] - 1);
        return m_field[static_cast<size_t>(x) + static_cast<size_t>(n[0]) * (static_cast<size_t>(y) + static_cast<size_t>(n[1]) * static_cast<size_t>(z))];
    };
    auto grad = [&](int x, int y, int z) {
        return Vec3{ F(x + 1, y, z) - F(x - 1, y, z), F(x, y + 1, z) - F(x, y - 1, z), F(x, y, z + 1) - F(x, y, z - 1) };
    };

    // Surface Nets: 셀(= 샘플 8개 모서리) 당 정점 하나
    const int cx = n[0] - 1, cy = n[1] - 1, cz = n[2] - 1;
    m_index.assign(static_cast<size_t>(cx) * static_cast<size_t>(cy) * static_cast<size_t>(cz), -1);
    auto cidx = [&](int x, int y, int z) {
        return static_cast<size_t>(x) + static_cast<size_t>(cx) * (static_cast<size_t>(y) + static_cast<size_t>(cy) * static_cast<size_t>(z));
    };

    static const int kEdge[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
    std::vector<Vec3>& vpos = m_vpos;
    std::vector<Vec3>& vnrm = m_vnrm;
    vpos.clear();
    vnrm.clear();
    m_pinBits.clear();
    for (int z = 0; z < cz; ++z)
        for (int y = 0; y < cy; ++y)
            for (int x = 0; x < cx; ++x) {
                float f[8];
                int mask = 0;
                for (int k = 0; k < 8; ++k) {
                    f[k] = F(x + (k & 1), y + ((k >> 1) & 1), z + ((k >> 2) & 1));
                    if (f[k] >= iso) mask |= 1 << k;
                }
                if (mask == 0 || mask == 255) continue;
                Vec3 sum{ 0, 0, 0 }, gs{ 0, 0, 0 };
                int cnt = 0;
                for (int e = 0; e < 12; ++e) {
                    const int a = kEdge[e][0], b = kEdge[e][1];
                    if (((mask >> a) & 1) == ((mask >> b) & 1)) continue;
                    const float t = Clampf((iso - f[a]) / (f[b] - f[a]), 0.0f, 1.0f);
                    const Vec3 pa{ static_cast<float>(x + (a & 1)), static_cast<float>(y + ((a >> 1) & 1)), static_cast<float>(z + ((a >> 2) & 1)) };
                    const Vec3 pb{ static_cast<float>(x + (b & 1)), static_cast<float>(y + ((b >> 1) & 1)), static_cast<float>(z + ((b >> 2) & 1)) };
                    sum += pa + (pb - pa) * t;
                    const Vec3 ga = grad(x + (a & 1), y + ((a >> 1) & 1), z + ((a >> 2) & 1));
                    const Vec3 gb = grad(x + (b & 1), y + ((b >> 1) & 1), z + ((b >> 2) & 1));
                    gs += ga + (gb - ga) * t;
                    ++cnt;
                }
                const float ic = 1.0f / static_cast<float>(cnt);
                m_index[cidx(x, y, z)] = static_cast<int>(vpos.size());
                Vec3 vp = org + sum * (ic * c);
                uint8_t pin = 0;
                if (cap) {
                    // 벽을 가로지르는 셀의 정점은 벽 평면에 고정 (단면이 평평하고 벽과 틈이 없게)
                    const int ci[3] = { x, y, z };
                    for (int a = 0; a < 3; ++a) {
                        const bool ina = inBox(a, ci[a]), inb = inBox(a, ci[a] + 1);
                        if (ina == inb) continue;
                        if (ina) { vp[a] = half[a]; pin |= static_cast<uint8_t>(1 << (a * 2)); }
                        else { vp[a] = -half[a]; pin |= static_cast<uint8_t>(2 << (a * 2)); }
                    }
                }
                m_pinBits.push_back(pin);
                vpos.push_back(vp);
                vnrm.push_back(gs * -1.0f); // 필드는 안쪽이 크므로 바깥 법선 = -기울기
            }

    // 면: 샘플 사이 부호가 바뀌는 모서리마다 사각형 (감김: 기하 법선이 물 바깥)
    std::vector<uint32_t>& tris = m_tris;
    tris.clear();
    auto emit = [&](int x, int y, int z, int axis, bool insideFirst) {
        const int b = (axis + 1) % 3, cc = (axis + 2) % 3; // axis = b × cc
        const int base[3] = { x, y, z };
        static const int off[4][2] = { { -1, -1 }, { 0, -1 }, { 0, 0 }, { -1, 0 } };
        uint32_t q[4];
        for (int k = 0; k < 4; ++k) {
            int p3[3] = { base[0], base[1], base[2] };
            p3[b] += off[k][0];
            p3[cc] += off[k][1];
            if (p3[0] < 0 || p3[1] < 0 || p3[2] < 0 || p3[0] >= cx || p3[1] >= cy || p3[2] >= cz) return;
            const int vi = m_index[cidx(p3[0], p3[1], p3[2])];
            if (vi < 0) return;
            q[k] = static_cast<uint32_t>(vi);
        }
        // 이 순서의 기하 법선은 +axis. 시작 샘플이 안쪽이면 바깥이 +axis 쪽이라 그대로, 아니면 뒤집는다
        if (insideFirst) {
            tris.insert(tris.end(), { q[0], q[1], q[2], q[0], q[2], q[3] });
        } else {
            tris.insert(tris.end(), { q[0], q[2], q[1], q[0], q[3], q[2] });
        }
    };
    for (int z = 0; z < n[2]; ++z)
        for (int y = 0; y < n[1]; ++y)
            for (int x = 0; x < n[0]; ++x) {
                const bool in0 = F(x, y, z) >= iso;
                if (x + 1 < n[0] && (F(x + 1, y, z) >= iso) != in0) emit(x, y, z, 0, in0);
                if (y + 1 < n[1] && (F(x, y + 1, z) >= iso) != in0) emit(x, y, z, 1, in0);
                if (z + 1 < n[2] && (F(x, y, z + 1) >= iso) != in0) emit(x, y, z, 2, in0);
            }

    // 평활 (라플라시안)
    const size_t V = vpos.size();
    if (V > 0 && params.smoothIterations > 0) {
        std::vector<Vec3>& acc = m_acc;
        std::vector<int>& deg = m_deg;
        acc.resize(V);
        deg.resize(V);
        for (int it = 0; it < params.smoothIterations; ++it) {
            std::fill(acc.begin(), acc.end(), Vec3{ 0, 0, 0 });
            std::fill(deg.begin(), deg.end(), 0);
            for (size_t t = 0; t + 2 < tris.size(); t += 3)
                for (size_t k = 0; k < 3; ++k) {
                    const uint32_t a = tris[t + k], b = tris[t + (k + 1) % 3];
                    acc[a] += vpos[b]; ++deg[a];
                    acc[b] += vpos[a]; ++deg[b];
                }
            for (size_t i = 0; i < V; ++i)
                if (deg[i] > 0) {
                    vpos[i] = vpos[i] + (acc[i] * (1.0f / static_cast<float>(deg[i])) - vpos[i]) * 0.5f;
                    // 벽에 고정된 축은 평활로 안쪽으로 끌려오지 않게 되돌린다
                    for (int a = 0; a < 3; ++a) {
                        if (m_pinBits[i] & (1 << (a * 2))) vpos[i][a] = half[a];
                        else if (m_pinBits[i] & (2 << (a * 2))) vpos[i][a] = -half[a];
                    }
                }
        }
    }

    // 벽 평면에 붙이기
    std::vector<uint8_t>& wallBits = m_wallBits;
    wallBits.assign(V, 0);
    if (params.closeAtWalls) {
        for (size_t i = 0; i < V; ++i)
            for (int a = 0; a < 3; ++a) {
                if (vpos[i][a] >= half[a]) { vpos[i][a] = half[a]; wallBits[i] |= static_cast<uint8_t>(1 << (a * 2)); }
                else if (vpos[i][a] <= -half[a]) { vpos[i][a] = -half[a]; wallBits[i] |= static_cast<uint8_t>(2 << (a * 2)); }
            }
    }

    // 정점 압축 (벽에 완전히 붙은 삼각형과 안 쓰는 정점 제거)
    std::vector<int>& remap = m_remap;
    remap.assign(V, -1);
    int used = 0;
    for (size_t t = 0; t + 2 < tris.size(); t += 3) {
        const uint32_t a = tris[t], b = tris[t + 1], d = tris[t + 2];
        if (!cap && (wallBits[a] & wallBits[b] & wallBits[d])) continue;
        if (a == b || b == d || a == d) continue;
        for (size_t k = 0; k < 3; ++k) {
            const uint32_t v = tris[t + k];
            if (remap[v] < 0) remap[v] = used++;
            mesh.indices.push_back(static_cast<uint32_t>(remap[v]));
        }
    }
    mesh.vertices.resize(static_cast<size_t>(used));
    const Vec3 full = half * 2.0f;
    for (size_t i = 0; i < V; ++i) {
        if (remap[i] < 0) continue;
        SkinnedVertex& sv = mesh.vertices[static_cast<size_t>(remap[i])];
        const Vec3 nn = Normalize(vnrm[i]);
        sv.pos[0] = vpos[i].x; sv.pos[1] = vpos[i].y; sv.pos[2] = vpos[i].z;
        sv.normal[0] = nn.x; sv.normal[1] = nn.y; sv.normal[2] = nn.z;
        sv.uv[0] = full.x > 0 ? vpos[i].x / full.x + 0.5f : 0.0f;
        sv.uv[1] = full.z > 0 ? vpos[i].z / full.z + 0.5f : 0.0f;
        sv.bones[0] = sv.bones[1] = sv.bones[2] = sv.bones[3] = 0;
        sv.weights[0] = 1; sv.weights[1] = sv.weights[2] = sv.weights[3] = 0;
    }
    finish();
    return mesh.vertices.size();
}

} // namespace ce
