#include "Packager.h"
#include "ce/Asset.h"
#include "ce/Log.h"
#include "ce/Project.h"
#include "ce/Video.h"
#include "ProjectTools.h"

#include <SDL3/SDL.h>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ce::editor {

std::string SafePackageName(std::string s)
{
    for (char& c : s)
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' ||
            static_cast<unsigned char>(c) < 0x20)
            c = '_';
    // Windows 는 끝의 점·공백을 무시한다 ("Game." == "Game", "." / ".." 는 상위 폴더) → 떼어 낸다
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    if (s.empty()) return "Game";
    // 예약 장치 이름 (확장자가 붙어도 예약: "CON.txt")
    std::string base = s.substr(0, s.find('.'));
    while (!base.empty() && base.back() == ' ') base.pop_back();
    for (char& c : base) c = static_cast<char>(SDL_toupper(static_cast<unsigned char>(c)));
    static const char* const kReserved[] = { "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
                                             "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9" };
    for (const char* r : kReserved)
        if (base == r) return "Game";
    return s;
}

namespace {
std::filesystem::path FsPath(const std::string& s) { return std::filesystem::path(reinterpret_cast<const char8_t*>(s.c_str())); }
int64_t FileSize(const std::string& p)
{
    std::error_code ec;
    const auto n = std::filesystem::file_size(FsPath(p), ec);
    return ec ? 0 : static_cast<int64_t>(n);
}
std::string Mb(int64_t bytes)
{
    char b[32];
    SDL_snprintf(b, sizeof(b), "%.2fMB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return b;
}
// 열기 + 첫 프레임 디코딩 (3번 중 최소 — 디스크 캐시·DLL 로드 영향 줄이기)
double MeasureFirstFrame(const std::string& path)
{
    double best = -1.0;
    for (int i = 0; i < 3; ++i) {
        const double ms = Video::MeasureFirstFrameMs(path);
        if (ms >= 0.0 && (best < 0.0 || ms < best)) best = ms;
    }
    return best;
}
} // namespace

bool PackVideo(const std::string& src, const std::string& dst, const VideoPackSettings& s, VideoPackResult& r)
{
    r = {};
    r.bytesBefore = FileSize(src);
    r.firstFrameBeforeMs = MeasureFirstFrame(src);
    if (s.compression <= 0) {
        r.bytesAfter = r.bytesBefore;
        r.firstFrameAfterMs = r.firstFrameBeforeMs;
        r.note = "원본 그대로 (압축 안 함) " + Mb(r.bytesBefore);
        return true;
    }
    Video::TranscodeOptions o;
    o.compression = static_cast<VideoCompression>(s.compression);
    o.maxHeight = s.maxHeight;
    o.audioKbps = s.audioKbps;
    Video::TranscodeResult tr;
    if (!Video::Transcode(src, dst, o, tr)) {
        std::error_code ec;
        std::filesystem::remove(FsPath(dst), ec);
        r.note = "압축 실패 — 원본 사용: " + tr.error;
        return false;
    }
    r.encodeSeconds = tr.seconds;
    r.width = tr.width;
    r.height = tr.height;
    r.videoKbps = tr.videoKbps;
    if (tr.bytesAfter <= 0 || tr.bytesAfter >= r.bytesBefore) {
        std::error_code ec;
        std::filesystem::remove(FsPath(dst), ec);
        r.bytesAfter = r.bytesBefore;
        r.firstFrameAfterMs = r.firstFrameBeforeMs;
        r.note = "압축본(" + Mb(tr.bytesAfter) + ")이 원본(" + Mb(r.bytesBefore) + ")보다 커서 원본 사용";
        return true;
    }
    r.compressed = true;
    r.bytesAfter = tr.bytesAfter;
    r.firstFrameAfterMs = MeasureFirstFrame(dst);
    r.loadTimeOk = r.firstFrameBeforeMs < 0.0 || r.firstFrameAfterMs <= r.firstFrameBeforeMs * 1.5 + 30.0;
    char b[320];
    SDL_snprintf(b, sizeof(b), "%s → %s (%.0f%%) · %dx%d · %d kbps · 인코딩 %.1f초 · 첫 프레임 %.0fms → %.0fms%s", Mb(r.bytesBefore).c_str(),
                 Mb(r.bytesAfter).c_str(), 100.0 * static_cast<double>(r.bytesAfter) / static_cast<double>(std::max<int64_t>(1, r.bytesBefore)),
                 r.width, r.height, r.videoKbps, r.encodeSeconds, r.firstFrameBeforeMs, r.firstFrameAfterMs,
                 r.loadTimeOk ? "" : " (로드 시간 차이가 큼)");
    r.note = b;
    return true;
}

namespace {

// P4 에서 온 파일은 읽기 전용 — 복사본·삭제 대상은 쓰기 가능으로 (Windows)
void MakeWritable(const std::string& path)
{
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n), wchar_t(0));
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, w.data(), n);
    const DWORD a = GetFileAttributesW(w.c_str());
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(w.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
#else
    (void)path;
#endif
}

