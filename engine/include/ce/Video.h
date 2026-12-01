#pragma once
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ce/Asset.h"
#include "ce/GameObject.h"

// ─────────────────────────────────────────────────────────────────────────────
// 동영상 (docs/VIDEO.md)
//   VideoAsset (.video)   원본 파일(mp4·mov·m4v·wmv·avi) + 재생·패키징 설정. 원본은 애셋 옆에 둔다 (사운드와 같은 방식)
//   VideoPlayer 컴포넌트   재생 → 같은 오브젝트의 MeshRenderer(화면 판) 또는 UIImage(전체 화면 컷신 등)에 그린다
//   Video::Transcode      패키징 때 H.264+AAC 로 다시 압축 (용량 축소). 로드 시간이 크게 늘지 않게 B 프레임 없음·짧은 GOP (첫 프레임 바로 디코딩)
// 디코딩·인코딩은 OS 내장 Media Foundation (Windows). 다른 플랫폼은 아직 재생하지 않는다 (경고 로그)
// ─────────────────────────────────────────────────────────────────────────────

namespace ce {

class TextureAsset;

enum class VideoCompression : int
{
    None = 0,     // 원본 그대로 복사
    Balanced = 1, // 화질 우선 (약 0.08 bit/픽셀)
    Small = 2,    // 용량 우선 (약 0.045 bit/픽셀, 기본 최대 높이 720)
};

class VideoAsset : public Asset
{
    CE_CLASS(VideoAsset, Asset)
public:
    AssetType Type() const override { return AssetType::Video; }

    std::string source;      // 애셋과 같은 폴더의 원본 파일 이름
    bool        loop = false;
    float       volume = 1.0f;
    // 패키징
    VideoCompression compression = VideoCompression::Balanced;
    int         maxHeight = 0;     // 0 = 압축 설정 기본 (Balanced 원본, Small 720)
    int         audioKbps = 128;   // AAC 비트레이트 (96·128·160·192)
    // 정보 (가져올 때 채운다, 읽기 전용)
    int         width = 0, height = 0;
    float       duration = 0.0f;
    float       frameRate = 0.0f;
    bool        hasAudio = false;

    std::string SourcePath() const; // 원본 전체 경로 (source 가 파일 이름이 아니면 빈 문자열)
};

namespace Video {

struct Info
{
    int    width = 0, height = 0;
    double duration = 0.0;
    double frameRate = 0.0;
    bool   hasVideo = false, hasAudio = false;
    int    audioChannels = 0, audioRate = 0;
    std::string videoCodec, audioCodec;
};

bool IsSupported();                    // 이 플랫폼에서 재생·인코딩 가능
bool Probe(const std::string& path, Info& out, std::string* error = nullptr);
bool IsVideoFile(const std::string& path); // 확장자로 판단 (.mp4 .m4v .mov .wmv .avi)

// 열기 + 첫 프레임 디코딩까지 걸린 시간(ms). 실패 -1 (패키징 전후 로드 시간 비교)
double MeasureFirstFrameMs(const std::string& path);

struct TranscodeOptions
{
    VideoCompression compression = VideoCompression::Balanced;
    int    maxHeight = 0;        // 0 = 압축 설정 기본
    int    audioKbps = 128;
    double keyframeSeconds = 2.0; // GOP 길이 (반복·탐색 지점)
};
struct TranscodeResult
{
    int64_t     bytesBefore = 0, bytesAfter = 0;
    int         width = 0, height = 0;
    int         videoKbps = 0;
    double      seconds = 0.0;   // 걸린 시간
    std::string error;
};
// src → dst (mp4, H.264 High + AAC). 메인 스레드가 아니어도 된다
bool Transcode(const std::string& src, const std::string& dst, const TranscodeOptions& opt, TranscodeResult& result);

// 디코더: 영상·소리를 각자의 스레드에서 앞질러 디코딩한다. 메인 스레드는 FetchFrame 으로 시각에 맞는 프레임을 가져간다
class Decoder
{
public:
    Decoder();
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    bool Open(const std::string& path, bool loop, bool withAudio, float volume, const void* audioOwner, std::string* error = nullptr);
    void Close();
    bool IsOpen() const;
    const Info& GetInfo() const;
    // time(초, 반복 시 계속 증가) 까지 나온 가장 새 프레임이 있으면 rgba(width*height*4)에 넣고 true
    bool FetchFrame(double time, std::vector<uint8_t>& rgba, int& width, int& height);
    bool Finished(double time) const; // 반복 아님 + 끝까지 보여 줌
    void SetPaused(bool paused);      // 소리 일시정지 (영상은 시각을 멈추면 멈춘다)
    void SetVolume(float volume);
    double FirstFrameMs() const;      // 열기 ~ 첫 프레임 디코딩 완료 (ms, 아직이면 -1)

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace Video

enum class VideoTarget : int
{
    Auto = 0,      // UIImage 가 있으면 그것, 아니면 MeshRenderer
    Mesh = 1,      // 같은 오브젝트 MeshRenderer 의 베이스 컬러 (조명 없이)
    UIImage = 2,   // 같은 오브젝트 UIImage 의 텍스처
};

// 동영상 재생 (Unity VideoPlayer 대응)
class VideoPlayer : public Component
{
    CE_CLASS(VideoPlayer, Component)
public:
    AssetRef    video;
    bool        playOnStart = true;
    bool        loop = false;      // 애셋 loop 과 OR
    float       volume = 1.0f;     // 애셋 volume 과 곱
    float       playbackSpeed = 1.0f;
    VideoTarget target = VideoTarget::Auto;
    bool        previewInEditor = false; // 에디터(플레이 아님)에서도 재생

    void Play();
    void Stop();
    void Pause(bool paused);
    bool IsPlaying() const { return m_playing; }
    double Time() const { return m_time; }
    double FirstFrameMs() const { return m_decoder ? m_decoder->FirstFrameMs() : -1.0; } // 열기 ~ 첫 프레임 디코딩 (ms)
    // 렌더러가 쓰는 현재 프레임 (없으면 nullptr)
    const std::shared_ptr<TextureAsset>& Frame() const { return m_frame; }
    bool HasFrame() const;
    bool DrawsOnMesh() const;
    bool DrawsOnUI() const;

    void BeginPlay() override;
    void Tick(float dt) override;
    void EndPlay() override;
    void EditorTick(float dt) override;
    ~VideoPlayer() override;

private:
    void Advance(float dt);
    std::unique_ptr<Video::Decoder> m_decoder;
    std::shared_ptr<TextureAsset>   m_frame;
    std::string m_openedGuid;
    double      m_time = 0.0;
    std::chrono::steady_clock::time_point m_lastAdvance{};
    bool        m_clockStarted = false;
    bool        m_playing = false;
    bool        m_paused = false;
    bool        m_editorPreview = false;
};

} // namespace ce
