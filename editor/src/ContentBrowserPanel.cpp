#include "AssetWidgets.h"
#include "EditorContext.h"
#include "FbxImporter.h"
#include "TextureImporter.h"
#include "Panels.h"
#include "ce/Ensemble.h"
#include "ce/CrashReporter.h"
#include "ce/Log.h"
#include "ce/Video.h"

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <exception>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace ce::editor {

namespace {

struct BrowserState
{
    std::string folder;          // content 기준 현재 폴더 ("" = 루트)
    char        filter[64] = "";
    float       iconSize = 64.0f;
    std::string renaming;        // 이름 바꾸는 중인 애셋 GUID
    std::string renameBuf;
    // 가져오기 대화상자 결과 (SDL 파일 대화상자는 다른 스레드에서 콜백)
    std::mutex               dialogMutex;
    std::vector<std::string> pendingFiles;
    // FBX 가져오기 옵션 창
    std::vector<std::string> fbxQueue;
    FbxImportOptions         fbxOptions;
    int                      skeletonChoice = 0; // 0 자동, 1 새로, 2.. 기존 스켈레톤
    std::vector<std::string> lastReport;
    bool                     openFbxModal = false;
    bool                     openReport = false;
};
BrowserState g_b;

std::string FileName(const std::string& p)
{
    size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? p : p.substr(s + 1);
}
std::string Stem(const std::string& p)
{
    std::string f = FileName(p);
    size_t d = f.find_last_of('.');
    return d == std::string::npos ? f : f.substr(0, d);
}
std::string Ext(const std::string& p)
{
    size_t d = p.find_last_of('.');
    std::string e = d == std::string::npos ? "" : p.substr(d);
    for (char& c : e) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    return e;
}

// WAV 를 현재 폴더로 복사하고 사운드 애셋을 만든다
void ImportWav(const std::string& src)
{
    const std::string dir = AssetManager::ContentDir() + (g_b.folder.empty() ? "" : "/" + g_b.folder);
    SDL_CreateDirectory(dir.c_str());
    std::string fileName = FileName(src);
    std::string dst = dir + "/" + fileName;
    std::string a = dst, b = src; // 경로 구분자를 맞춰 같은 파일인지 비교
    std::replace(a.begin(), a.end(), '\\', '/');
    std::replace(b.begin(), b.end(), '\\', '/');
    if (SDL_strcasecmp(a.c_str(), b.c_str()) != 0) {
        // 같은 이름의 원본 파일이 이미 있으면 번호를 붙인다 (기존 사운드의 원본을 덮어쓰지 않게)
        for (int n = 1; SDL_GetPathInfo(dst.c_str(), nullptr); ++n) {
            fileName = Stem(src) + "_" + std::to_string(n) + Ext(src);
            dst = dir + "/" + fileName;
        }
        if (!SDL_CopyFile(src.c_str(), dst.c_str())) {
            CE_LOGE(Import, "사운드 복사 실패: %s (%s)", src.c_str(), SDL_GetError());
            return;
        }
    }
    auto snd = AssetManager::Create<SoundAsset>(g_b.folder, Stem(fileName));
    if (!snd) return;
    snd->source = fileName;
    AssetManager::Save(*snd);
    snd->decoded = false;
    CE_LOGI(Import, "사운드 가져옴: %s", snd->name.c_str());
}

// 동영상을 현재 폴더로 복사하고 동영상 애셋을 만든다 (해상도·길이·소리 정보를 읽어 둔다)
void ImportVideo(const std::string& src)
{
    Video::Info info;
    std::string err;
    if (!Video::Probe(src, info, &err) || !info.hasVideo) {
        CE_LOGE(Import, "동영상을 읽을 수 없습니다: %s", err.empty() ? src.c_str() : err.c_str());
        return;
    }
    const std::string dir = AssetManager::ContentDir() + (g_b.folder.empty() ? "" : "/" + g_b.folder);
    SDL_CreateDirectory(dir.c_str());
    std::string fileName = FileName(src);
    std::string dst = dir + "/" + fileName;
    std::string a = dst, b = src;
    std::replace(a.begin(), a.end(), '\\', '/');
    std::replace(b.begin(), b.end(), '\\', '/');
    if (SDL_strcasecmp(a.c_str(), b.c_str()) != 0) {
        for (int n = 1; SDL_GetPathInfo(dst.c_str(), nullptr); ++n) {
            fileName = Stem(src) + "_" + std::to_string(n) + Ext(src);
            dst = dir + "/" + fileName;
        }
        if (!SDL_CopyFile(src.c_str(), dst.c_str())) {
            CE_LOGE(Import, "동영상 복사 실패: %s (%s)", src.c_str(), SDL_GetError());
            return;
        }
    }
    auto v = AssetManager::Create<VideoAsset>(g_b.folder, Stem(fileName));
    if (!v) return;
    v->source = fileName;
    v->width = info.width;
    v->height = info.height;
    v->duration = static_cast<float>(info.duration);
    v->frameRate = static_cast<float>(info.frameRate);
    v->hasAudio = info.hasAudio;
    AssetManager::Save(*v);
    CE_LOGI(Import, "동영상 가져옴: %s (%dx%d %s, %.1f초, %.0f fps%s)", v->name.c_str(), info.width, info.height, info.videoCodec.c_str(),
            info.duration, info.frameRate, info.hasAudio ? (", 소리 " + info.audioCodec).c_str() : "");
}

void ShowImportDialog(SDL_Window* parent)
{
    static const SDL_DialogFileFilter filters[] = { { "가져올 수 있는 파일 (*.fbx;*.wav;*.png;*.jpg;*.tga;*.mp4;*.mov)", "fbx;wav;png;jpg;jpeg;tga;bmp;mp4;m4v;mov;wmv;avi" },
                                                    { "FBX (*.fbx)", "fbx" }, { "WAV (*.wav)", "wav" }, { "이미지 (*.png;*.jpg;*.tga)", "png;jpg;jpeg;tga;bmp" },
                                                    { "동영상 (*.mp4;*.mov;*.m4v;*.wmv;*.avi)", "mp4;m4v;mov;wmv;avi" } };
    SDL_ShowOpenFileDialog(
        [](void*, const char* const* files, int) {
            if (!files) return;
            std::lock_guard<std::mutex> lock(g_b.dialogMutex);
            for (const char* const* f = files; *f; ++f) g_b.pendingFiles.push_back(*f);
        },
        nullptr, parent, filters, 5, nullptr, true);
}

void DrawFolderTree(const std::set<std::string>& folders)
{
    if (ImGui::Selectable("content", g_b.folder.empty())) g_b.folder.clear();
    for (const std::string& f : folders) {
        int depth = 1;
        for (char c : f) depth += c == '/';
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + depth * 12.0f);
        const std::string leaf = f.substr(f.find_last_of('/') == std::string::npos ? 0 : f.find_last_of('/') + 1);
        if (ImGui::Selectable((leaf + "##" + f).c_str(), g_b.folder == f)) g_b.folder = f;
    }
}

void DrawFbxImportModal(EditorContext&)
{
    if (g_b.openFbxModal) {
        ImGui::OpenPopup("FBX 가져오기");
        g_b.openFbxModal = false;
    }
    ImGui::SetNextWindowSize(ImVec2(460, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("FBX 가져오기", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text("파일 %zu개:", g_b.fbxQueue.size());
    for (const std::string& f : g_b.fbxQueue) ImGui::BulletText("%s", FileName(f).c_str());
    ImGui::Separator();
    ImGui::InputText("저장 폴더", &g_b.fbxOptions.targetDir);
    ImGui::Checkbox("메시 가져오기", &g_b.fbxOptions.importMesh);
    ImGui::Checkbox("애니메이션 가져오기", &g_b.fbxOptions.importAnimations);
    ImGui::DragFloat("스케일", &g_b.fbxOptions.scale, 0.01f, 0.001f, 1000.0f);
    // 스켈레톤 공유 선택
    std::vector<const AssetManager::Entry*> skels;
    for (const AssetManager::Entry& e : AssetManager::Entries())
        if (e.type == AssetType::Skeleton) skels.push_back(&e);
    std::string preview = g_b.skeletonChoice == 0 ? "자동 (같은 뼈 이름 구조면 공유)"
                        : g_b.skeletonChoice == 1 ? "새로 만들기"
                        : (g_b.skeletonChoice - 2 < static_cast<int>(skels.size()) ? "공유: " + skels[g_b.skeletonChoice - 2]->name : "?");
    if (ImGui::BeginCombo("스켈레톤", preview.c_str())) {
        if (ImGui::Selectable("자동 (같은 뼈 이름 구조면 공유)", g_b.skeletonChoice == 0)) g_b.skeletonChoice = 0;
        if (ImGui::Selectable("새로 만들기", g_b.skeletonChoice == 1)) g_b.skeletonChoice = 1;
        for (size_t i = 0; i < skels.size(); ++i)
            if (ImGui::Selectable(("공유: " + skels[i]->name + "##" + skels[i]->guid).c_str(), g_b.skeletonChoice == static_cast<int>(i) + 2))
                g_b.skeletonChoice = static_cast<int>(i) + 2;
        ImGui::EndCombo();
    }
    ImGui::TextDisabled("같은 스켈레톤을 공유하면 애니메이션 하나를 여러 캐릭터에 재생할 수 있습니다");
    ImGui::Separator();
    if (ImGui::Button("가져오기", ImVec2(120, 0))) {
        FbxImportOptions o = g_b.fbxOptions;
        o.autoShareSkeleton = g_b.skeletonChoice == 0;
        o.useSkeletonGuid = g_b.skeletonChoice >= 2 && g_b.skeletonChoice - 2 < static_cast<int>(skels.size()) ? skels[g_b.skeletonChoice - 2]->guid : "";
        g_b.lastReport.clear();
        for (const std::string& f : g_b.fbxQueue) {
            FbxImportResult r;
            try {
                r = ImportFbx(f, o);
            } catch (const std::exception& e) { // 메모리 부족 등 — 에디터가 죽지 않게 실패로 보고
                r.ok = false;
                r.error = std::string("예외: ") + e.what();
                CE_LOGE(Import, "FBX 가져오기 예외: %s (%s)", f.c_str(), e.what());
            }
            g_b.lastReport.push_back("■ " + FileName(f) + (r.ok ? "" : " — 실패: " + r.error));
            for (const std::string& m : r.messages) g_b.lastReport.push_back("   " + m);
        }
        g_b.fbxQueue.clear();
        g_b.folder = o.targetDir;
        g_b.openReport = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("취소", ImVec2(120, 0))) {
        g_b.fbxQueue.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void DrawReport()
{
    if (g_b.openReport) {
        ImGui::OpenPopup("가져오기 결과");
        g_b.openReport = false;
    }
    if (ImGui::BeginPopupModal("가져오기 결과", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        for (const std::string& l : g_b.lastReport) ImGui::TextUnformatted(l.c_str());
        if (ImGui::Button("확인", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

} // namespace

void ImportFiles(EditorContext& ctx, const std::vector<std::string>& files, bool showModal)
{
    (void)ctx;
    Crash::Breadcrumb("Editor", "가져오기 파일 " + std::to_string(files.size()) + "개");
    CE_LOGD(Import, "가져오기 요청 %zu개 (대화상자 %s)", files.size(), showModal ? "있음" : "없음");
    // MCP(대화상자 없음)는 자기 목록만 처리: 사용자가 열어 둔 FBX 대화상자의 대기열을 건드리지 않는다
    std::vector<std::string> direct;
    std::vector<std::string>& fbxTarget = showModal ? g_b.fbxQueue : direct;
    for (const std::string& f : files) {
        const std::string ext = Ext(f);
        if (ext == ".fbx") fbxTarget.push_back(f);
        else if (ext == ".wav") ImportWav(f);
        else if (IsImageFile(f)) ImportTexture(f, g_b.folder);
        else if (Video::IsVideoFile(f)) ImportVideo(f);
        else CE_LOGW(Import, "가져올 수 없는 파일: %s", f.c_str());
    }
    if (showModal) {
        if (!g_b.fbxQueue.empty()) g_b.openFbxModal = true;
    } else { // 자동화(MCP)용: 대화상자 없이 기본 옵션으로
        for (const std::string& f : direct) {
            try {
                ImportFbx(f, g_b.fbxOptions);
            } catch (const std::exception& e) {
                CE_LOGE(Import, "FBX 가져오기 예외: %s (%s)", f.c_str(), e.what());
            }
        }
    }
    AssetManager::Rescan();
}

void DrawContentBrowserPanel(bool* open, EditorContext& ctx, SDL_Window* window)
{
    // 대화상자 결과 처리
    {
        std::vector<std::string> files;
        {
            std::lock_guard<std::mutex> lock(g_b.dialogMutex);
            files.swap(g_b.pendingFiles);
        }
        if (!files.empty()) ImportFiles(ctx, files, true);
    }

    if (!ImGui::Begin(kContentBrowserWindow, open)) {
        ImGui::End();
        return;
    }

    // 툴바
    if (ImGui::Button("가져오기...")) ShowImportDialog(window);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("FBX(메시·스켈레톤·애니메이션), WAV(사운드) 가져오기\n파일을 이 창으로 끌어다 놓아도 됩니다");
    ImGui::SameLine();
    if (ImGui::Button("+ 새로 만들기")) ImGui::OpenPopup("##new");
    if (ImGui::BeginPopup("##new")) {
        if (ImGui::MenuItem("머티리얼")) {
            if (auto m = AssetManager::Create<MaterialAsset>(g_b.folder, "NewMaterial")) ctx.SelectAsset(m->guid);
        }
        if (ImGui::MenuItem("이펙트")) {
            if (auto fx = AssetManager::Create<EffectAsset>(g_b.folder, "NewEffect")) ctx.SelectAsset(fx->guid);
        }
        if (ImGui::MenuItem("앙상블")) {
            if (auto en = AssetManager::Create<EnsembleAsset>(g_b.folder, "NewEnsemble")) {
                // 기본 트랙 3개
                const EnsembleTrackKind kinds[] = { EnsembleTrackKind::Animation, EnsembleTrackKind::Effect, EnsembleTrackKind::Sound };
                for (EnsembleTrackKind k : kinds) {
                    EnsembleTrack t;
                    t.kind = k;
                    t.name = EnsembleTrackKindName(k);
                    en->tracks.push_back(std::move(t));
                }
                AssetManager::Save(*en);
                ctx.SelectAsset(en->guid);
                ctx.openEnsemble = en->guid;
                ctx.showEnsembleEditor = true;
            }
        }
        ImGui::Separator();
        static char folderName[64] = "NewFolder";
        ImGui::SetNextItemWidth(140);
        ImGui::InputText("##fname", folderName, sizeof(folderName));
        ImGui::SameLine();
        if (ImGui::Button("폴더 만들기")) {
            const std::string rel = g_b.folder.empty() ? folderName : g_b.folder + "/" + folderName;
            SDL_CreateDirectory((AssetManager::ContentDir() + "/" + rel).c_str());
            g_b.folder = rel;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("새로고침")) AssetManager::Rescan();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160);
    ImGui::InputTextWithHint("##cbfilter", "검색...", g_b.filter, sizeof(g_b.filter));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100);
    ImGui::SliderFloat("##size", &g_b.iconSize, 40.0f, 128.0f, "크기 %.0f");

    // 폴더 목록 (애셋 경로 + 실제 하위 폴더)
    std::set<std::string> folders;
    for (const AssetManager::Entry& e : AssetManager::Entries())
        for (std::string d = e.relDir; !d.empty(); d = d.find('/') == std::string::npos ? "" : d.substr(0, d.find_last_of('/'))) folders.insert(d);
    if (!g_b.folder.empty()) folders.insert(g_b.folder);

    const float treeW = 170.0f * ImGui::GetStyle().FontScaleDpi;
    ImGui::BeginChild("##tree", ImVec2(treeW, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    DrawFolderTree(folders);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##grid", ImVec2(0, 0), ImGuiChildFlags_Borders);

    const float cell = g_b.iconSize + 18.0f;
    const int cols = std::max(1, static_cast<int>(ImGui::GetContentRegionAvail().x / cell));
    int col = 0;
    std::string toDelete;
    for (const AssetManager::Entry& e : AssetManager::Entries()) {
        if (g_b.filter[0] ? !SDL_strcasestr(e.name.c_str(), g_b.filter) : e.relDir != g_b.folder) continue;
        ImGui::PushID(e.guid.c_str());
        if (col++ % cols != 0) ImGui::SameLine();
        ImGui::BeginGroup();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool selected = ctx.selectedAsset == e.guid;
        if (ImGui::Selectable("##cell", selected, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(cell - 8, g_b.iconSize + ImGui::GetTextLineHeight() * 2.2f))) {
            ctx.SelectAsset(e.guid);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                if (e.type == AssetType::Ensemble) {
                    ctx.openEnsemble = e.guid;
                    ctx.showEnsembleEditor = true;
                } else {
                    ctx.PlaceAsset(e.guid, ctx.spawnPoint);
                }
            }
        }
        AssetDragSource(e);
        if (ImGui::BeginPopupContextItem("##ctx")) {
            ImGui::TextDisabled("%s (%s)", e.name.c_str(), AssetTypeName(e.type));
            ImGui::Separator();
            if (ImGui::MenuItem("씬에 배치", nullptr, false, e.type != AssetType::Skeleton && e.type != AssetType::AnimClip))
                ctx.PlaceAsset(e.guid, ctx.spawnPoint);
            if (e.type == AssetType::Ensemble && ImGui::MenuItem("앙상블 편집기 열기")) {
                ctx.openEnsemble = e.guid;
                ctx.showEnsembleEditor = true;
            }
            if (ImGui::MenuItem("이름 바꾸기")) {
                g_b.renaming = e.guid;
                g_b.renameBuf = e.name;
            }
            if (ImGui::MenuItem("GUID 복사")) SDL_SetClipboardText(e.guid.c_str());
            ImGui::Separator();
            if (ImGui::MenuItem("삭제")) toDelete = e.guid;
            ImGui::EndPopup();
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float pad = 8.0f;
        DrawAssetIcon(dl, ImVec2(p.x + pad, p.y + 2), ImVec2(p.x + pad + g_b.iconSize - 16, p.y + 2 + g_b.iconSize - 16), e.type);
        const char* typeName = AssetTypeName(e.type);
        dl->AddText(ImVec2(p.x + 4, p.y + g_b.iconSize - 10), IM_COL32(220, 220, 220, 255), e.name.c_str());
        dl->AddText(ImVec2(p.x + 4, p.y + g_b.iconSize - 10 + ImGui::GetTextLineHeight()), IM_COL32(140, 140, 140, 255), typeName);
        ImGui::EndGroup();
        ImGui::PopID();
    }
    if (col == 0) ImGui::TextDisabled(g_b.filter[0] ? "검색 결과 없음" : "빈 폴더 — '가져오기' 로 FBX·WAV 를 추가하거나 '+ 새로 만들기'");
    ImGui::EndChild();

    if (!toDelete.empty()) {
        if (ctx.selectedAsset == toDelete) ctx.selectedAsset.clear();
        AssetManager::Delete(toDelete);
    }
    // 이름 바꾸기 창
    if (!g_b.renaming.empty()) {
        ImGui::OpenPopup("애셋 이름 바꾸기");
    }
    if (ImGui::BeginPopupModal("애셋 이름 바꾸기", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##rn", &g_b.renameBuf, ImGuiInputTextFlags_EnterReturnsTrue);
        if (enter || ImGui::Button("확인")) {
            if (!AssetManager::Rename(g_b.renaming, g_b.renameBuf)) CE_LOGW(Editor, "이름 바꾸기 실패 (같은 이름이 있거나 잘못된 이름)");
            g_b.renaming.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("취소")) {
            g_b.renaming.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    DrawFbxImportModal(ctx);
    DrawReport();
    ImGui::End();
}

} // namespace ce::editor