bool RemoveTree(const std::string& path)
{
    SDL_PathInfo info{};
    if (!SDL_GetPathInfo(path.c_str(), &info)) return true;
    if (info.type == SDL_PATHTYPE_DIRECTORY) {
        std::vector<std::string> children;
        SDL_EnumerateDirectory(
            path.c_str(),
            [](void* ud, const char*, const char* fname) -> SDL_EnumerationResult {
                static_cast<std::vector<std::string>*>(ud)->push_back(fname);
                return SDL_ENUM_CONTINUE;
            },
            &children);
        for (const std::string& c : children) RemoveTree(path + "/" + c);
    }
    MakeWritable(path);
    return SDL_RemovePath(path.c_str());
}

// src 폴더를 dst 로 복사 (skipDirs 에 있는 하위 폴더 이름은 건너뜀). 복사한 파일 수 반환
int CopyTree(const std::string& src, const std::string& dst, const std::vector<std::string>& skipDirs)
{
    SDL_CreateDirectory(dst.c_str());
    std::vector<std::string> children;
    SDL_EnumerateDirectory(
        src.c_str(),
        [](void* ud, const char*, const char* fname) -> SDL_EnumerationResult {
            static_cast<std::vector<std::string>*>(ud)->push_back(fname);
            return SDL_ENUM_CONTINUE;
        },
        &children);
    int n = 0;
    for (const std::string& c : children) {
        const std::string s = src + "/" + c, d = dst + "/" + c;
        SDL_PathInfo info{};
        if (!SDL_GetPathInfo(s.c_str(), &info)) continue;
        if (info.type == SDL_PATHTYPE_DIRECTORY) {
            bool skip = false;
            for (const std::string& k : skipDirs)
                if (SDL_strcasecmp(k.c_str(), c.c_str()) == 0) skip = true;
            if (!skip) n += CopyTree(s, d, {});
        } else {
            MakeWritable(d);
            if (SDL_CopyFile(s.c_str(), d.c_str())) {
                MakeWritable(d);
                ++n;
            }
        }
    }
    return n;
}

} // namespace

namespace {
// 패키지 안의 .video 가 압축본을 가리키게 (원본 이름·해상도)
bool PointVideoAssetTo(const std::string& assetPath, const std::string& fileName, const VideoPackResult& r)
{
    std::string text;
    if (SDL_IOStream* io = SDL_IOFromFile(assetPath.c_str(), "rb")) {
        const Sint64 n = SDL_GetIOSize(io);
        text.resize(static_cast<size_t>(std::max<Sint64>(0, n)));
        if (n > 0) SDL_ReadIO(io, text.data(), text.size());
        SDL_CloseIO(io);
    }
    nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_object() || !j.contains("data") || !j["data"].is_object()) return false;
    j["data"]["source"] = fileName;
    j["data"]["width"] = r.width;
    j["data"]["height"] = r.height;
    const std::string outText = j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    MakeWritable(assetPath);
    SDL_IOStream* io = SDL_IOFromFile(assetPath.c_str(), "wb");
    if (!io) return false;
    const bool ok = SDL_WriteIO(io, outText.data(), outText.size()) == outText.size();
    SDL_CloseIO(io);
    return ok;
}
std::string LowerPath(std::string s)
{
    for (char& c : s) c = c == '\\' ? '/' : static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    return s;
}
} // namespace

