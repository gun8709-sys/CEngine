#pragma once
#include <cstdint>
#include <memory>

struct SDL_AudioStream;

namespace ce {

class SoundAsset;

// 오디오 재생 (SDL3 오디오 스트림을 장치에 묶어 SDL 이 믹싱). 외부 라이브러리 없이 WAV 지원.
// 목소리(voice) 단위로 재생하고, owner 별로 한꺼번에 멈출 수 있다 (PIE 정지 시 그 월드 소리만 끄기).
namespace Audio {

using VoiceId = uint32_t;

bool Init();     // 장치 열기 + 사운드 애셋 디코더 등록. 여러 번 불러도 안전
void Shutdown();
bool IsAvailable();

VoiceId Play(const std::shared_ptr<SoundAsset>& sound, float volume = 1.0f, bool loop = false, const void* owner = nullptr);
void    Stop(VoiceId id);
void    StopOwner(const void* owner);
void    StopAll();
bool    IsPlaying(VoiceId id);
void    SetMasterVolume(float v);
void    SetPaused(bool paused); // 장치 전체 일시정지 (창을 숨겼을 때 등). 목소리는 그대로 남는다
void    Update(); // 매 프레임: 반복 재생 보충, 끝난 목소리 정리
int     ActiveVoices();

// 스트리밍 소리 (동영상 소리 등): 디코더 스레드가 SDL_PutAudioStreamData 로 float32 PCM 을 밀어 넣는다 (SDL 스트림은 스레드 안전).
// 장치가 없으면 nullptr. 닫기 전까지 장치에 묶여 재생된다
SDL_AudioStream* OpenStream(int channels, int sampleRate, float volume);
void             CloseStream(SDL_AudioStream* stream);
void             SetStreamPaused(SDL_AudioStream* stream, bool paused); // 남은 데이터는 유지

} // namespace Audio
} // namespace ce
