// 파일 > 다른 엔진에서 가져오기: Unity 프로젝트 / Unreal 내보내기 폴더 → content (docs/PORTING.md)
#include "EditorContext.h"
#include "Panels.h"
#include "Porting.h"

#include "ce/Asset.h"
#include "ce/Log.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <mutex>

namespace ce::editor {

namespace {

struct PortUi
{
    bool        open = false;
    int         source = 0; // 0 Unity, 1 Unreal
    std::string path;
    PortOptions options;
    PortResult  last;
    bool        hasResult = false;
    std::mutex  dialogMutex;
    std::string pendingPath; // 폴더 대화상자 결과 (다른 스레드)
};
PortUi g_port;

std::string ExportCommand()
{
    const std::string script = AssetManager::ContentDir().substr(0, AssetManager::ContentDir().find_last_of('/')) + "/tools/porting/unreal/ce_export.py";
    return "py \"" + script + "\" --out C:/Temp/UEExport --paths /Game --level current";
}

} // namespace

void OpenPortWindow(int source, const std::string& path, bool close)
{
    g_port.open = !close;
    if (source >= 0) g_port.source = source;
    if (!path.empty()) {
        g_port.path = path;
        g_port.hasResult = false;
    }
}

PortResult RunPort(const std::string& path, int source, const PortOptions& options)
{
    const std::string kind = source == 0 ? "unity" : source == 1 ? "unreal" : DetectPortSource(path);
    if (kind == "unreal") return PortUnrealExport(path, options);
    if (kind == "unity") return PortUnityProject(path, options);
    PortResult r;
    r.error = "Unity 프로젝트 폴더도, Unreal 내보내기 폴더(ce_export.json)도 아닙니다: " + path;
    return r;
}

void DrawPortWindow(EditorContext& ctx, SDL_Window* window)
{
    for (auto it = ctx.uiRects.begin(); it != ctx.uiRects.end();)
        it = it->first.rfind("port_", 0) == 0 ? ctx.uiRects.erase(it) : std::next(it);
    {
        std::lock_guard<std::mutex> lock(g_port.dialogMutex);
        if (!g_port.pendingPath.empty()) {
            g_port.path = g_port.pendingPath;
            g_port.pendingPath.clear();
            const std::string k = DetectPortSource(g_port.path);
            if (k == "unity") g_port.source = 0;
            else if (k == "unreal") g_port.source = 1;
        }
    }
    if (!g_port.open) return;
    auto storeRect = [&](const std::string& name) {
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        ctx.uiRects[name] = { mn.x, mn.y, mx.x - mn.x, mx.y - mn.y };
    };
    ImGui::SetNextWindowSize(ImVec2(720, 520), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::Begin("다른 엔진에서 가져오기", &g_port.open)) {
        ImGui::End();
        return;
    }
    ImGui::RadioButton("Unity 프로젝트", &g_port.source, 0);
    storeRect("port_src_unity");
    ImGui::SameLine();
    ImGui::RadioButton("Unreal 내보내기 폴더", &g_port.source, 1);
    storeRect("port_src_unreal");
    if (g_port.source == 0) {
        ImGui::TextDisabled("Unity 프로젝트 폴더(Assets 가 있는 곳) 또는 Assets 아래 폴더. 텍스처(스프라이트)·FBX·머티리얼·WAV·프리팹·씬을 옮깁니다");
    } else {
        ImGui::TextDisabled("UE 에디터 출력 로그(Python)에서 먼저 내보내세요:");
        const std::string cmd = ExportCommand();
        ImGui::TextWrapped("%s", cmd.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("명령 복사")) SDL_SetClipboardText(cmd.c_str());
    }
    ImGui::SetNextItemWidth(-110);
    ImGui::InputTextWithHint("##path", "폴더 경로", &g_port.path);
    storeRect("port_path");
    ImGui::SameLine();
    if (ImGui::Button("찾아보기...", ImVec2(100, 0))) {
        SDL_ShowOpenFolderDialog(
            [](void*, const char* const* files, int) {
                if (!files || !files[0]) return;
                std::lock_guard<std::mutex> lock(g_port.dialogMutex);
                g_port.pendingPath = files[0];
            },
            nullptr, window, nullptr, false);
    }
    const std::string kind = g_port.path.empty() ? std::string() : DetectPortSource(g_port.path);
    if (!g_port.path.empty())
        ImGui::TextColored(kind.empty() ? ImVec4(1, 0.6f, 0.4f, 1) : ImVec4(0.5f, 0.9f, 0.5f, 1), "%s",
                           kind == "unity" ? "Unity 프로젝트로 인식" : kind == "unreal" ? "Unreal 내보내기 폴더로 인식" : "알 수 없는 폴더");
    ImGui::Separator();
    ImGui::SetNextItemWidth(320);
    ImGui::InputTextWithHint("저장 폴더 (content 기준)", "비우면 Ported/<프로젝트 이름>", &g_port.options.targetDir);
    ImGui::Checkbox("씬·레벨", &g_port.options.importScenes);
    ImGui::SameLine();
    ImGui::Checkbox("프리팹 (Unity)", &g_port.options.importPrefabs);
    ImGui::SameLine();
    ImGui::Checkbox("애니메이션", &g_port.options.importAnimations);
    const bool can = !g_port.path.empty();
    ImGui::BeginDisabled(!can);
    auto run = [&](bool dry) {
        PortOptions o = g_port.options;
        o.dryRun = dry;
        g_port.last = RunPort(g_port.path, g_port.source, o);
        g_port.hasResult = true;
    };
    if (ImGui::Button("가져오기", ImVec2(120, 0))) run(false);
    storeRect("port_run");
    ImGui::SameLine();
    if (ImGui::Button("미리 보기 (파일 안 만듦)", ImVec2(0, 0))) run(true);
    storeRect("port_dry");
    ImGui::EndDisabled();
    if (g_port.hasResult) {
        ImGui::Separator();
        const PortResult& r = g_port.last;
        ImGui::TextColored(r.ok ? ImVec4(0.5f, 0.9f, 0.5f, 1) : ImVec4(1, 0.5f, 0.4f, 1), "%s", r.Summary().c_str());
        for (size_t i = 0; i < r.scenePaths.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton("열기")) ctx.OpenScene(r.scenePaths[i]);
            storeRect("port_open_" + std::to_string(i));
            ImGui::SameLine();
            ImGui::TextUnformatted(r.scenePaths[i].c_str());
            ImGui::PopID();
        }
        if (!r.warnings.empty()) {
            ImGui::TextDisabled("경고 %zu개", r.warnings.size());
            ImGui::BeginChild("##portwarn", ImVec2(0, 0), ImGuiChildFlags_Borders);
            for (const std::string& w : r.warnings) ImGui::TextWrapped("%s", w.c_str());
            ImGui::EndChild();
        }
    }
    ImGui::End();
}

} // namespace ce::editor
