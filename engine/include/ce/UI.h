#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "ce/GameObject.h"
#include "ce/Math.h"

// ─────────────────────────────────────────────────────────────────────────────
// 게임 UI (화면 위 2D). 구조는 Unity uGUI 처럼 게임 오브젝트 + 컴포넌트, 좌표 규칙은 UE UMG 처럼 왼쪽 위 (0,0)·아래로 +y.
//
//   UICanvas (루트)          화면 전체. 기준 해상도로 크기를 맞춘다 (CanvasScaler 대응)
//    └ UIRect + UIImage      앵커·피벗·위치·크기로 영역을 정하고 그 안에 그린다
//       └ UIRect + UIText
//    └ UIRect + UIButton     클릭하면 eventName 으로 이벤트 발생 → world.UI().Subscribe(...)
//
// 영역 계산 (RectTransform 과 같은 식): 부모 영역에서 앵커 min/max 로 기준 사각형을 잡고,
//   폭 = 기준폭 + size.x, 기준점 = lerp(기준, pivot) + position, 왼쪽 = 기준점 - 폭·pivot.x
//   앵커 min == max 면 size 가 곧 폭·높이, 늘이기 앵커(0,0)-(1,1) 이면 size 는 여백(음수면 안쪽).
// 단위는 캔버스 단위(기준 해상도 픽셀). 실제 화면 픽셀 = 단위 × 캔버스 배율.
// ─────────────────────────────────────────────────────────────────────────────

namespace ce {

class World;
class TextureAsset;
// 화면 UI 루트. 여러 개면 sortOrder 가 큰 것이 위에 그려진다
class UICanvas : public Component
{
    CE_CLASS(UICanvas, Component)
public:
    Vec2  referenceSize{ 1920, 1080 }; // 기준 해상도
    float matchWidthOrHeight = 0.5f;   // 0 = 폭 기준, 1 = 높이 기준 (로그 보간)
    int   sortOrder = 0;
    bool  showCursor = false;          // 켜져 있으면 플레이 중 마우스 커서를 보이고 시점 조작을 멈춘다 (메뉴 화면)

    float ScaleFor(float screenW, float screenH) const;
};

// UI 영역 (RectTransform 대응). 없으면 부모 영역을 그대로 쓴다
class UIRect : public Component
{
    CE_CLASS(UIRect, Component)
public:
    Vec2 anchorMin{ 0.5f, 0.5f };
    Vec2 anchorMax{ 0.5f, 0.5f };
    Vec2 pivot{ 0.5f, 0.5f };
    Vec2 position{ 0, 0 };
    Vec2 size{ 200, 60 };
};

enum class UIAlignH { Left, Center, Right };
enum class UIAlignV { Top, Middle, Bottom };

// 단색·텍스처 사각형 (둥근 모서리)
class UIImage : public Component
{
    CE_CLASS(UIImage, Component)
public:
    Color    color{ 1, 1, 1, 1 };
    AssetRef texture;              // 비우면 단색
    std::shared_ptr<TextureAsset> runtimeTexture; // 코드가 만든 텍스처 (저장·직렬화 안 함). texture 보다 우선, 있으면 이 그림을 영역에 늘여 그린다 (예: 미리보기 썸네일)
    float    cornerRadius = 0.0f;  // 캔버스 단위
    std::string sprite;            // 텍스처 슬라이스 이름 (비우면 텍스처 전체)
    bool     sliced = false;       // 9-슬라이스: 슬라이스 테두리는 그대로, 가운데만 늘인다 (패널·버튼 틀)
    float    borderScale = 1.0f;   // 테두리 픽셀 → 캔버스 단위 배율
    bool     raycastTarget = true; // 마우스를 가로막는다 (뒤의 게임 화면 클릭 방지)
};

// 글자 (UTF-8, 한글 지원). 기본 글꼴은 Noto Sans KR
class UIText : public Component
{
    CE_CLASS(UIText, Component)
public:
    std::string text = "텍스트";
    float       fontSize = 32.0f;  // 캔버스 단위
    Color       color{ 1, 1, 1, 1 };
    UIAlignH    alignH = UIAlignH::Center;
    UIAlignV    alignV = UIAlignV::Middle;
    bool        wrap = true;       // 영역 폭에서 줄바꿈
    float       lineSpacing = 1.2f;
};

// 버튼: 배경을 상태 색으로 그리고 클릭 이벤트를 낸다. 글자는 자식 UIText 로
class UIButton : public Component
{
    CE_CLASS(UIButton, Component)
public:
    bool        interactable = true;
    Color       normalColor{ 0.20f, 0.24f, 0.32f, 0.92f };
    Color       hoverColor{ 0.28f, 0.36f, 0.50f, 0.96f };
    Color       pressedColor{ 0.14f, 0.18f, 0.26f, 1.0f };
    Color       disabledColor{ 0.25f, 0.25f, 0.25f, 0.5f };
    float       cornerRadius = 10.0f;
    std::string eventName = "click"; // UI 이벤트 이름 (world.UI().Subscribe 로 받는다)

    std::function<void(UIButton&)> onClick; // 코드에서 직접 연결 (직렬화 안 됨)

