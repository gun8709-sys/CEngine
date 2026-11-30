#pragma once
#include <SDL3/SDL.h>
#include <mutex>
#include <string>
#include <vector>

namespace ce::editor {

// SDL 로그 출력을 가로채 Output Log 패널에 보여 준다 (UE Output Log 대응). 기존 출력(콘솔·디버거)도 그대로 유지.
// 실행 파일 옆 editor.log 에도 남긴다.
class EditorLog
{
public:
    struct Entry
    {
        SDL_LogPriority priority;
        double          time; // 에디터 시작 후 초
        std::string     text;
    };

    static void Install();
    static void Uninstall();

    // 잠금 상태에서 entries 를 넘겨준다 (UI 그리는 동안만 유지)
    template <class F> static void Read(F&& fn)
    {
        std::lock_guard<std::mutex> lock(Mutex());
        fn(Entries());
    }
    static void Clear();
    static uint64_t Version(); // 새 항목이 들어올 때마다 증가 (자동 스크롤 판단)

private:
    static std::mutex& Mutex();
    static std::vector<Entry>& Entries();
};

} // namespace ce::editor
