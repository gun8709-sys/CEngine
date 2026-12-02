#include "Packager.h"
#include "ce/Asset.h"
#include "ce/BodyTracking.h"
#include "ce/Log.h"
#include "ce/Project.h"
#include "ce/Video.h"
#include "PakWriter.h"
#include "ProjectTools.h"

#include <SDL3/SDL.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <map>
#include <regex>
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

// 몸 추적(BodyTracker)을 쓰는가 — 쓰면 추론 런타임·모델을 패키지에 넣는다 (안 쓰면 용량을 늘리지 않는다).
// 콘텐츠 씬의 "type": "BodyTracker" (최상위 source/ 원본 폴더는 패키지에 안 들어가므로 제외) 또는 프로젝트 C++ 에서 BodyTracker 를 쓰는 경우.
// tools/package/body_tracking.ps1 (Android·iOS) 과 같은 규칙
void ListDir(const std::string& dir, std::vector<std::string>& out)
{
    SDL_EnumerateDirectory(
        dir.c_str(),
        [](void* ud, const char*, const char* fname) -> SDL_EnumerationResult {
            static_cast<std::vector<std::string>*>(ud)->push_back(fname);
            return SDL_ENUM_CONTINUE;
        },
        &out);
}

bool FileContains(const std::string& path, const std::regex& re)
{
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) return false;
    const char* p = static_cast<const char*>(data);
    const bool found = std::regex_search(p, p + size, re);
    SDL_free(data);
    return found;
}

bool HasExt(const std::string& name, std::initializer_list<const char*> exts)
{
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    for (const char* e : exts)
        if (SDL_strcasecmp(name.c_str() + dot, e) == 0) return true;
    return false;
}

bool TreeContains(const std::string& dir, bool top, std::initializer_list<const char*> exts, const std::regex& re)
{
    std::vector<std::string> children;
    ListDir(dir, children);
    for (const std::string& c : children) {
        const std::string p = dir + "/" + c;
        SDL_PathInfo info{};
        if (!SDL_GetPathInfo(p.c_str(), &info)) continue;
        if (info.type == SDL_PATHTYPE_DIRECTORY) {
            if (top && SDL_strcasecmp(c.c_str(), "source") == 0) continue; // 콘텐츠 원본 FBX·이미지 폴더 (CopyTree 와 같은 제외)
            if (TreeContains(p, false, exts, re)) return true;
        } else if (HasExt(c, exts) && FileContains(p, re)) {
            return true;
        }
    }
    return false;
}