    // 실행 중 상태 (직렬화 안 됨)
    bool hovered = false, pressed = false;
    Color CurrentColor() const;
};

enum class UIFillDirection { LeftToRight, RightToLeft, BottomToTop, TopToBottom };

// 진행 막대 (체력바·로딩)
class UIProgressBar : public Component
{
    CE_CLASS(UIProgressBar, Component)
public:
    float           value = 0.5f; // 0..1
    Color           backColor{ 0.08f, 0.08f, 0.10f, 0.8f };
    Color           fillColor{ 0.30f, 0.80f, 0.40f, 1.0f };
    float           cornerRadius = 6.0f;
    float           padding = 3.0f; // 배경 안쪽 여백
    UIFillDirection direction = UIFillDirection::LeftToRight;
};

enum class UILayoutDirection { Vertical, Horizontal };

// 자식 자동 배치 (Vertical/HorizontalLayoutGroup 대응). 자식의 UIRect 크기를 쓰고 위치는 덮어쓴다
class UILayout : public Component
{
    CE_CLASS(UILayout, Component)
public:
    UILayoutDirection direction = UILayoutDirection::Vertical;
    float             spacing = 12.0f;
    float             padding = 16.0f;
    UIAlignH          alignH = UIAlignH::Center;  // 세로 배치에서 가로 정렬 / 가로 배치에서 시작 위치
    UIAlignV          alignV = UIAlignV::Top;     // 가로 배치에서 세로 정렬 / 세로 배치에서 시작 위치
    bool              stretchCross = false;      // 교차 축으로 부모 폭(또는 높이)만큼 늘이기
};

// 계산된 UI 노드 (그리기 순서 = 배열 순서). 좌표는 화면 픽셀, 왼쪽 위 기준
struct UINode
{
    GameObject* obj = nullptr;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float scale = 1.0f; // 캔버스 배율 (캔버스 단위 → 픽셀)
    int   canvas = 0;   // 몇 번째 캔버스 (그리기 순서)
    bool  Contains(float x, float y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
};

// 월드마다 하나 (world.UI()). 레이아웃 계산, 마우스 상호작용, 이벤트 전달
class UISystem
{
public:
    // 화면(렌더 타깃) 크기 w×h 픽셀에서 모든 캔버스의 노드를 계산
    static void Layout(const World& world, float w, float h, std::vector<UINode>& out);

    // 호스트(게임 창·에디터 PIE 뷰포트)가 매 프레임 넣는다. 좌표는 렌더 타깃 픽셀. valid=false 면 포인터 없음
    void SetPointer(float x, float y, bool down, bool valid, float viewW, float viewH);
    // 플레이 중 World::Tick 이 부른다: hover/press/click 처리
    void Update(World& world);

    // 이 좌표에 마우스를 가로막는 UI(버튼·raycastTarget 이미지)가 있는가 (직전 Update 기준)
    bool IsPointerOverUI() const { return m_overUI; }
    // 이 좌표(렌더 타깃 픽셀)에 마우스를 가로막는 UI 가 있는가 (직전 Update 의 배치 기준, 포인터 상태와 무관).
    // PIP 처럼 OS 히트 테스트에서 "여기는 UI 가 클릭을 받는다"를 판단할 때 쓴다
    bool BlocksPointerAt(float x, float y) const;
    // 활성 캔버스 중 showCursor 가 켜진 것이 있는가 (호스트가 마우스 잡기를 풀어야 함)
    bool WantsCursor() const { return m_wantsCursor; }

    // 이벤트 구독 (eventName, 이벤트를 낸 버튼). 같은 이름에 여러 개 가능. 반환값으로 해제
    using Handler = std::function<void(const std::string& eventName, GameObject& source)>;
    int  Subscribe(const std::string& eventName, Handler handler); // eventName "" = 모든 이벤트
    void Unsubscribe(int id);
    // 버튼 클릭과 같은 처리를 코드·MCP 에서 (상호작용 불가 버튼이면 false)
    bool Click(GameObject& buttonObject);

    struct EventRecord { double time; std::string name; uint64_t source; std::string sourceName; };
    const std::vector<EventRecord>& RecentEvents() const { return m_recent; } // 최근 50개 (MCP·테스트용)

    void Reset(); // 플레이 시작·정지, 월드 Clear 때 상태 초기화

private:
    void Emit(World& world, UIButton& button);

    float m_px = 0, m_py = 0, m_viewW = 0, m_viewH = 0;
    bool  m_down = false, m_prevDown = false, m_valid = false;
    bool  m_overUI = false, m_wantsCursor = false;
    uint64_t m_pressedId = 0; // 눌림이 시작된 버튼 오브젝트
    struct Sub { int id; std::string name; Handler fn; };
    std::vector<Sub> m_subs;
    int m_nextSub = 1;
    std::vector<EventRecord> m_recent;
    std::vector<UINode> m_nodes; // Update 안에서만 쓰는 작업 버퍼 (끝나면 비운다 — 프레임 사이에 오브젝트 포인터를 들고 있지 않는다)
    // 직전 Update 의 마우스 가로막기 영역 (화면 픽셀). 포인터 없이 값만 저장해 Tick 밖(PIP 히트 테스트)에서도 안전
    struct BlockRect { float x0, y0, x1, y1; };
    std::vector<BlockRect> m_blockers;
};

} // namespace ce
