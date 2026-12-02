#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "ce/AssetRef.h"
#include "ce/Physics2D.h"
#include "ce/Sprite2D.h"

// 타일맵 (Unity Tilemap + TilemapCollider2D 대응).
//   · 타일셋 = 텍스처 한 장을 tileWidth x tileHeight 픽셀 격자로 나눈 것. 왼쪽 위 칸이 0번, 오른쪽→아래 순.
//   · 칸 (x, y) 는 오브젝트 로컬 [x·cellSize, (x+1)·cellSize] x [y·cellSize, (y+1)·cellSize] 를 덮는다 (+Y 위).
//   · 칸 데이터는 숨은 문자열 속성 tiles ("x,y,번호;...") 로 씬에 저장된다 → 실행 취소·PIE 복제·MCP 가 그대로 동작.

namespace ce {

struct TileRect
{
    float x0, y0, x1, y1;
};

class Tilemap : public Component
{
    CE_CLASS(Tilemap, Component)
public:
    AssetRef     tileset;              // 타일셋 텍스처
    int          tileWidth = 16;       // 타일 한 칸 픽셀
    int          tileHeight = 16;
    float        cellSize = 1.0f;      // 한 칸 월드 크기 (m)
    Color        color{ 1, 1, 1, 1 };
    int          sortingOrder = 0;
    SpriteFilter filter = SpriteFilter::Point;
    std::string  tiles;                // 직렬화용 (숨김). 코드에서는 SetTile/GetTile 을 쓴다

    // 칸 조작 (tile < 0 = 지우기). 바뀌었으면 true
    int  GetTile(int x, int y) const;
    bool SetTile(int x, int y, int tile);
    int  FillRect(int x0, int y0, int x1, int y1, int tile); // 양 끝 포함, 바뀐 칸 수
    void ClearAll();
    int  TileCount() const;
    template <class Fn> void ForEachTile(Fn&& fn) const
    {
        EnsureParsed();
        for (const auto& [key, t] : m_cells) fn(KeyX(key), KeyY(key), t);
    }

    // 타일셋 격자 (텍스처가 없으면 1x1)
    void TilesetGrid(int& columns, int& rows) const;
    void TileUV(int tile, float& u0, float& v0, float& u1, float& v1) const;
    // 로컬 점 → 칸
    void CellAt(float localX, float localY, int& x, int& y) const;
    // 칸이 있는 곳을 가로로 이은 뒤 같은 폭끼리 세로로 합친 사각형 (로컬 m). 충돌체·플랫포머용
    const std::vector<TileRect>& SolidRects() const;
    uint64_t Version() const { EnsureParsed(); return m_version; }

    bool GetLocalBounds(Vec3& mn, Vec3& mx) const override;
    void DrawGizmos(DebugLines& lines, bool selected) const override;

    static uint64_t Key(int x, int y) { return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(y); }
    static int      KeyX(uint64_t k) { return static_cast<int32_t>(static_cast<uint32_t>(k >> 32)); }
    static int      KeyY(uint64_t k) { return static_cast<int32_t>(static_cast<uint32_t>(k & 0xffffffffu)); }

private:
    void EnsureParsed() const;
    void WriteBack(); // m_cells → tiles 문자열
    mutable std::unordered_map<uint64_t, int> m_cells;
    mutable std::string m_parsed;          // m_cells 를 만든 tiles 문자열 (다르면 다시 읽는다)
    mutable bool        m_parsedOnce = false;
    mutable uint64_t    m_version = 0;
    mutable std::vector<TileRect> m_rects;
    mutable uint64_t    m_rectsVersion = ~0ull;
};

// 같은 오브젝트 Tilemap 의 칸을 정적 충돌 사각형으로 만든다 (붙은 칸은 합쳐 모서리 걸림을 줄인다).
// 재질·트리거 설정은 Collider2D 공통 속성. 실행 중 칸이 바뀌면 다음 프레임에 다시 만든다
class TilemapCollider2D : public Collider2D
{
    CE_CLASS(TilemapCollider2D, Collider2D)
public:
    void     BeginPlay() override;
    void     EndPlay() override;
    void     Tick(float dt) override;
    uint64_t CreateShape(uint64_t body, const Vec2& scale) override;
    void     DrawGizmos(DebugLines& lines, bool selected) const override;
    bool     GetLocalBounds(Vec3& mn, Vec3& mx) const override;
    // 월드 XY 사각형 목록 (회전은 경계 상자로 근사) — 플랫포머 이동용
    void     WorldRects(std::vector<TileRect>& out) const;

protected:
    void LocalOutline(std::vector<Vec2>& pts) const override;

private:
    void Build();
    void Release(bool rebuilding);
    std::vector<uint64_t> m_shapes;
    uint64_t m_builtVersion = ~0ull;
};

} // namespace ce
