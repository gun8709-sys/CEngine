#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ce {

// 시스템 전역 키보드 단축키 (창이 포커스가 없어도, 창이 아예 없어도 — 트레이 상주 중에도 — 받는다).
// Windows RegisterHotKey 를 전용 스레드에서 돌리고, 눌린 단축키 콜백은 메인 스레드 Poll() 에서 부른다.
// 등록한 조합은 다른 프로그램에 전달되지 않는다 (다른 프로그램이 먼저 등록했으면 Start 때 경고 후 건너뜀).
//
//   GlobalHotkeys keys;
//   keys.Bind("Ctrl+Alt+F9", [&]{ ToggleRecording(); }, "녹화 시작/정지");
//   keys.Start();          // 이후 매 프레임 keys.Poll();
//
// 키 이름: A~Z, 0~9, F1~F24, Space, Enter, Tab, Esc, Insert, Delete, Home, End, PageUp, PageDown,
//          Up, Down, Left, Right, Pause, PrintScreen. 조합: Ctrl, Shift, Alt, Win ('+' 로 연결, 대소문자 무관)
// 현재 Windows 전용 (다른 플랫폼은 Start 가 false).
class GlobalHotkeys
{
public:
    GlobalHotkeys();
    ~GlobalHotkeys();

    // Start() 전에 등록. 키 문자열을 해석하지 못하면 false
    bool Bind(const std::string& keys, std::function<void()> callback, const std::string& description = {});
    bool Start();
    void Stop();
    bool IsRunning() const;
    void Poll(); // 메인 스레드에서 매 프레임

    // 등록 목록 (로그·도움말용) "Ctrl+Alt+F9 — 녹화 시작/정지" 줄들
    std::string Describe() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace ce
