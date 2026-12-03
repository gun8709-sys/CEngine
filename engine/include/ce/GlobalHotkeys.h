#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ce {

// 시스템 전역 키보드 단축키 (창이 포커스가 없어도, 창이 아예 없어도 — 트레이 상주 중에도 — 받는다).
// Windows RegisterHotKey 를 전용 스레드에서 돌리고, 눌린 단축키 콜백은 메인 스레드 Poll() 에서 부른다.
// 눌리면 SDL 사용자 이벤트(SDL_RegisterEvents 로 받은 번호)도 하나 넣어 이벤트 대기 중인 메인 루프를 깨운다
// (받는 쪽은 그 이벤트를 무시하고 Poll() 만 부르면 된다).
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

    // Start() 전에(또는 Stop() 뒤에) 등록. 키 문자열을 해석하지 못하거나 실행 중이면 false
    bool Bind(const std::string& keys, std::function<void()> callback, const std::string& description = {});
    // 하나도 등록하지 못하면 false (그래도 IsRunning 은 true — 다시 부를 필요 없음). 바인딩이 없으면 true
    bool Start();
    void Stop();
    bool IsRunning() const;
    int RegisteredCount() const; // 실제로 등록된 단축키 수 (실행 중이 아니면 0)
    void Poll(); // 메인 스레드에서 매 프레임

    // 키 문자열 해석만 한다 (등록 없음). mods = MOD_ALT(1)|MOD_CONTROL(2)|MOD_SHIFT(4)|MOD_WIN(8), vk = Windows 가상 키.
    // 해석하지 못하거나 Windows 가 아니면 false
    static bool ParseKeys(const std::string& keys, uint32_t& mods, uint32_t& vk);

    // 등록 목록 (로그·도움말용) "Ctrl+Alt+F9 — 녹화 시작/정지" 줄들
    std::string Describe() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace ce