int Packager::PackVideos(const std::string& outContent)
{
    struct Done
    {
        std::string finalName;
        VideoPackResult r;
    };
    std::map<std::string, Done> bySource; // 같은 원본을 가리키는 애셋은 한 번만 압축하고 결과를 나눠 쓴다
    std::set<std::string> taken;          // 출력 폴더에서 이미 쓰는 파일 (다른 애셋의 원본·압축본) — 덮어쓰지 않는다
    auto dirOf = [&](const VideoJob& j) {
        const std::string assetPath = outContent + "/" + j.relAsset;
        return assetPath.substr(0, assetPath.find_last_of('/'));
    };
    for (const VideoJob& j : m_videoJobs) taken.insert(LowerPath(dirOf(j) + "/" + j.source));
    int done = 0;
    int64_t before = 0, after = 0;
    for (const VideoJob& j : m_videoJobs) {
        const std::string assetPath = outContent + "/" + j.relAsset;
        const std::string dir = dirOf(j);
        const std::string copied = dir + "/" + j.source; // CopyTree 가 복사해 둔 원본
        const std::string key = LowerPath(copied);
        if (auto it = bySource.find(key); it != bySource.end()) {
            if (it->second.r.compressed && !PointVideoAssetTo(assetPath, it->second.finalName, it->second.r))
                CE_LOGE(Package, "동영상 애셋을 고치지 못했습니다: %s", assetPath.c_str());
            CE_LOGI(Package, "동영상 %s: 같은 원본(%s) — 앞의 결과 사용", j.relAsset.c_str(), j.source.c_str());
            ++done;
            continue;
        }
        const size_t dot = j.source.find_last_of('.');
        const std::string stem = dot == std::string::npos ? j.source : j.source.substr(0, dot);
        // 최종 이름: <stem>.mp4. 다른 파일과 겹치면 <stem>_packed[N].mp4
        std::string finalName = stem + ".mp4";
        for (int n = 1; LowerPath(dir + "/" + finalName) != key && (taken.count(LowerPath(dir + "/" + finalName)) ||
                                                                     SDL_GetPathInfo((dir + "/" + finalName).c_str(), nullptr));
             ++n)
            finalName = stem + "_packed" + (n > 1 ? std::to_string(n) : std::string()) + ".mp4";
        const std::string tmp = dir + "/" + stem + ".packing.mp4";
        VideoPackResult r;
        PackVideo(copied, tmp, j.settings, r);
        if (r.compressed) {
            // 압축본을 먼저 제자리에 두고 (같은 이름이면 원본을 대체), 성공한 뒤에만 원본을 지운다
            std::error_code ec;
            MakeWritable(dir + "/" + finalName);
            std::filesystem::rename(FsPath(tmp), FsPath(dir + "/" + finalName), ec);
            if (ec) {
                CE_LOGE(Package, "동영상 압축본을 두지 못해 원본을 씁니다 %s: %s", tmp.c_str(), ec.message().c_str());
                std::filesystem::remove(FsPath(tmp), ec);
                r.compressed = false;
                r.bytesAfter = r.bytesBefore;
            } else {
                if (LowerPath(dir + "/" + finalName) != key) {
                    MakeWritable(copied);
                    std::filesystem::remove(FsPath(copied), ec);
                }
                taken.insert(LowerPath(dir + "/" + finalName));
                if (!PointVideoAssetTo(assetPath, finalName, r)) CE_LOGE(Package, "동영상 애셋을 고치지 못했습니다: %s", assetPath.c_str());
            }
        }
        bySource[key] = { finalName, r };
        before += r.bytesBefore;
        after += r.bytesAfter;
        ++done;
        if (r.compressed && !r.loadTimeOk) CE_LOGW(Package, "동영상 %s: %s", j.relAsset.c_str(), r.note.c_str());
        else CE_LOGI(Package, "동영상 %s: %s", j.relAsset.c_str(), r.note.c_str());
    }
    if (done)
        CE_LOGI(Package, "동영상 %d개: %s → %s (%.0f%%)", done, Mb(before).c_str(), Mb(after).c_str(),
                100.0 * static_cast<double>(after) / static_cast<double>(std::max<int64_t>(1, before)));
    return done;
}

Packager::~Packager()
{
    if (m_thread.joinable()) m_thread.join();
}

std::string Packager::Status()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_status;
}

std::string Packager::OutputDir()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_outputDir;
}

void Packager::SetStatus(const std::string& s, float progress)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status = s;
    }
    m_progress = progress;
    CE_LOGI(Package, "%s", s.c_str());
}

bool Packager::RunProcess(const std::vector<std::string>& args, int& exitCode)
{
    // 창 없이 실행 (에디터는 콘솔을 떼어 내므로 cmake 등이 콘솔 창을 띄우지 않게). 오류 줄만 로그에
    exitCode = ProjectTools::RunProcess(args, [](const std::string& line) {
        if (line.find("error") != std::string::npos || line.find("오류") != std::string::npos || line.find("[패키지]") != std::string::npos)
            CE_LOGW(Package, "  %s", line.c_str());
    });
    if (exitCode == -1) {
        CE_LOGE(Package, "실행 실패 %s", args.empty() ? "" : args[0].c_str());
        return false;
    }
    return true;
}

