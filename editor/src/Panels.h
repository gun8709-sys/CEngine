#pragma once
#include <cstdint>

namespace ce::editor {

class ViewportRenderer;
class EditorViewportClient;
enum class EditorMode;

// 패널 창 이름 (도킹 레이아웃·ini 저장 키로도 쓰이므로 바꾸면 레이아웃이 초기화된다)
inline constexpr const char* kViewportWindow = "Viewport";
inline constexpr const char* kOutlinerWindow = "Outliner";
inline constexpr const char* kDetailsWindow  = "Details";

struct PanelVisibility
{
    bool viewport = true;
    bool outliner = true;
    bool details  = true;
};

// Viewport: 오프스크린 텍스처를 꽉 채워 표시. 다음 프레임에 필요한 픽셀 크기를 outW/outH 로 돌려준다
// 에디터 모드에서는 우클릭+WASD 카메라 조작을 client 로 넘긴다
void DrawViewportPanel(bool* open, ViewportRenderer& viewport, EditorViewportClient& client, EditorMode mode,
                       const char* backendName, uint32_t& outW, uint32_t& outH);

// Outliner(UE World Outliner 대응): 액터 트리 자리
void DrawOutlinerPanel(bool* open);

// Details: 선택 액터의 속성 자리 (이후 리플렉션 기반 자동 생성)
void DrawDetailsPanel(bool* open);

} // namespace ce::editor
