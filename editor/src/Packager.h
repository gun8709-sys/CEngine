#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ce/Pak.h"
#include "ce/Project.h"

namespace ce::editor {

// 게임 이름 → 패키지 폴더·실행 파일 이름 (경로 문자·끝의 점/공백·"."/".."·Windows 예약 이름은 "Game" 등으로 바꾼다)
std::string SafePackageName(std::string name);

// ─── 동영상 패키징 압축 (docs/VIDEO.md) ───
struct VideoPackSettings
{
    int  compression = 1; // VideoCompression: 0 원본, 1 균형, 2 작게
    int  maxHeight = 0;
    int  audioKbps = 128;
};
struct VideoPackResult
{
    bool        compressed = false; // false = 원본 그대로 (설정 None·실패·더 커짐)
    int64_t     bytesBefore = 0, bytesAfter = 0;
    int         width = 0, height = 0, videoKbps = 0;
    double      encodeSeconds = 0;
    double      firstFrameBeforeMs = -1, firstFrameAfterMs = -1; // 열기 + 첫 프레임 (3번 중 최소)
    bool        loadTimeOk = true; // 압축본 로드 시간이 원본의 1.5배 + 30ms 이내
    std::string note;              // 결과 한 줄 (로그·Details)
};
// src(원본) → dst(.mp4). 압축이 오히려 크거나 실패하면 원본을 dst 로 복사하고 compressed=false
bool PackVideo(const std::string& src, const std::string& dst, const VideoPackSettings& s, VideoPackResult& r);

// 프로젝트 패키징 (UE Package Project 대응). 백그라운드 스레드에서 진행하고 Output Log 로 경과를 남긴다.
//   windows : 단계별 빌드(Debug·Release·Shipping 구성) → Packaged/Windows/<게임 이름>[-Debug|-Development]/ 에
//             실행 파일·shaders·content·game.json·manifest·라이선스. Shipping(출시용)만 개발 도구(게임 MCP)가 빠진다
//   android : tools/package/android/build_android.ps1 (Android SDK/NDK 필요)
//   ios     : tools/package/ios/ 의 스크립트·안내 (macOS + Xcode 필요)
class Packager
{
public:
    ~Packager();
    bool Start(const std::string& platform, PackageLevel level); // 이미 진행 중이면 false
    // 다음 Start 한 번: 이번 결과 배치를 기준 배치(<프로젝트>/PakLayout)로 기록 (출시한 빌드에서). 기준이 없으면 자동으로 만든다
    void SetRecordLayout(bool record) { m_recordLayout = record; }
    PackageLevel Level() const { return m_level; }
    bool IsRunning() const { return m_running; }
    bool LastSucceeded() const { return m_succeeded; }
    std::string Status();
    std::string OutputDir();
    float Progress() const { return m_progress; }

private:
    void RunWindows();
    int  PackVideos(const std::string& outContent); // 출력 content 의 동영상 애셋을 압축. 처리한 수
    bool ProtectContent(const std::string& out, std::string& note); // content/ → content.cepak + 키 주입 (docs/PACKAGE_PROTECTION.md)
    void RunScript(const std::string& script, const std::vector<std::string>& args);
    void SetStatus(const std::string& s, float progress);
    bool RunProcess(const std::vector<std::string>& args, int& exitCode);

    std::thread       m_thread;
    std::atomic<bool> m_running{ false };
    std::atomic<bool> m_succeeded{ false };
    std::atomic<float> m_progress{ 0.0f };
    std::mutex        m_mutex;
    std::string       m_status;
    std::string       m_outputDir;
    // 시작 시 메인 스레드에서 확정해 두는 값
    PackageLevel      m_level = PackageLevel::Development;
    ContentProtection m_protection = ContentProtection::Off;
    std::string       m_keyFile;
    std::string       m_layoutFile;     // 기준 배치 (출시 빌드 기록, 저장소에 둔다) — 이것을 이어 쓴다
    std::string       m_lastLayoutFile; // 마지막 패키징 결과 배치 (Saved)
    bool              m_recordLayout = false;
    bool              m_recordThisRun = false;
    std::string       m_gameName;
    std::string       m_gameJson;
    std::string       m_manifestTemp;
    int               m_steamAppId = 0;
    bool              m_steamAppIdFile = true;
    std::string       m_steamDllDir;
    struct VideoJob
    {
        std::string relAsset;  // content 기준 .video 경로
        std::string source;    // 원본 파일 이름 (애셋 옆)
        VideoPackSettings settings;
    };
    std::vector<VideoJob> m_videoJobs;
};

} // namespace ce::editor
