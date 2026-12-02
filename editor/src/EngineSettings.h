#pragma once
#include <string>

#include "ce/Object.h"

namespace ce::editor {

// 엔진(에디터) 설정 — 프로젝트와 무관하게 이 PC 의 사용자에게 적용된다 (UE Editor Preferences 대응).
// 저장 위치: SDL 사용자 폴더 (%APPDATA%/CustomEngine/Editor/EngineSettings.json)
class EngineSettings : public Object
{
    CE_CLASS(EngineSettings, Object)
public:
    static constexpr float kMinCollisionWidth = 1.0f;
    static constexpr float kMaxCollisionWidth = 16.0f;
    // 뷰포트
    float collisionLineWidth = 3.0f; // 충돌체(2D·3D) 외곽선 굵기, 화면 픽셀(100% 배율 기준 — 150% 화면이면 1.5배로 그린다). 선 클릭 선택 판정도 이 굵기를 따른다
    bool  showMeshColliders = false; // 메시에 붙은 3D 상자 충돌체도 선택 안 했을 때 표시 (메시 없는 충돌체는 항상 표시)

    static EngineSettings& Get();
    static std::string     Path();
    bool                   Load(); // 없으면 기본값 그대로 false
    bool                   Save() const;
    void                   Sanitize(); // 범위 밖 값 바로잡기
};

} // namespace ce::editor
