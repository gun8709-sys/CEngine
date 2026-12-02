#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ce/AssetRef.h"
#include "ce/Camera.h"

namespace ce { class GameObject; class EnsembleAsset; class GpuContext; }

namespace ce::editor {

class EditorContext;
class ViewportRenderer;
class EditorViewportClient;

// 패널 창 이름 (도킹 레이아웃·ini 저장 키로도 쓰이므로 바꾸면 레이아웃이 초기화된다)
inline constexpr const char* kViewportWindow  = "Viewport";
inline constexpr const char* kHierarchyWindow = "Hierarchy";
inline constexpr const char* kDetailsWindow   = "Details";
inline constexpr const char* kOutputLogWindow = "Output Log";
inline constexpr const char* kContentBrowserWindow = "Content Browser";
inline constexpr const char* kEnsembleWindow = "Ensemble";
inline constexpr const char* kTilePaletteWindow = "Tile Palette";

struct PanelVisibility
{
    bool viewport  = true;
    bool hierarchy = true;
    bool details   = true;
    bool outputLog = true;
    bool contentBrowser = true;
    bool tilePalette = true;
    bool spriteEditor = true;
    bool undoHistory = true;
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
    float                 pixelScale = 1.0f;       // 렌더 픽셀 / 화면(논리) 픽셀 (HiDPI 배율). 보조선 굵기에 곱한다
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
void DrawOutputLogPanel(EditorContext& ctx, bool* open);
// 콘솔 입력 (Output Log 아래 줄, docs/CONSOLE.md): ` 키로 포커스, MCP 시험용 입력 설정
void RequestConsoleFocus();
bool IsConsoleInputActive();
void SetConsoleInput(const std::string& text, int select = -1);

// Content Browser: content/ 애셋 목록, FBX·WAV 가져오기, 이펙트·앙상블 만들기, 끌어다 놓기
void DrawContentBrowserPanel(bool* open, EditorContext& ctx, SDL_Window* window);
// 파일 가져오기 (FBX → 옵션 창 또는 기본 옵션, WAV → 사운드 애셋). showModal=false 면 대화상자 없이
void ImportFiles(EditorContext& ctx, const std::vector<std::string>& files, bool showModal);

// 다른 엔진에서 가져오기 창 (Unity 프로젝트 / Unreal 내보내기 폴더, Porting.h). source: 0 Unity, 1 Unreal, -1 그대로
void OpenPortWindow(int source, const std::string& path = "", bool close = false);
void DrawPortWindow(EditorContext& ctx, SDL_Window* window);

// 앙상블 편집기: 트랙·태스크 타임라인, 선택 오브젝트로 미리보기
void DrawEnsembleEditor(bool* open, EditorContext& ctx);
std::shared_ptr<EnsembleAsset> EnsembleEditorAsset();
void EnsembleEditorMarkDirty();
bool EnsembleEditorDirty(); // 앙상블 편집기에 저장 안 한 변경이 있는가
bool EnsembleEditorSave();
void EnsembleEditorPreview(EditorContext& ctx, uint64_t targetId, float time, bool play);
// 실행 취소로 앙상블 애셋이 바뀌기 직전(after=false)·직후(after=true) — 미리보기를 멈추고 선택을 맞춘다
void EnsembleEditorOnAssetRestore(EditorContext& ctx, const std::string& guid, bool after);

// 타일 팔레트: 선택한 타일맵의 타일셋에서 타일·도구 고르기 (칠하기는 Viewport 가 한다)
void DrawTilePalettePanel(bool* open, EditorContext& ctx, GpuContext& gpu);
void ShutdownTilePalette(GpuContext& gpu); // 에디터 미리보기 텍스처도 함께 해제
// 텍스처 애셋을 ImGui 로 보여 줄 GPU 텍스처 (sRGB 디코딩 없이 원본 색, 애셋이 바뀌면 다시 만든다)
SDL_GPUTexture* EditorPreviewTexture(GpuContext& gpu, const AssetRef& ref, uint32_t* w = nullptr, uint32_t* h = nullptr);

// 스프라이트 편집기: 텍스처를 슬라이스(이름 붙은 사각형)로 자르고 기준점·9-슬라이스 테두리를 정한다
inline constexpr const char* kSpriteEditorWindow = "Sprite Editor";
void DrawSpriteEditorPanel(bool* open, EditorContext& ctx, GpuContext& gpu);
void OpenSpriteEditor(const std::string& textureGuid); // 다음 프레임에 창을 앞으로
const std::string& SpriteEditorTexture();

// 실행 취소 기록 (UE Undo History): 편집 목록, 클릭하면 그 지점으로 이동
inline constexpr const char* kUndoHistoryWindow = "Undo History";
void DrawUndoHistoryPanel(bool* open, EditorContext& ctx);

// 플레이 버튼 묶음 (Viewport 툴바와 메인 메뉴에서 공유)
void DrawPlayControls(EditorContext& ctx);

// "게임 오브젝트 생성" 메뉴 항목들 (메인 메뉴·Hierarchy 우클릭·+ 버튼 공용). parent = 자식으로 만들 부모
void DrawCreateObjectMenuItems(EditorContext& ctx, GameObject* parent);

} // namespace ce::editor
