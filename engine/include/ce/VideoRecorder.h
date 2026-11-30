#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <memory>
#include <string>

namespace ce {

// 개발용 동영상 녹화 (H.264 MP4). 화면을 캡처하지 않고 엔진이 그린 GPU 텍스처를 직접 읽어 인코딩하므로
// 창이 포커스를 갖고 있지 않아도, 다른 창에 가려져 있어도 그대로 녹화된다.
//   - GPU → CPU 읽기는 펜스로 몇 프레임 늦게 비동기로 회수 (렌더 루프를 멈춰 세우지 않음)
//   - 인코딩은 별도 스레드 (Windows Media Foundation H.264, OS 내장이라 추가 라이선스 없음)
//   - fps 에 맞춰 프레임을 고르고, 타임스탬프는 실제 경과 시간 (게임이 느려도 길이가 실제 시간과 같다)
//   - 녹화 중 텍스처 크기가 바뀌면 첫 프레임 크기에 맞춰 늘이거나 줄인다
// 사용: Start() → 매 프레임 렌더 커맨드 버퍼를 제출한 뒤 Capture(텍스처) → Stop().
// 텍스처는 R8G8B8A8 또는 B8G8R8A8 이어야 한다 (알파는 무시, PIP 의 투명 배경은 검정).
// 현재 Windows 전용 (다른 플랫폼은 Start 가 false).
class VideoRecorder
{
public:
    struct Options
    {
        std::string path;           // 비우면 DefaultPath("Recording")
        uint32_t    fps = 30;
        uint32_t    bitrate = 0;    // bps, 0 = 해상도·fps 로 자동
        float       maxSeconds = 0; // 0 = 무제한, 지나면 자동 정지
    };

    VideoRecorder();
    ~VideoRecorder();
    VideoRecorder(const VideoRecorder&) = delete;
    VideoRecorder& operator=(const VideoRecorder&) = delete;

    bool Start(SDL_GPUDevice* device, const Options& options);
    void Stop(); // 남은 프레임까지 인코딩하고 파일을 닫는다 (블록)
    bool IsRecording() const;

    // 이번 프레임 렌더를 제출한 뒤 호출. 내부에서 복사용 커맨드 버퍼를 따로 제출한다
    void Capture(SDL_GPUTexture* texture, uint32_t width, uint32_t height, SDL_GPUTextureFormat format);

    const std::string& Path() const;
    double   Seconds() const;        // 녹화 경과 시간
    uint64_t FramesEncoded() const;
    uint64_t FramesDropped() const;  // 인코더가 밀려서 버린 프레임

    // <실행 파일 폴더>/Saved/Recordings/<tag>_YYYYMMDD_HHMMSS.mp4
    static std::string DefaultPath(const char* tag);

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace ce
