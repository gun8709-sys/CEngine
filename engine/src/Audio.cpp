#include "ce/Audio.h"
#include "ce/Asset.h"
#include "ce/Log.h"
#include "ce/Pak.h"

#include <SDL3/SDL.h>
#include <vector>

namespace ce::Audio {

namespace {

struct Voice
{
    VoiceId                     id = 0;
    SDL_AudioStream*            stream = nullptr;
    std::shared_ptr<SoundAsset> sound;
    bool                        loop = false;
    const void*                 owner = nullptr;
};

SDL_AudioDeviceID  g_device = 0;
SDL_AudioSpec      g_spec{};
std::vector<Voice> g_voices;
VoiceId            g_nextId = 1;
bool               g_initTried = false;

// WAV → float32 PCM (채널·샘플레이트는 원본 유지, 재생 시 스트림이 장치 형식으로 변환)
bool DecodeSound(SoundAsset& s)
{
    s.decoded = false;
    s.pcm.clear();
    if (s.source.empty() || s.path.empty()) return false;
    // source 는 애셋 옆 파일 이름만 허용 (경로 구분자·'..' 로 콘텐츠 폴더 밖 파일을 읽지 않게)
    if (s.source.find_first_of("/\\:") != std::string::npos || s.source == "." || s.source == "..") {
        CE_LOGW(Audio, "사운드 source 는 파일 이름만 허용: %s", s.source.c_str());
        return false;
    }
    const std::string dir = s.path.substr(0, s.path.find_last_of('/'));
    const std::string file = dir + "/" + s.source;
    SDL_AudioSpec spec{};
    Uint8* buf = nullptr;
    Uint32 len = 0;
    std::vector<uint8_t> bytes; // 묶음 파일이 올라가 있으면 거기서
    if (!Vfs::ReadFile(file, bytes) || !SDL_LoadWAV_IO(SDL_IOFromConstMem(bytes.data(), bytes.size()), true, &spec, &buf, &len)) {
        CE_LOGW(Audio, "사운드 디코딩 실패 %s: %s", file.c_str(), SDL_GetError());
        return false;
    }
    SDL_AudioSpec dst{ SDL_AUDIO_F32, spec.channels, spec.freq };
    Uint8* out = nullptr;
    int outLen = 0;
    const bool ok = SDL_ConvertAudioSamples(&spec, buf, static_cast<int>(len), &dst, &out, &outLen);
    SDL_free(buf);
    if (!ok) return false;
    s.pcm.assign(reinterpret_cast<float*>(out), reinterpret_cast<float*>(out) + outLen / sizeof(float));
    SDL_free(out);
    s.channels = spec.channels;
    s.sampleRate = spec.freq;
    s.decoded = true;
    return true;
}

void DestroyVoice(Voice& v)
{
    if (v.stream) SDL_DestroyAudioStream(v.stream); // 장치에서 자동으로 풀린다
    v.stream = nullptr;
}

} // namespace

bool Init()
{
    if (g_device) return true;
    AssetManager::SetSoundDecoder(DecodeSound);
    if (g_initTried) return false;
    g_initTried = true;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        CE_LOGW(Audio, "오디오 초기화 실패: %s", SDL_GetError());
        return false;
    }
    SDL_AudioSpec want{ SDL_AUDIO_F32, 2, 48000 };
    g_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want);
    if (!g_device) {
        CE_LOGW(Audio, "오디오 장치를 열지 못했습니다: %s (소리 없이 진행)", SDL_GetError());
        return false;
    }
    SDL_GetAudioDeviceFormat(g_device, &g_spec, nullptr);
    CE_LOGI(Audio, "오디오 장치: %s (%d Hz, %d ch)", SDL_GetAudioDeviceName(g_device), g_spec.freq, g_spec.channels);
    return true;
}

void Shutdown()
{
    StopAll();
    if (g_device) SDL_CloseAudioDevice(g_device);
    g_device = 0;
    g_initTried = false;
}

bool IsAvailable() { return g_device != 0; }