bool UsesBodyTracking(const std::string& contentDir, const std::string& projectDir)
{
    static const std::regex sceneType(R"re("type"\s*:\s*"BodyTracker")re");
    static const std::regex codeName(R"(\bBodyTracker\b)");
    if (TreeContains(contentDir, true, { ".scene" }, sceneType)) return true;
    return !projectDir.empty() && TreeContains(projectDir + "/Source", false, { ".h", ".hpp", ".cpp" }, codeName);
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
    // 콘텐츠 보호 (docs/PACKAGE_PROTECTION.md): Shipping 은 항상(끔이어도 IndexOnly), Development 는 선택, Debug 는 끔
    {
        const int setting = std::clamp(ps.contentProtection, 0, 2);
        int p = 0;
        if (level == PackageLevel::Shipping) p = std::max(setting, 1);
        else if (level == PackageLevel::Development && ps.protectDevelopment) p = setting;
        m_protection = static_cast<ContentProtection>(p);
    }
    m_keyFile = PakKeyFile(SavedDir() + "Keys/ContentKeys.json");
    {
        const std::string layoutName = m_gameName + "-" + platform + "-" + PackageLevelName(level); // CE_PAK_LAYOUT_DIR 을 여러 프로젝트가 같이 써도 겹치지 않게
        m_layoutFile = PakLayoutFile(Project::ProjectDir() + "/PakLayout", layoutName);
        m_lastLayoutFile = SavedDir() + "PakLayout/" + layoutName + ".last.json";
        m_recordThisRun = m_recordLayout;
        m_recordLayout = false;
    }
    if (platform != "windows" && m_protection != ContentProtection::Off)
        CE_LOGW(Package, "콘텐츠 보호(묶음 파일)는 아직 Windows 패키지만 지원합니다 — %s 패키지는 원본 content 로 나갑니다", platform.c_str());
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
            RunScript(Project::EngineDir() + "/tools/package/android/build_android.ps1", { "-GameJson", m_gameJson, "-Manifest", m_manifestTemp, "-ContentDir", Project::ContentDir(), "-Level", PackageLevelName(m_level) });
        });
    } else if (platform == "ios") {
        m_thread = std::thread([this] {
            RunScript(Project::EngineDir() + "/tools/package/ios/prepare_ios.ps1", { "-GameJson", m_gameJson, "-Manifest", m_manifestTemp, "-ContentDir", Project::ContentDir(), "-Level", PackageLevelName(m_level) });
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

namespace {
// 보호 패키지에서는 content/·shaders/·fonts/ 원본 폴더가 없다. 프로젝트 C++ 가 이 폴더를 파일 API 로 직접 열거나 나열하면 실행 중 실패하므로
// 패키징 때 찾아 경고한다. 콘텐츠 경로 단서가 앞뒤 3줄 안에 있는 읽기만 (쓰기 모드 "w"·"a" 는 저장 파일이라 제외). 결과 = "파일:줄: 코드"
std::vector<std::string> FindDirectContentReads(const std::string& projectDir, size_t& more)
{
    static const char* opens[] = { "fopen",         "_wfopen",          "ifstream",          "fstream",          "SDL_IOFromFile",
                                   "SDL_LoadFile",  "CreateFileW",      "CreateFileA",       "CreateFile(",      "stbi_load(",
                                   "directory_iterator", "SDL_EnumerateDirectory", "SDL_GlobDirectory" };
    static const char* hints[] = { "ContentDir", "content/", "Content/", "shaders/", "fonts/", "\"content\"", "\"shaders\"", "\"fonts\"" };
    constexpr size_t kMax = 20;
    std::vector<std::string> found;
    more = 0;
    std::error_code ec;
    const std::filesystem::path src = std::filesystem::path(std::u8string(projectDir.begin(), projectDir.end())) / "Source";
    for (auto it = std::filesystem::recursive_directory_iterator(src, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string ext;
        for (char8_t c : it->path().extension().u8string()) ext += static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
        if (ext != ".cpp" && ext != ".h" && ext != ".hpp" && ext != ".cc" && ext != ".inl") continue;
        const std::u8string u8 = it->path().generic_u8string(); // 로그에 '/' 로만
        const std::string file(u8.begin(), u8.end());
        size_t size = 0;
        char* data = static_cast<char*>(SDL_LoadFile(file.c_str(), &size));
        if (!data) continue;
        std::vector<std::string> lines;
        for (size_t at = 0; at < size;) {
            const char* nl = static_cast<const char*>(std::memchr(data + at, '\n', size - at));
            const size_t end = nl ? static_cast<size_t>(nl - data) : size;
            std::string line(data + at, end - at);
            // 줄 주석 제거 (문자열 안의 // 는 드물어 무시)
            const size_t cmt = line.find("//");
            if (cmt != std::string::npos) line.erase(cmt);
            lines.push_back(std::move(line));
            at = end + 1;
        }
        SDL_free(data);
        auto hinted = [&](size_t i) {
            for (size_t k = i >= 3 ? i - 3 : 0; k < lines.size() && k <= i + 3; ++k)
                for (const char* h : hints)
                    if (lines[k].find(h) != std::string::npos) return true;
            return false;
        };
        for (size_t i = 0; i < lines.size(); ++i) {
            const std::string& line = lines[i];
            bool open = false;
            for (const char* o : opens) open = open || line.find(o) != std::string::npos;
            if (!open || !hinted(i)) continue;
            static const char* writes[] = { "\"w\"", "\"wb\"", "\"wt\"", "\"w+", "\"a\"", "\"ab\"", "\"a+", "ofstream", "ios::out", "GENERIC_WRITE" };
            bool write = false;
            for (const char* w : writes) write = write || line.find(w) != std::string::npos;
            if (write) continue;
            if (found.size() >= kMax) {
                ++more;
                continue;
            }
            std::string code = line.substr(std::min(line.find_first_not_of(" \t"), line.size()));
            while (!code.empty() && (code.back() == '\r' || code.back() == ' ')) code.pop_back();
            if (code.size() > 120) {
                size_t cut = 120;
                while (cut > 0 && (static_cast<unsigned char>(code[cut]) & 0xC0) == 0x80) --cut; // UTF-8 글자 중간에서 자르지 않게
                code = code.substr(0, cut) + "...";
            }
            std::string item = file;
            item += ":" + std::to_string(i + 1);
            item += ": ";
            item += code;
            found.push_back(std::move(item));
        }
    }
    return found;
}
} // namespace

// content/·shaders/·fonts/·game.json → content.cepak (+ 실행 시와 같은 경로로 전체 검증) → 실행 파일에 키 주입 → 원본 폴더 삭제.
// 어느 단계든 실패하면 묶음 파일을 지우고 원본을 남긴다 (패키징은 실패로 보고). note 에 결과 또는 실패 이유
bool Packager::ProtectContent(const std::string& out, std::string& note)
{
    const std::string pakFile = out + "/content.cepak";
    auto fail = [&](const std::string& why) {
        note = why;
        SDL_RemovePath(pakFile.c_str());
        return false;
    };
    {
        size_t more = 0;
        for (const std::string& d : FindDirectContentReads(Project::ProjectDir(), more))
            CE_LOGW(Package, "보호 패키지에는 content/·shaders/·fonts/ 원본이 없습니다 — 직접 파일 열기 대신 ce::Vfs::ReadFile 을 쓰세요: %s", d.c_str());
        if (more) CE_LOGW(Package, "직접 파일 열기 의심 %zu건 더 (위 20건만 표시)", more);
    }
    std::string why;
    if (!pak::SelfTest(&why)) return fail("암호 자가 진단 실패: " + why); // 감사받지 않은 라이브러리 버전 대비: RFC 시험 벡터
    const std::string exe = out + "/" + m_gameName + ".exe";
    if (CountPakMarkers(exe) != 1) return fail("게임 실행 파일의 키 자리 표식이 1곳이 아님 (빌드 최적화가 표식을 바꿨을 수 있음)");
    PakKeys keys;
    bool created = false;
    if (!LoadOrCreatePakKeys(m_keyFile, keys, created, why)) return fail(why);
    if (created)
        CE_LOGW(Package, "새 콘텐츠 키를 만들었습니다: %s — 따로 백업하고 저장소·패키지에 넣지 마세요. 팀·CI 는 CE_PAK_KEY_FILE 로 같은 키를 쓰세요",
                m_keyFile.c_str());
    std::vector<PakSource> sources = { { "content", out + "/content" }, { "shaders", out + "/shaders" }, { "fonts", out + "/fonts" },
                                       { "game.json", out + "/game.json" } };
    std::error_code mec;
    if (std::filesystem::is_directory(std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(out.c_str()))) / "models", mec))
        sources.push_back({ "models", out + "/models" }); // 몸 추적 모델
    // 지난 빌드 배치를 이어 쓴다 (바뀌지 않은 파일은 같은 위치 → Steam 등 블록 비교 패치가 작다)
    PakLayout previous, layout;
    bool baselineBroken = false;
    if (!LoadPakLayout(m_layoutFile, previous, why)) {
        // 기준 배치가 깨졌다 (병합 충돌 등): 출시판은 멈춘다 (몰래 새로 채우면 패치가 전체 크기가 된다). 기준 파일은 덮어쓰지 않는다
        if (m_level == PackageLevel::Shipping) return fail(why + " — 고치거나(저장소에서 되살리기) 지우면 새로 채웁니다");
        CE_LOGW(Package, "%s — 이번에는 새로 채웁니다 (기준 파일은 그대로 둠)", why.c_str());
        baselineBroken = true;
    }
    const bool hasPrevious = !previous.entries.empty();
    PakStats st;
    if (!WritePak(sources, pakFile, m_protection, keys, m_level == PackageLevel::Shipping ? 12 : 3, hasPrevious ? &previous : nullptr, layout,
                  st, why))
        return fail(why);
    // 실행 시와 같은 경로로 전부 다시 읽어 검증 (서명·짝 확인·복호·압축 풀기·해시) + 매니페스트의 모든 애셋을 경로로 찾을 수 있는지
    const auto t0 = SDL_GetTicksNS();
    {
        pak::RuntimeKeys rk;
        std::memcpy(rk.master, keys.master, 32);
        std::memcpy(rk.signPublic, keys.signPublic, 32);
        std::memcpy(rk.packId, st.packId, 32);
        rk.checkPackId = true;
        PakReader reader;
        if (!reader.Open(pakFile, rk, why)) return fail("만든 묶음 파일 검증 실패: " + why);
        std::vector<uint8_t> buf;
        for (const PakReader::Entry& e : reader.Entries()) {
            if (!reader.Read(e.path, buf, &why)) return fail("만든 묶음 파일 검증 실패 (" + e.path + "): " + why);
            if (!e.chunkSize) continue;
            // 조각 저장 파일은 부분 읽기로도 같은 바이트가 나오는지 (조각 경계를 걸치는 크기로)
            auto s = reader.OpenStream(e.path, nullptr, &why);
            if (!s) return fail("만든 묶음 파일 스트림 검증 실패 (" + e.path + "): " + why);
            std::vector<uint8_t> part(100000);
            for (uint64_t at = 0; at < s->Size(); at += part.size()) {
                size_t got = 0;
                if (!s->ReadAt(at, part.data(), part.size(), got, &why) || got == 0 ||
                    std::memcmp(part.data(), buf.data() + at, got) != 0)
                    return fail("만든 묶음 파일 스트림 검증 실패 (" + e.path + "): " + (why.empty() ? std::string("바이트가 다름") : why));
            }
        }
        if (!reader.Read("content/manifest.json", buf, &why)) return fail("묶음 파일에 매니페스트가 없음");
        const nlohmann::json man = nlohmann::json::parse(buf.begin(), buf.end(), nullptr, false);
        if (man.is_object() && man.contains("assets") && man["assets"].is_array())
            for (const auto& a : man["assets"])
                if (a.is_object() && a.contains("path") && a["path"].is_string() && !reader.Find("content/" + a["path"].get<std::string>()))
                    return fail("매니페스트의 애셋이 묶음 파일에 없음: " + a["path"].get<std::string>());
    }
    const double verifySec = static_cast<double>(SDL_GetTicksNS() - t0) / 1e9;
    if (!InjectPakKeys(exe, keys, st.packId, why)) return fail(why);
    // 배치: 마지막 결과는 항상 Saved 에, 기준 배치는 처음 한 번(없을 때)과 기록 요청 때만 (시험 빌드가 기준을 바꾸지 않게)
    if (!SavePakLayout(m_lastLayoutFile, layout)) CE_LOGW(Package, "마지막 배치 저장 실패: %s", m_lastLayoutFile.c_str());
    std::error_code lec;
    const bool baselineExists = std::filesystem::exists(std::filesystem::path(std::u8string(m_layoutFile.begin(), m_layoutFile.end())), lec);
    const char* layoutNote = "기준 유지";
    if (m_recordThisRun || (!baselineExists && !baselineBroken)) {
        if (SavePakLayout(m_layoutFile, layout)) layoutNote = baselineExists ? "기준 갱신" : "기준 새로 만듦";
        else {
            layoutNote = "기준 저장 실패";
            CE_LOGW(Package, "기준 배치 저장 실패: %s (읽기 전용이면 p4 edit 후 다시)", m_layoutFile.c_str());
        }
    }
    RemoveTree(out + "/content");
    RemoveTree(out + "/shaders");
    RemoveTree(out + "/fonts");
    RemoveTree(out + "/models");
    const double mb = static_cast<double>(st.rawBytes) / (1024.0 * 1024.0);
    char buf2[512];
    SDL_snprintf(buf2, sizeof(buf2), "%s: 파일 %d개, %.1fMB → %.1fMB (여유·빈자리 %.1fKB), 묶기 %.2f초, 검증 %.2f초 (%.0f MB/s), 배치 %s·%s 그대로 %d · 옮김 %d · 새 파일 %d, 조각 저장 %d",
                 ContentProtectionName(m_protection), st.files, mb, static_cast<double>(st.storedBytes) / (1024.0 * 1024.0),
                 static_cast<double>(st.gapBytes) / 1024.0, st.seconds, verifySec, verifySec > 0 ? mb / verifySec : 0.0,
                 st.compacted ? "새로 채움(빈자리 많음)" : hasPrevious ? "이어 씀" : "처음", layoutNote, st.kept, st.relocated, st.added, st.chunked);
    note = buf2;
    CE_LOGI(Package, "콘텐츠 보호 %s", note.c_str());
    return true;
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
    // 몸 추적: 콘텐츠가 BodyTracker 를 쓰면 추론 런타임(ONNX Runtime, MIT)과 모델(MoveNet, Apache-2.0)을 넣는다 (docs/BODY_TRACKING.md)
    bool bodyTracking = false;
    if (UsesBodyTracking(Project::ContentDir(), Project::ProjectDir())) {
        if (!BodyTracking::CompiledIn()) { // 빌드 폴더에 예전 dll·모델이 남아 있어도 실행 파일에 기능이 없다
            SetStatus("콘텐츠가 몸 추적을 쓰지만 이 엔진은 CE_BODY_TRACKING=OFF 로 빌드됐습니다 — ON 으로 다시 구성·빌드", 1.0f);
            m_running = false;
            return;
        }
        if (CopyTree(bin + "/models", out + "/models", {}) == 0 || !SDL_CopyFile((bin + "/onnxruntime.dll").c_str(), (out + "/onnxruntime.dll").c_str())) {
            SetStatus("몸 추적 런타임·모델 복사 실패 (빌드 폴더에 models/·onnxruntime.dll 이 없음 — CE_BODY_TRACKING=ON 으로 다시 빌드)", 1.0f);
            m_running = false;
            return;
        }
        // 고지문은 묶음 파일 밖 패키지 폴더에 (사용자가 볼 수 있게): MoveNet Apache-2.0 전문, ONNX Runtime 하위 구성요소 고지
        for (const char* f : { "models/LICENSE-MoveNet-Apache-2.0.txt", "ONNXRUNTIME_ThirdPartyNotices.txt" }) {
            const std::string s = bin + "/" + f, d = out + "/" + std::string(f).substr(std::string(f).find_last_of('/') + 1);
            if (!SDL_CopyFile(s.c_str(), d.c_str())) {
                SetStatus(std::string("몸 추적 라이선스 고지 복사 실패: ") + f, 1.0f);
                m_running = false;
                return;
            }
        }
        bodyTracking = true;
        SetStatus("몸 추적 포함 (ONNX Runtime + MoveNet)", 0.74f);
    }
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
    if (!SDL_CopyFile((engine + "/THIRD_PARTY_LICENSES.md").c_str(), (out + "/THIRD_PARTY_LICENSES.md").c_str())) {
        SetStatus("라이선스 고지(THIRD_PARTY_LICENSES.md) 복사 실패 — BSD 고지 의무 때문에 패키징을 멈춥니다", 1.0f);
        m_running = false;
        return;
    }
    // 6) 콘텐츠 보호: content/ → content.cepak, 실행 파일에 키 주입
    std::string protectNote = "콘텐츠 보호 끔";
    if (m_protection != ContentProtection::Off) {
        SetStatus(std::string("콘텐츠 묶기 (") + ContentProtectionName(m_protection) + ")...", 0.85f);
        if (!ProtectContent(out, protectNote)) {
            SetStatus("콘텐츠 보호 실패: " + protectNote, 1.0f);
            m_running = false;
            return;
        }
    }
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
    SetStatus("완료 (" + levelName + (shipping ? ", 출시용" : ", 개발 도구 포함 — 게임 MCP 127.0.0.1:8766") + "): " + out + " (콘텐츠 파일 " + std::to_string(files) + "개, " + protectNote + (bodyTracking ? ", 몸 추적 포함" : "") + ")", 1.0f);
    m_succeeded = true;
    m_running = false;
}

} // namespace ce::editor
