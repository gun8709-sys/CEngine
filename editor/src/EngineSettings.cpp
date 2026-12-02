#include "EngineSettings.h"
#include "ce/Console.h"
#include "ce/Log.h"
#include "JsonUtil.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>

namespace ce::editor {

CE_IMPLEMENT_CLASS(EngineSettings, "엔진 설정")
{
    type.hiddenInEditor = true;
    type.Property(&EngineSettings::collisionLineWidth, "collisionLineWidth", "충돌체 선 굵기")
        .Range(EngineSettings::kMinCollisionWidth, EngineSettings::kMaxCollisionWidth)
        .Category("뷰포트")
        .Tooltip("2D·3D 충돌체 외곽선 굵기 (화면 픽셀, 100% 배율 기준). 선을 클릭해 오브젝트를 고를 수 있다");
    type.Property(&EngineSettings::showMeshColliders, "showMeshColliders", "메시 충돌체 항상 표시")
        .Category("뷰포트")
        .Tooltip("끄면 메시(큐브 등)에 붙은 3D 상자 충돌체는 선택했을 때만 그린다. 메시 없는 충돌체(보이지 않는 벽·영역)와 2D 충돌체는 항상 그린다");
}

EngineSettings& EngineSettings::Get()
{
    static EngineSettings s;
    return s;
}

std::string EngineSettings::Path()
{
    static const std::string s_path = [] {
        char* pref = SDL_GetPrefPath("CustomEngine", "Editor");
        std::string path = pref ? std::string(pref) + "EngineSettings.json" : std::string();
        SDL_free(pref);
        return path;
    }();
    return s_path;
}

void EngineSettings::Sanitize()
{
    if (!std::isfinite(collisionLineWidth)) collisionLineWidth = 3.0f;
    collisionLineWidth = std::clamp(collisionLineWidth, kMinCollisionWidth, kMaxCollisionWidth);
}

bool EngineSettings::Load()
{
    const std::string path = Path();
    std::string text;
    if (path.empty() || !detail::ReadTextFile(path, text)) return false;
    auto j = detail::json::parse(text, nullptr, false);
    if (!j.is_object()) {
        CE_LOGW(Editor, "엔진 설정 파일을 읽지 못했습니다: %s", path.c_str());
        return false;
    }
    detail::ReadProperties(*this, j);
    Sanitize();
    return true;
}

bool EngineSettings::Save() const
{
    const std::string path = Path();
    if (path.empty()) return false;
    detail::json j = detail::json::object();
    detail::WriteProperties(*this, j);
    return detail::WriteTextFile(path, j.dump(2));
}

// 콘솔·MCP 로 재현: settings.collisionWidth [픽셀] — 값을 주면 바꾸고 저장
CE_CONSOLE_COMMAND("settings.collisionWidth", "[px:float]", "충돌체 선 굵기(픽셀) 보기·바꾸기 (엔진 설정에 저장)")
{
    EngineSettings& s = EngineSettings::Get();
    if (args.Has("px")) {
        s.collisionLineWidth = args.Float("px", s.collisionLineWidth);
        s.Sanitize();
        if (!s.Save()) out.Error("엔진 설정 저장 실패: %s", EngineSettings::Path().c_str());
    }
    out.Print("충돌체 선 굵기 = %.1fpx", static_cast<double>(s.collisionLineWidth));
}

} // namespace ce::editor