VoiceId Play(const std::shared_ptr<SoundAsset>& sound, float volume, bool loop, const void* owner)
{
    if (!g_device || !sound) return 0;
    if (!sound->decoded && !DecodeSound(*sound)) return 0;
    if (sound->pcm.empty()) return 0;
    SDL_AudioSpec src{ SDL_AUDIO_F32, sound->channels, sound->sampleRate };
    SDL_AudioStream* stream = SDL_CreateAudioStream(&src, &g_spec);
    if (!stream) return 0;
    SDL_SetAudioStreamGain(stream, volume * sound->volume);
    SDL_SetAudioStreamFrequencyRatio(stream, sound->pitch > 0.01f ? sound->pitch : 1.0f);
    SDL_PutAudioStreamData(stream, sound->pcm.data(), static_cast<int>(sound->pcm.size() * sizeof(float)));
    if (!loop && !sound->loop) SDL_FlushAudioStream(stream);
    if (!SDL_BindAudioStream(g_device, stream)) {
        SDL_DestroyAudioStream(stream);
        return 0;
    }
    Voice v;
    v.id = g_nextId++;
    v.stream = stream;
    v.sound = sound;
    v.loop = loop || sound->loop;
    v.owner = owner;
    g_voices.push_back(v);
    return v.id;
}

void Stop(VoiceId id)
{
    for (size_t i = 0; i < g_voices.size(); ++i)
        if (g_voices[i].id == id) {
            DestroyVoice(g_voices[i]);
            g_voices.erase(g_voices.begin() + static_cast<long>(i));
            return;
        }
}

void StopOwner(const void* owner)
{
    for (size_t i = 0; i < g_voices.size();) {
        if (g_voices[i].owner == owner) {
            DestroyVoice(g_voices[i]);
            g_voices.erase(g_voices.begin() + static_cast<long>(i));
        } else {
            ++i;
        }
    }
}

void StopAll()
{
    for (Voice& v : g_voices) DestroyVoice(v);
    g_voices.clear();
}

bool IsPlaying(VoiceId id)
{
    for (const Voice& v : g_voices)
        if (v.id == id) return true;
    return false;
}

void SetMasterVolume(float v)
{
    if (g_device) SDL_SetAudioDeviceGain(g_device, v);
}

void SetPaused(bool paused)
{
    if (!g_device) return;
    if (paused) SDL_PauseAudioDevice(g_device);
    else SDL_ResumeAudioDevice(g_device);
}

void Update()
{
    for (size_t i = 0; i < g_voices.size();) {
        Voice& v = g_voices[i];
        const int queued = SDL_GetAudioStreamQueued(v.stream);
        if (v.loop) {
            // 반 바퀴 분량 아래로 내려가면 한 바퀴 더 넣는다
            const int bytes = static_cast<int>(v.sound->pcm.size() * sizeof(float));
            if (queued < bytes / 2 + 1) SDL_PutAudioStreamData(v.stream, v.sound->pcm.data(), bytes);
            ++i;
        } else if (queued <= 0 && SDL_GetAudioStreamAvailable(v.stream) <= 0) {
            DestroyVoice(v);
            g_voices.erase(g_voices.begin() + static_cast<long>(i));
        } else {
            ++i;
        }
    }
}

int ActiveVoices() { return static_cast<int>(g_voices.size()); }

SDL_AudioStream* OpenStream(int channels, int sampleRate, float volume)
{
    if (!g_device || channels <= 0 || sampleRate <= 0) return nullptr;
    SDL_AudioSpec src{ SDL_AUDIO_F32, channels, sampleRate };
    SDL_AudioStream* s = SDL_CreateAudioStream(&src, &g_spec);
    if (!s) return nullptr;
    SDL_SetAudioStreamGain(s, volume);
    if (!SDL_BindAudioStream(g_device, s)) {
        SDL_DestroyAudioStream(s);
        return nullptr;
    }
    return s;
}

void CloseStream(SDL_AudioStream* stream)
{
    if (stream) SDL_DestroyAudioStream(stream); // 장치에서 자동으로 풀린다
}

void SetStreamPaused(SDL_AudioStream* stream, bool paused)
{
    if (!stream || !g_device) return;
    if (paused) SDL_UnbindAudioStream(stream);
    else if (!SDL_GetAudioStreamDevice(stream)) SDL_BindAudioStream(g_device, stream);
}

} // namespace ce::Audio