bool Packager::Start(const std::string& platform, PackageLevel level)
{
    if (m_running) return false;
    if (m_thread.joinable()) m_thread.join();
    m_running = true;
    m_succeeded = false;
    m_progress = 0.0f;
    // 메인 스레드에서 설정·매니페스트를 확정
    const ProjectSettings& ps = Project::Settings();
    m_gameName = SafePackageName(ps.gameName);
    m_level = level;
    m_steamAppId = ps.steamAppId;
    m_steamAppIdFile = ps.steamAppIdFileInPackage;
    m_steamDllDir = Project::SteamDllDir();
    m_gameJson = SavedDir() + "package_game.json";
    m_manifestTemp = SavedDir() + "package_manifest.json";
    // 폴더를 먼저 만든다 (WriteFileAtomic 은 폴더를 만들지 않아 첫 패키징에 game.json 이 빠졌다)
    SDL_CreateDirectory(SavedDir().c_str());
    AssetManager::Rescan();
    m_videoJobs.clear();
    for (const AssetManager::Entry& e : AssetManager::Entries()) {
        if (e.type != AssetType::Video) continue;
        auto v = AssetManager::Get<VideoAsset>(AssetRef{ e.guid });
        if (!v || v->source.empty()) continue;
        const std::string content = AssetManager::ContentDir() + "/";
        if (e.path.compare(0, content.size(), content) != 0) continue;
        m_videoJobs.push_back({ e.path.substr(content.size()), v->source,
                                { static_cast<int>(v->compression), v->maxHeight, v->audioKbps } });
    }
    if (!Project::SaveTo(ps, m_gameJson) || !AssetManager::WriteManifest(m_manifestTemp)) {
        SetStatus("게임 설정·매니페스트 저장 실패", 1.0f);
        m_running = false;
        return false;
    }

    if (platform == "windows") {
        m_thread = std::thread([this] { RunWindows(); });
    } else if (platform == "android") {
        m_thread = std::thread([this] {
            RunScript(Project::EngineDir() + "/tools/package/android/build_android.ps1", { "-GameJson", m_gameJson, "-Manifest", m_manifestTemp, "-ContentDir", Project::ContentDir() });
        });
    } else if (platform == "ios") {
        m_thread = std::thread([this] {
            RunScript(Project::EngineDir() + "/tools/package/ios/prepare_ios.ps1", { "-GameJson", m_gameJson, "-Manifest", m_manifestTemp, "-ContentDir", Project::ContentDir() });
        });
    } else {
        m_running = false;
        return false;
    }
    return true;
}

