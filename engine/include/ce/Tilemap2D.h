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

// 자동 타일 (규칙 타일): 지형(terrain) 하나 = 기본 타일 + 이웃 규칙 목록.
//   · 규칙 = 8 이웃 조건 + 결과 타일. 위에서부터 처음 맞는 규칙의 타일을 쓰고, 없으면 기본 타일.
//   · 이웃 순서 (비트 0~7): 왼위 · 위 · 오른위 · 왼 · 오른 · 왼아래 · 아래 · 오른아래 (3x3 을 위 줄부터 읽은 순서, 가운데 뺌)
//   · 조건 문자: '1' 같은 지형 · '0' 같은 지형 아님 · '.' 상관없음
//   · 칸이 어느 지형인지는 칸의 타일 번호가 그 지형의 기본·규칙 타일 중 하나인지로 정한다 (별도 저장 없음 → 일반 칠하기·충돌체 그대로).
//     같은 타일 번호가 여러 지형에 있으면 앞 지형이다
//   · 직렬화 문자열 (Tilemap::autoTiles): 지형마다 한 줄 "이름|기본타일|조건8>타일 조건8>타일 ..."
struct AutoTileRule
{
    uint8_t same = 0;  // 같은 지형이어야 하는 이웃 비트
    uint8_t other = 0; // 같은 지형이면 안 되는 이웃 비트
    int     tile = 0;
    bool Matches(uint8_t neighbours) const { return (neighbours & same) == same && (neighbours & other) == 0; }
    std::string Pattern() const; // "1.0....." 꼴
    static bool Parse(const std::string& pattern, AutoTileRule& out);
};

struct AutoTileTerrain
{
    std::string               name;
    int                       defaultTile = 0;
    std::vector<AutoTileRule> rules;
    int Resolve(uint8_t neighbours) const;
};

enum class AutoTilePreset
{
    Blob4,    // 4방향 16칸: 타일 = 첫 타일 + 마스크 (위 1 · 오른 2 · 아래 4 · 왼 8)
    Row,      // 가로 4칸: 첫 타일 + 0 홀로 · 1 왼끝 · 2 가운데 · 3 오른끝
    Column,   // 세로 4칸: 첫 타일 + 0 홀로 · 1 위끝 · 2 가운데 · 3 아래끝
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
    std::string  autoTiles;            // 자동 타일 지형 목록 (숨김, 위 AutoTileTerrain 형식). 에디터는 Tile Palette 에서 고친다

    // 칸 조작 (tile < 0 = 지우기). 바뀌었으면 true
    int  GetTile(int x, int y) const;
    bool SetTile(int x, int y, int tile);
    int  FillRect(int x0, int y0, int x1, int y1, int tile); // 양 끝 포함, 바뀐 칸 수
    void ClearAll();
    int  TileCount() const;

    // 자동 타일
    const std::vector<AutoTileTerrain>& Terrains() const;
    // autoTiles 문자열로 다시 쓴다. 이름의 '|'·줄바꿈·앞뒤 공백은 지우고, 겹치는 이름은 " 2" 처럼 번호를 붙인다
    void SetTerrains(const std::vector<AutoTileTerrain>& terrains);
    int  FindTerrain(const std::string& name) const;                // 없으면 -1 (앞뒤 공백 무시)
    int  TerrainOfTile(int tile) const;                             // 타일 번호가 속한 지형 (-1 없음)
    // 두 지형 이상이 함께 쓰는 타일 번호 (없으면 -1). 겹치면 소속이 흔들리므로 에디터·MCP 가 막는다
    static int SharedTerrainTile(const std::vector<AutoTileTerrain>& terrains);
    // 새 지형 번호. 다른 지형과 타일 번호가 겹치면 추가하지 않고 -1
    int  AddPresetTerrain(const std::string& name, AutoTilePreset preset, int firstTile);
    // 칸에 지형을 칠한다 (terrain < 0 = 지우기). 칸과 8 이웃 중 지형 칸의 타일을 규칙대로 다시 고른다. 바뀐 칸 수
    int  PaintTerrain(int x, int y, int terrain);
    int  FillRectTerrain(int x0, int y0, int x1, int y1, int terrain);
    // 여러 칸을 한 번에 (문자열 다시 쓰기 한 번). terrain=true 면 value 는 지형 번호, 아니면 타일 번호 (음수 = 지우기).
    // 지형이 있으면 일반 타일을 놓거나 지워도 이웃 지형 칸을 다시 맞춘다. 바뀐 칸 수 (이웃 포함)
    struct CellPaint { int x, y, value; bool terrain; };
    int  PaintCells(const std::vector<CellPaint>& cells);
    // 범위(양 끝 포함) 안 지형 칸을 규칙대로 다시 고른다. 규칙을 바꾼 뒤 쓴다. 바뀐 칸 수
    int  RefreshTerrain(int x0, int y0, int x1, int y1);
    int  RefreshAllTerrain();
    uint8_t TerrainNeighbours(int x, int y, int terrain) const; // 이웃 비트 (같은 지형 = 1)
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
    void EnsureTerrains() const;
    int  TileTerrainCached(int tile) const; // EnsureTerrains 뒤에만
    uint8_t NeighboursCached(int x, int y, int terrain) const; // EnsureParsed·EnsureTerrains 뒤에만
    bool PutCell(int x, int y, int tile); // m_cells 만 바꾼다 (WriteBack 없음)
    int  RefreshCells(int x0, int y0, int x1, int y1); // m_cells 만
    mutable std::vector<AutoTileTerrain> m_terrains;
    mutable std::unordered_map<int, int> m_tileTerrain; // 타일 번호 → 지형
    mutable std::string m_parsedAuto;
    mutable bool        m_autoParsedOnce = false;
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
