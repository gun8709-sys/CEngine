#pragma once
#include <cstdint>

#include "ce/Camera.h"

namespace ce { class GameObject; }

namespace ce::editor {

class EditorContext;
class ViewportRenderer;
class EditorViewportClient;

// 패널 창 이름 (도킹 레이아웃·ini 저장 키로도 쓰이므로 바꾸면 레이아웃이 초기화된다)
inline constexpr const char* kViewportWindow  = "Viewport";
inline constexpr const char* kHierarchyWindow = "Hierarchy";
inline constexpr const char* kDetailsWindow   = "Details";
inline constexpr const char* kOutputLogWindow = "Output Log";

struct PanelVisibility
{
    bool viewport  = true;
    bool hierarchy = true;
    bool details   = true;
    bool outputLog = true;
};

// Viewport 패널 입출력
struct ViewportFrame
{
    ViewportRenderer*     renderer = nullptr;
    EditorViewportClient* client = nullptr;
    const char*           backendName = "";
    // 출력: 다음 프레임에 필요한 렌더 타깃 픽셀 크기, 이번 프레임에 쓸 카메라
    uint32_t              wantW = 0, wantH = 0;
    Camera                camera;
    bool                  visible = false;
    bool                  usingGameCamera = false; // PIE 에서 씬 카메라로 그리는 중
};

// Viewport (UE Level Viewport / Unity Scene+Game View):
//   위쪽 툴바(기즈모 모드, 스냅, 플레이 버튼·플레이 방식), 씬 이미지, 클릭 선택, 이동/회전/스케일 기즈모
void DrawViewportPanel(bool* open, EditorContext& ctx, ViewportFrame& frame);

// Hierarchy (Unity Hierarchy / UE World Outliner): 부모-자식 트리, 드래그 앤 드롭 계층 변경, 우클릭 메뉴
void DrawHierarchyPanel(bool* open, EditorContext& ctx);

// Details (UE Details / Unity Inspector): 선택 오브젝트의 Transform + 컴포넌트 속성 (리플렉션 자동 생성)
// 선택이 없으면 월드 설정(World Settings)을 보여 준다
void DrawDetailsPanel(bool* open, EditorContext& ctx);

// Output Log: 엔진·에디터 로그
void DrawOutputLogPanel(bool* open);

// 플레이 버튼 묶음 (Viewport 툴바와 메인 메뉴에서 공유)
void DrawPlayControls(EditorContext& ctx);

// "게임 오브젝트 생성" 메뉴 항목들 (메인 메뉴·Hierarchy 우클릭·+ 버튼 공용). parent = 자식으로 만들 부모
void DrawCreateObjectMenuItems(EditorContext& ctx, GameObject* parent);

} // namespace ce::editor