void Packager::RunScript(const std::string& script, const std::vector<std::string>& extra)
{
    SetStatus("스크립트 실행: " + script, 0.1f);
    std::vector<std::string> args = { "powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script };
    args.insert(args.end(), extra.begin(), extra.end());
    int code = -1;
    const bool ok = RunProcess(args, code) && code == 0;
    SetStatus(ok ? "완료" : "실패 (Output Log 참고, 코드 " + std::to_string(code) + ")", 1.0f);
    m_succeeded = ok;
    m_running = false;
}

void Packager::RunWindows()
{
    const std::string& src = Project::ProjectDir(); // 결과는 <프로젝트>/Packaged/Windows/<게임>
    const std::string engine = Project::EngineDir(); // 라이선스 등 엔진 파일
    const std::string gameExe = Project::GameExeName();
    const std::string gameStem = gameExe.substr(0, gameExe.size() - 4);
    // 단계별 출력 폴더: 출시용(Shipping)은 <게임>, 개발용은 <게임>-Debug / <게임>-Development (서로 덮어쓰지 않게)
    const bool shipping = m_level == PackageLevel::Shipping;
    const std::string levelName = PackageLevelName(m_level);
    const std::string config = PackageLevelConfig(m_level);
    const std::string out = src + "/Packaged/Windows/" + m_gameName + (shipping ? "" : "-" + levelName);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_outputDir = out;
    }
    // 1) 빌드 (게임 런타임 + 셰이더). 구성 목록(Debug;Release;Shipping)이 바뀐 옛 빌드 폴더도 되도록 먼저 다시 구성한다
    SetStatus(levelName + " 빌드 중 (ce_game, 구성 " + config + (shipping ? ", 개발 도구 제외" : ", 개발 도구 포함") + ")...", 0.05f);
    int code = -1;
    if (!RunProcess({ CE_CMAKE_COMMAND, CE_BUILD_DIR }, code) || code != 0) {
        SetStatus("CMake 구성 실패 (코드 " + std::to_string(code) + ") — Output Log 의 오류 확인", 1.0f);
        m_running = false;
        return;
    }
    if (!RunProcess({ CE_CMAKE_COMMAND, "--build", CE_BUILD_DIR, "--config", config, "--target", "ce_game" }, code) || code != 0) {
        SetStatus("빌드 실패 (코드 " + std::to_string(code) + ") — Output Log 의 오류 확인", 1.0f);
        m_running = false;
        return;
    }
    if (m_level == PackageLevel::Debug)
        CE_LOGW(Package, "Debug 패키지는 디버그 C 런타임(VC++ 디버그 DLL)이 있는 개발 PC 에서만 실행됩니다 — 배포에는 Development·Shipping");
    const std::string bin = std::string(CE_RUNTIME_DIR) + "/" + config;
    // 2) 출력 폴더 정리
    SetStatus("출력 폴더 준비: " + out, 0.6f);
    RemoveTree(out);
    SDL_CreateDirectory((src + "/Packaged").c_str());
    SDL_CreateDirectory((src + "/Packaged/Windows").c_str());
    SDL_CreateDirectory(out.c_str());
    // 3) 실행 파일·셰이더
    if (!SDL_CopyFile((bin + "/" + gameExe).c_str(), (out + "/" + m_gameName + ".exe").c_str())) {
        SetStatus("실행 파일 복사 실패", 1.0f);
        m_running = false;
        return;
    }
    CopyTree(bin + "/shaders", out + "/shaders", {});
    CopyTree(bin + "/fonts", out + "/fonts", {}); // UI 기본 글꼴 (OFL)
    // 심볼(.pdb)은 배포 폴더 밖 <출력>_Symbols 에 둔다 — 사용자가 보낸 크래시 보고서(minidump.dmp)를 열 때 심볼 경로로 지정
    {
        const std::string sym = out + "_Symbols";
        RemoveTree(sym);
        SDL_CreateDirectory(sym.c_str());
        if (!SDL_CopyFile((bin + "/" + gameStem + ".pdb").c_str(), (sym + "/" + gameStem + ".pdb").c_str()))
            CE_LOGW(Package, "ce_game.pdb 복사 실패 — 크래시 덤프를 심볼 없이 봐야 합니다 (%s)", SDL_GetError());
    }
    // 4) 콘텐츠 (원본 소스 FBX·이미지 폴더는 제외)
    SetStatus("콘텐츠 복사...", 0.75f);
    const int files = CopyTree(Project::ContentDir(), out + "/content", { "source" });
    // 4-1) 동영상 압축 (H.264+AAC, 애셋 설정)
    if (!m_videoJobs.empty()) {
        SetStatus("동영상 압축 " + std::to_string(m_videoJobs.size()) + "개...", 0.8f);
        PackVideos(out + "/content");
    }
    // 5) 설정·매니페스트·라이선스
    if (!SDL_CopyFile(m_gameJson.c_str(), (out + "/game.json").c_str()) ||
        !SDL_CopyFile(m_manifestTemp.c_str(), (out + "/content/manifest.json").c_str())) {
        SetStatus("game.json·매니페스트 복사 실패", 1.0f);
        m_running = false;
        return;
    }
    SDL_CopyFile((engine + "/THIRD_PARTY_LICENSES.md").c_str(), (out + "/THIRD_PARTY_LICENSES.md").c_str());
    // Steam: App ID 가 있으면 steam_api64.dll (+ 테스트용 steam_appid.txt)
    if (m_steamAppId > 0) {
        const std::string dll = m_steamDllDir + "/steam_api64.dll";
        if (SDL_CopyFile(dll.c_str(), (out + "/steam_api64.dll").c_str())) {
            if (m_steamAppIdFile)
                if (SDL_IOStream* io = SDL_IOFromFile((out + "/steam_appid.txt").c_str(), "w")) {
                    SDL_IOprintf(io, "%d", m_steamAppId);
                    SDL_CloseIO(io);
                }
            SetStatus("Steam 포함 (App " + std::to_string(m_steamAppId) + ")", 0.95f);
        } else {
            CE_LOGW(Package, "Steam App ID 는 있지만 %s 가 없습니다 — Steam 없이 패키징 (Steamworks SDK 의 redistributable_bin/win64 에서 복사)", dll.c_str());
        }
    }
    SetStatus("완료 (" + levelName + (shipping ? ", 출시용" : ", 개발 도구 포함 — 게임 MCP 127.0.0.1:8766") + "): " + out + " (콘텐츠 파일 " + std::to_string(files) + "개)", 1.0f);
    m_succeeded = true;
    m_running = false;
}

} // namespace ce::editor
