#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ce::editor {

// 게임 이름 → 패키지 폴더·실행 파일 이름 (경로 문자·끝의 점/공백·"."/".."·Windows 예약 이름은 "Game" 등으로 바꾼다)
std::string SafePackageName(std::string name);

// 프로젝트 패키징 (UE Package Project 대응). 백그라운드 스레드에서 진행하고 Output Log 로 경과를 남긴다.
//   windows : Release 빌드 → Packaged/Windows/<게임 이름>/ 에 실행 파일·shaders·content·game.json·manifest·라이선스
//   android : tools/package/android/build_android.ps1 (Android SDK/NDK 필요)
//   ios     : tools/package/ios/ 의 스크립트·안내 (macOS + Xcode 필요)
class Packager
{
public:
    ~Packager();
    bool Start(const std::string& platform); // 이미 진행 중이면 false
    bool IsRunning() const { return m_running; }
    bool LastSucceeded() const { return m_succeeded; }
    std::string Status();
    std::string OutputDir();
    float Progress() const { return m_progress; }

private:
    void RunWindows();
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
    std::string       m_gameName;
    std::string       m_gameJson;
    std::string       m_manifestTemp;
    int               m_steamAppId = 0;
    bool              m_steamAppIdFile = true;
    std::string       m_steamDllDir;
};

} // namespace ce::editor
