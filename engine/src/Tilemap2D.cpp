#include "ce/Tilemap2D.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <climits>
#include <map>
#include <tuple>

#include <box2d/box2d.h>

#include "ce/Asset.h"
#include "ce/DebugDraw.h"
#include "ce/Log.h"
#include "ce/World.h"

namespace ce {

CE_IMPLEMENT_CLASS(Tilemap, "타일맵")
{
    type.Property(&Tilemap::tileset, "tileset", "타일셋 텍스처").Accepts(AssetType::Texture);
    type.Property(&Tilemap::tileWidth, "tileWidth", "타일 너비(px)").Range(1.0f, 4096.0f);
    type.Property(&Tilemap::tileHeight, "tileHeight", "타일 높이(px)").Range(1.0f, 4096.0f);
    type.Property(&Tilemap::cellSize, "cellSize", "칸 크기(m)").Range(0.01f, 1000.0f).Speed(0.01f);
    type.Property(&Tilemap::color, "color", "색 곱하기");
    type.Property(&Tilemap::sortingOrder, "sortingOrder", "그리기 순서").Range(-32768.0f, 32767.0f).Tooltip("클수록 위에 그린다");
    type.EnumProperty(&Tilemap::filter, "filter", "필터", { { 0, "Linear", "부드럽게" }, { 1, "Point", "픽셀 아트" } });
    type.Property(&Tilemap::tiles, "tiles", "칸 데이터").Hidden();
}

CE_IMPLEMENT_CLASS(TilemapCollider2D, "타일맵 충돌체")
{
    type.Require(Tilemap::StaticType());
}

// ─── Tilemap ────────────────────────────────────────────────────────────────

void Tilemap::EnsureParsed() const
{
    if (m_parsedOnce && tiles == m_parsed) return;
    m_cells.clear();
    const char* p = tiles.c_str();
    while (*p) {
        char* end = nullptr;
        const long x = std::strtol(p, &end, 10);
        if (end == p || *end != ',') break;
        p = end + 1;
        const long y = std::strtol(p, &end, 10);
        if (end == p || *end != ',') break;
        p = end + 1;
        const long t = std::strtol(p, &end, 10);
        if (end == p) break;
        p = end;
        if (t >= 0) m_cells[Key(static_cast<int>(x), static_cast<int>(y))] = static_cast<int>(t);
        while (*p == ';' || *p == ' ' || *p == '\n') ++p;
    }
    m_parsed = tiles;
    m_parsedOnce = true;
    ++m_version;
}

void Tilemap::WriteBack()
{
    // 아래 줄부터, 왼쪽부터 (씬 파일 비교·병합이 쉽게 정렬)
    std::map<std::pair<int, int>, int> sorted;
    for (const auto& [key, t] : m_cells) sorted[{ KeyY(key), KeyX(key) }] = t;
    std::string s;
    s.reserve(sorted.size() * 9);
    char buf[48];
    for (const auto& [yx, t] : sorted) {
        const int n = std::snprintf(buf, sizeof(buf), "%d,%d,%d;", yx.second, yx.first, t);
        s.append(buf, static_cast<size_t>(n));
    }
    tiles = std::move(s);
    m_parsed = tiles;
    m_parsedOnce = true;
    ++m_version;
}

int Tilemap::GetTile(int x, int y) const
{
    EnsureParsed();
    auto it = m_cells.find(Key(x, y));
    return it != m_cells.end() ? it->second : -1;
}

bool Tilemap::SetTile(int x, int y, int tile)
{
    EnsureParsed();
    const uint64_t k = Key(x, y);
    auto it = m_cells.find(k);
    if (tile < 0) {
        if (it == m_cells.end()) return false;
        m_cells.erase(it);
    } else {
        if (it != m_cells.end() && it->second == tile) return false;
        m_cells[k] = tile;
    }
    WriteBack();
    return true;
}

int Tilemap::FillRect(int x0, int y0, int x1, int y1, int tile)
{
    EnsureParsed();
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    // 64비트로 세어 INT_MAX 끝점에서의 넘침(무한 루프)을 막고, 한 번에 칠할 칸 수에 상한을 둔다
    constexpr int64_t kMaxCells = int64_t{ 4 } * 1024 * 1024;
    const int64_t w = static_cast<int64_t>(x1) - x0 + 1, h = static_cast<int64_t>(y1) - y0 + 1;
    if (w * h > kMaxCells) {
        CE_LOGW(Scene, "채우기 범위가 너무 큼 (%lld x %lld칸, 최대 %lld칸)", static_cast<long long>(w), static_cast<long long>(h),
                    static_cast<long long>(kMaxCells));
        return 0;
    }
    int changed = 0;
    for (int64_t yy = y0; yy <= y1; ++yy)
        for (int64_t xx = x0; xx <= x1; ++xx) {
            const uint64_t k = Key(static_cast<int>(xx), static_cast<int>(yy));
            auto it = m_cells.find(k);
            if (tile < 0) {
                if (it != m_cells.end()) { m_cells.erase(it); ++changed; }
            } else if (it == m_cells.end() || it->second != tile) {
                m_cells[k] = tile;
                ++changed;
            }
        }
    if (changed) WriteBack();
    return changed;
}

void Tilemap::ClearAll()
{
    EnsureParsed();
    if (m_cells.empty()) return;
    m_cells.clear();
    WriteBack();
}

int Tilemap::TileCount() const
{
    EnsureParsed();
    return static_cast<int>(m_cells.size());
}

void Tilemap::TilesetGrid(int& columns, int& rows) const
{
    columns = rows = 1;
    if (auto tex = AssetManager::Get<TextureAsset>(tileset); tex && tex->width && tex->height) {
        columns = std::max(1, static_cast<int>(tex->width) / std::max(tileWidth, 1));
        rows = std::max(1, static_cast<int>(tex->height) / std::max(tileHeight, 1));
    }
}

void Tilemap::TileUV(int tile, float& u0, float& v0, float& u1, float& v1) const
{
    int cols, rws;
    TilesetGrid(cols, rws);
    const int count = cols * rws;
    const int t = std::clamp(tile, 0, count - 1);
    const int cx = t % cols, cy = t / cols;
    float tw = 1.0f / static_cast<float>(cols), th = 1.0f / static_cast<float>(rws);
    float ox = 0.0f, oy = 0.0f;
    if (auto tex = AssetManager::Get<TextureAsset>(tileset); tex && tex->width && tex->height) {
        // 텍스처 폭이 타일 크기로 나누어떨어지지 않아도 칸 픽셀 그대로
        tw = static_cast<float>(tileWidth) / static_cast<float>(tex->width);
        th = static_cast<float>(tileHeight) / static_cast<float>(tex->height);
        // 이웃 칸이 번져 보이지 않게 아주 조금 안쪽 (1/100 픽셀)
        ox = 0.01f / static_cast<float>(tex->width);
        oy = 0.01f / static_cast<float>(tex->height);
    }
    u0 = static_cast<float>(cx) * tw + ox;
    u1 = static_cast<float>(cx + 1) * tw - ox;
    v0 = static_cast<float>(cy) * th + oy;     // 위
    v1 = static_cast<float>(cy + 1) * th - oy; // 아래
}

void Tilemap::CellAt(float localX, float localY, int& x, int& y) const
{
    const float cs = std::max(cellSize, 1e-4f);
    x = static_cast<int>(std::floor(localX / cs));
    y = static_cast<int>(std::floor(localY / cs));
}

const std::vector<TileRect>& Tilemap::SolidRects() const
{
    EnsureParsed();
    if (m_rectsVersion == m_version) return m_rects;
    m_rectsVersion = m_version;
    m_rects.clear();
    // 1) 줄마다 이어진 구간
    struct Run { int x0, x1, y; };
    std::map<int, std::vector<int>> rowsMap; // y → x 목록
    for (const auto& [key, t] : m_cells) rowsMap[KeyY(key)].push_back(KeyX(key));
    std::vector<Run> runs;
    for (auto& [y, xs] : rowsMap) {
        std::sort(xs.begin(), xs.end());
        int start = xs[0], prev = xs[0];
        for (size_t i = 1; i <= xs.size(); ++i) {
            if (i < xs.size() && xs[i] == prev + 1) { prev = xs[i]; continue; }
            runs.push_back({ start, prev, y });
            if (i < xs.size()) start = prev = xs[i];
        }
    }
    // 2) 바로 위 줄의 같은 폭 구간과 합친다 (runs 는 y 오름차순)
    struct Box { int x0, x1, y0, y1; };
    std::vector<Box> boxes;
    std::map<std::tuple<int, int, int>, size_t> open; // (x0, x1, 다음 y) → boxes 인덱스
    for (const Run& r : runs) {
        auto it = open.find({ r.x0, r.x1, r.y });
        if (it != open.end()) {
            const size_t bi = it->second;
            open.erase(it);
            boxes[bi].y1 = r.y;
            open[{ r.x0, r.x1, r.y + 1 }] = bi;
        } else {
            boxes.push_back({ r.x0, r.x1, r.y, r.y });
            open[{ r.x0, r.x1, r.y + 1 }] = boxes.size() - 1;
        }
    }
    const float cs = cellSize;
    for (const Box& b : boxes)
        m_rects.push_back({ static_cast<float>(b.x0) * cs, static_cast<float>(b.y0) * cs, static_cast<float>(b.x1 + 1) * cs,
                            static_cast<float>(b.y1 + 1) * cs });
    return m_rects;
}

bool Tilemap::GetLocalBounds(Vec3& mn, Vec3& mx) const
{
    EnsureParsed();
    if (m_cells.empty()) return false;
    int x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
    for (const auto& [key, t] : m_cells) {
        x0 = std::min(x0, KeyX(key));
        x1 = std::max(x1, KeyX(key));
        y0 = std::min(y0, KeyY(key));
        y1 = std::max(y1, KeyY(key));
    }
    mn = { static_cast<float>(x0) * cellSize, static_cast<float>(y0) * cellSize, -0.01f };
    mx = { static_cast<float>(x1 + 1) * cellSize, static_cast<float>(y1 + 1) * cellSize, 0.01f };
    return true;
}

void Tilemap::DrawGizmos(DebugLines& lines, bool selected) const
{
    if (!selected) return;
    Vec3 mn, mx;
    if (!GetLocalBounds(mn, mx)) return;
    lines.Box(Owner()->WorldMatrix(), mn, mx, { 0.5f, 0.8f, 1.0f, 0.8f }, true);
}

// ─── TilemapCollider2D ──────────────────────────────────────────────────────

namespace {
PhysicsWorld2D* PhysicsFor(const Component& c)
{
    World* w = c.GetWorld();
    return (w && w->Physics2D().Running()) ? &w->Physics2D() : nullptr;
}
} // namespace

uint64_t TilemapCollider2D::CreateShape(uint64_t /*body*/, const Vec2& /*scale*/) { return 0; } // 여러 모양은 Build 에서

void TilemapCollider2D::BeginPlay()
{
    m_builtVersion = ~0ull;
    Build();
}

void TilemapCollider2D::EndPlay() { Release(false); }

void TilemapCollider2D::Tick(float /*dt*/)
{
    const auto* tm = Owner()->GetComponent<Tilemap>();
    if (tm && tm->Version() != m_builtVersion) Build(); // 실행 중 칸이 바뀜 (스크립트가 SetTile)
}

void TilemapCollider2D::Release(bool rebuilding)
{
    PhysicsWorld2D* p = PhysicsFor(*this);
    if (p) {
        p->ForgetColliderTouches(this, rebuilding); // 칸이 바뀌어 다시 만들 때는 계속 닿아 있으면 알림 없음
        for (uint64_t s : m_shapes) {
            const b2ShapeId id = b2LoadShapeId(s);
            if (b2Shape_IsValid(id)) b2DestroyShape(id, true);
        }
        if (!m_shapes.empty()) {
            p->ShapeAdded(*Owner(), -static_cast<int>(m_shapes.size()));
            if (!rebuilding) p->ReleaseBodyIfUnused(*Owner()); // 다시 만들 때는 몸체 유지
        }
    }
    m_shapes.clear();
    m_shape = 0;
}

void TilemapCollider2D::Build()
{
    Release(true);
    const auto* tm = Owner()->GetComponent<Tilemap>();
    PhysicsWorld2D* p = PhysicsFor(*this);
    if (!tm || !p) return;
    m_builtVersion = tm->Version();
    const auto& rects = tm->SolidRects();
    if (rects.empty()) {
        p->ReleaseBodyIfUnused(*Owner());
        return;
    }
    const uint64_t body = p->AcquireBody(*Owner());
    if (!body) return;
    const Mat4 m = Owner()->WorldMatrix();
    const float sx = std::sqrt(m.m[0] * m.m[0] + m.m[1] * m.m[1] + m.m[2] * m.m[2]);
    const float sy = std::sqrt(m.m[4] * m.m[4] + m.m[5] * m.m[5] + m.m[6] * m.m[6]);
    b2ShapeDef def = b2DefaultShapeDef();
    def.userData = this;
    def.density = std::max(density, 0.0f);
    def.material.friction = std::max(friction, 0.0f);
    def.material.restitution = std::clamp(restitution, 0.0f, 1.0f);
    def.isSensor = isTrigger;
    def.enableSensorEvents = true;
    def.enableContactEvents = true;
    def.filter.categoryBits = 1ull << std::clamp(layer, 0, 31);
    def.filter.maskBits = static_cast<uint64_t>(static_cast<uint32_t>(collidesWith));
    const b2BodyId bid = b2LoadBodyId(body);
    for (const TileRect& r : rects) {
        const float hx = (r.x1 - r.x0) * 0.5f * sx, hy = (r.y1 - r.y0) * 0.5f * sy;
        const b2Vec2 c{ ((r.x0 + r.x1) * 0.5f + offset.x) * sx, ((r.y0 + r.y1) * 0.5f + offset.y) * sy };
        const b2Polygon poly = b2MakeOffsetBox(hx, hy, c, b2Rot_identity);
        m_shapes.push_back(b2StoreShapeId(b2CreatePolygonShape(bid, &def, &poly)));
    }
    m_shape = m_shapes.front();
    p->ShapeAdded(*Owner(), static_cast<int>(m_shapes.size()));
}

void TilemapCollider2D::WorldRects(std::vector<TileRect>& out) const
{
    const auto* tm = Owner()->GetComponent<Tilemap>();
    if (!tm) return;
    const Mat4 m = Owner()->WorldMatrix();
    for (const TileRect& r : tm->SolidRects()) {
        const Vec2 c[4] = { { r.x0, r.y0 }, { r.x1, r.y0 }, { r.x1, r.y1 }, { r.x0, r.y1 } };
        TileRect w{ 1e30f, 1e30f, -1e30f, -1e30f };
        for (const Vec2& q : c) {
            const float x = m.m[0] * (q.x + offset.x) + m.m[4] * (q.y + offset.y) + m.m[12];
            const float y = m.m[1] * (q.x + offset.x) + m.m[5] * (q.y + offset.y) + m.m[13];
            w = { std::min(w.x0, x), std::min(w.y0, y), std::max(w.x1, x), std::max(w.y1, y) };
        }
        out.push_back(w);
    }
}

void TilemapCollider2D::LocalOutline(std::vector<Vec2>& pts) const
{
    Vec3 mn, mx;
    if (!GetLocalBounds(mn, mx)) return;
    pts.push_back({ mn.x, mn.y });
    pts.push_back({ mx.x, mn.y });
    pts.push_back({ mx.x, mx.y });
    pts.push_back({ mn.x, mx.y });
}

bool TilemapCollider2D::GetLocalBounds(Vec3& mn, Vec3& mx) const
{
    const auto* tm = Owner()->GetComponent<Tilemap>();
    return tm && tm->GetLocalBounds(mn, mx);
}

void TilemapCollider2D::DrawGizmos(DebugLines& lines, bool selected) const
{
    const auto* tm = Owner()->GetComponent<Tilemap>();
    if (!tm) return;
    const Mat4 m = Owner()->WorldMatrix();
    const Color col = isTrigger ? (selected ? Color{ 1.0f, 0.85f, 0.2f, 1 } : Color{ 0.75f, 0.58f, 0.12f, 1 })
                                : (selected ? Color{ 0.4f, 1.0f, 0.5f, 1 } : Color{ 0.2f, 0.62f, 0.32f, 1 }); // 불투명 (굵은 선 이음매가 겹쳐도 얼룩 없음)
    for (const TileRect& r : tm->SolidRects()) {
        const Vec3 a = m.TransformPoint({ r.x0 + offset.x, r.y0 + offset.y, 0 }), b = m.TransformPoint({ r.x1 + offset.x, r.y0 + offset.y, 0 });
        const Vec3 c = m.TransformPoint({ r.x1 + offset.x, r.y1 + offset.y, 0 }), d = m.TransformPoint({ r.x0 + offset.x, r.y1 + offset.y, 0 });
        lines.CollisionLine(a, b, col, selected);
        lines.CollisionLine(b, c, col, selected);
        lines.CollisionLine(c, d, col, selected);
        lines.CollisionLine(d, a, col, selected);
    }
}

} // namespace ce
