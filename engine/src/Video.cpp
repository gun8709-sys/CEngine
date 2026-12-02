#include "ce/Video.h"

#include "ce/Audio.h"
#include "ce/Components.h"
#include "ce/Log.h"
#include "ce/Pak.h"
#include "ce/UI.h"
#include "ce/World.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <filesystem>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <strmif.h> // ICodecAPI
#include <codecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#endif

namespace ce {

// ─── 리플렉션 ───────────────────────────────────────────────────────────────
CE_IMPLEMENT_CLASS(VideoAsset, "동영상")
{
    type.Property(&VideoAsset::source, "source", "원본 파일").Tooltip("동영상 애셋과 같은 폴더의 파일 이름 (mp4·mov·m4v·wmv·avi)");
    type.Property(&VideoAsset::loop, "loop", "반복");
    type.Property(&VideoAsset::volume, "volume", "볼륨").Range(0.0f, 4.0f).Speed(0.01f);
    type.EnumProperty(&VideoAsset::compression, "compression", "패키징 압축",
                      { { 0, "None", "원본 그대로" }, { 1, "Balanced", "균형 (화질 우선)" }, { 2, "Small", "작게 (용량 우선, 720p)" } })
        .Category("패키징")
        .Tooltip("패키징할 때 H.264+AAC 로 다시 압축한다. 에디터에서는 항상 원본으로 재생");
    type.Property(&VideoAsset::maxHeight, "maxHeight", "최대 높이(px)").Range(0, 4320).Category("패키징").Tooltip("0 = 압축 설정 기본 (균형: 원본, 작게: 720)");
    type.Property(&VideoAsset::audioKbps, "audioKbps", "소리 kbps").Range(96, 192).Category("패키징").Tooltip("AAC 96·128·160·192");
    type.Property(&VideoAsset::width, "width", "너비").Category("정보");
    type.Property(&VideoAsset::height, "height", "높이").Category("정보");
    type.Property(&VideoAsset::duration, "duration", "길이(초)").Category("정보");
    type.Property(&VideoAsset::frameRate, "frameRate", "fps").Category("정보");
    type.Property(&VideoAsset::hasAudio, "hasAudio", "소리 있음").Category("정보");
}

CE_IMPLEMENT_CLASS(VideoPlayer, "동영상 재생")
{
    type.Property(&VideoPlayer::video, "video", "동영상").Accepts(AssetType::Video);
    type.Property(&VideoPlayer::playOnStart, "playOnStart", "시작 시 재생");
    type.Property(&VideoPlayer::loop, "loop", "반복");
    type.Property(&VideoPlayer::volume, "volume", "볼륨").Range(0.0f, 4.0f).Speed(0.01f);
    type.Property(&VideoPlayer::playbackSpeed, "playbackSpeed", "재생 속도").Range(0.1f, 4.0f).Speed(0.01f).Tooltip("소리는 1배속으로 나온다");
    type.EnumProperty(&VideoPlayer::target, "target", "그릴 곳",
                      { { 0, "Auto", "자동 (UIImage → MeshRenderer)" }, { 1, "Mesh", "MeshRenderer (조명 없이)" }, { 2, "UIImage", "UIImage" } });
    type.Property(&VideoPlayer::previewInEditor, "previewInEditor", "에디터에서 미리보기");
}

std::string VideoAsset::SourcePath() const
{
    if (source.empty() || path.empty() || source.find_first_of("/\\:") != std::string::npos || source == "." || source == "..") return {};
    return path.substr(0, path.find_last_of('/')) + "/" + source;
}

namespace Video {

bool IsVideoFile(const std::string& path)
{
    const size_t dot = path.find_last_of('.');
    std::string ext = dot == std::string::npos ? std::string() : path.substr(dot);
    for (char& c : ext) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    return ext == ".mp4" || ext == ".m4v" || ext == ".mov" || ext == ".wmv" || ext == ".avi";
}

#ifdef _WIN32
namespace {

using Microsoft::WRL::ComPtr;

std::wstring W(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string Hr(HRESULT hr)
{
    char b[32];
    SDL_snprintf(b, sizeof(b), "0x%08lX", static_cast<unsigned long>(hr));
    return b;
}

// 스레드마다 COM(MTA) + Media Foundation 시작/끝
struct MfScope
{
    HRESULT co = E_FAIL;
    bool    mf = false;
    MfScope()
    {
        co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    }
    ~MfScope()
    {
        if (mf) MFShutdown();
        if (SUCCEEDED(co)) CoUninitialize();
    }
    MfScope(const MfScope&) = delete;
    MfScope& operator=(const MfScope&) = delete;
};

const char* CodecName(const GUID& g)
{
    if (g == MFVideoFormat_H264) return "H.264";
    if (g == MFVideoFormat_HEVC) return "H.265";
    if (g == MFVideoFormat_MP4V) return "MPEG-4";
    if (g == MFVideoFormat_WMV3) return "WMV9";
    if (g == MFVideoFormat_MJPG) return "MJPEG";
    if (g == MFVideoFormat_VP90) return "VP9";
    if (g == MFVideoFormat_AV1) return "AV1";
    if (g == MFAudioFormat_AAC) return "AAC";
    if (g == MFAudioFormat_MP3) return "MP3";
    if (g == MFAudioFormat_PCM) return "PCM";
    if (g == MFAudioFormat_Float) return "PCM float";
    if (g == MFAudioFormat_WMAudioV8) return "WMA";
    return "기타";
}

// 묶음 파일 안 동영상을 필요한 부분만 읽는 IStream (조각 저장이면 64KB 조각 단위로 검증·복호, 리더 여러 개가 스트림을 공유)
class PakIStream final : public IStream
{
public:
    PakIStream(std::shared_ptr<PakStream> s, std::string name, ULONGLONG pos = 0) : m_stream(std::move(s)), m_name(std::move(name)), m_pos(pos) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IStream) || riid == __uuidof(ISequentialStream)) {
            *ppv = static_cast<IStream*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Read(void* pv, ULONG cb, ULONG* pcbRead) override
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!pv) return STG_E_INVALIDPOINTER;
        size_t got = 0;
        std::string err;
        if (!m_stream->ReadAt(m_pos, pv, cb, got, &err)) {
            if (!m_reported.exchange(true)) CE_LOGE(Video, "동영상 묶음 파일 읽기 실패 %s (위치 %llu): %s", m_name.c_str(), m_pos, err.c_str());
            if (pcbRead) *pcbRead = 0;
            return STG_E_READFAULT; // 바뀐 데이터 (조각 검증 실패)
        }
        const ULONG n = static_cast<ULONG>(got);
        m_pos += n;
        if (pcbRead) *pcbRead = n;
        return n == cb ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Write(const void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* newPos) override
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        LONGLONG base = 0;
        if (origin == STREAM_SEEK_CUR) base = static_cast<LONGLONG>(m_pos);
        else if (origin == STREAM_SEEK_END) base = static_cast<LONGLONG>(m_stream->Size());
        else if (origin != STREAM_SEEK_SET) return STG_E_INVALIDFUNCTION;
        const LONGLONG p = base + move.QuadPart;
        if (p < 0) return STG_E_INVALIDFUNCTION;
        m_pos = static_cast<ULONGLONG>(p);
        if (newPos) newPos->QuadPart = m_pos;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Revert() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG* st, DWORD) override
    {
        if (!st) return E_POINTER;
        *st = {};
        st->type = STGTY_STREAM;
        st->cbSize.QuadPart = m_stream->Size();
        st->grfMode = STGM_READ;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IStream** out) override
    {
        if (!out) return E_POINTER;
        std::lock_guard<std::mutex> lock(m_mutex);
        *out = new PakIStream(m_stream, m_name, m_pos);
        return S_OK;
    }

private:
    ~PakIStream() = default;
    std::shared_ptr<PakStream> m_stream;
    std::string        m_name; // 로그용 (묶음 파일 안 경로)
    std::atomic<bool>  m_reported{ false }; // 실패 로그는 한 번만
    ULONGLONG          m_pos = 0;
    std::atomic<ULONG> m_ref{ 1 };
    std::mutex         m_mutex;
};

// 같은 동영상을 여는 리더들(정보 확인·영상·소리)이 스트림 하나를 함께 쓴다 (살아 있는 동안만)
std::shared_ptr<PakStream> PackedVideoStream(const std::string& path)
{
    static std::mutex m;
    static std::map<std::string, std::weak_ptr<PakStream>> cache;
    std::lock_guard<std::mutex> lock(m);
    if (auto hit = cache[path].lock()) return hit;
    auto s = Vfs::OpenStream(path);
    if (!s) {
        cache.erase(path);
        return nullptr;
    }
    cache[path] = s;
    for (auto it = cache.begin(); it != cache.end();) it = it->second.expired() ? cache.erase(it) : std::next(it);
    return s;
}

// processing: 0 = 없음, 1 = 영상 처리(색 변환·크기 조절)
HRESULT CreateReader(const std::string& path, ComPtr<IMFSourceReader>& reader)
{
    ComPtr<IMFAttributes> attrs;
    HRESULT hr = MFCreateAttributes(&attrs, 2);
    if (FAILED(hr)) return hr;
    attrs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE); // YUV → RGB32/NV12 변환, 크기 조절
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    if (Vfs::IsProtectedPath(path)) {
        // 묶음 파일 안의 동영상: 필요한 부분만 묶음 파일에서 읽어 메모리에서 복호 (디스크에 풀지 않고, 원본 파일로 우회하지 않는다)
        auto stream = PackedVideoStream(path);
        if (!stream) return E_FAIL;
        ComPtr<IStream> mem;
        mem.Attach(new PakIStream(std::move(stream), path));
        ComPtr<IMFByteStream> bs;
        hr = MFCreateMFByteStreamOnStream(mem.Get(), &bs);
        if (FAILED(hr)) return hr;
        ComPtr<IMFAttributes> bsAttrs;
        if (SUCCEEDED(bs.As(&bsAttrs))) // 형식 판별용 원래 이름 (확장자)
            bsAttrs->SetString(MF_BYTESTREAM_ORIGIN_NAME, W(path.substr(path.find_last_of('/') + 1)).c_str());
        return MFCreateSourceReaderFromByteStream(bs.Get(), attrs.Get(), &reader);
    }
    return MFCreateSourceReaderFromURL(W(path).c_str(), attrs.Get(), &reader);
}

// 영상 출력 형식 (RGB32 또는 NV12). w/h 가 0 이 아니면 그 크기로
HRESULT SetVideoOutput(IMFSourceReader* r, const GUID& subtype, UINT32 w = 0, UINT32 h = 0)
{
    ComPtr<IMFMediaType> t;
    HRESULT hr = MFCreateMediaType(&t);
    if (FAILED(hr)) return hr;
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, subtype);
    if (w && h) MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, w, h);
    return r->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, t.Get());
}

HRESULT SetAudioOutput(IMFSourceReader* r, const GUID& subtype, UINT32 bits)
{
    ComPtr<IMFMediaType> t;
    HRESULT hr = MFCreateMediaType(&t);
    if (FAILED(hr)) return hr;
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    t->SetGUID(MF_MT_SUBTYPE, subtype);
    if (bits) t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, bits);
    return r->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, t.Get());
}

bool ProbeReader(IMFSourceReader* r, Info& out)
{
    out = Info{};
    ComPtr<IMFMediaType> vt, at;
    if (SUCCEEDED(r->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &vt))) {
        out.hasVideo = true;
        UINT32 w = 0, h = 0, num = 0, den = 0;
        MFGetAttributeSize(vt.Get(), MF_MT_FRAME_SIZE, &w, &h);
        if (SUCCEEDED(MFGetAttributeRatio(vt.Get(), MF_MT_FRAME_RATE, &num, &den)) && den) out.frameRate = static_cast<double>(num) / den;
        out.width = static_cast<int>(w);
        out.height = static_cast<int>(h);
        GUID sub{};
        vt->GetGUID(MF_MT_SUBTYPE, &sub);
        out.videoCodec = CodecName(sub);
    }
    if (SUCCEEDED(r->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &at))) {
        out.hasAudio = true;
        out.audioChannels = static_cast<int>(MFGetAttributeUINT32(at.Get(), MF_MT_AUDIO_NUM_CHANNELS, 0));
        out.audioRate = static_cast<int>(MFGetAttributeUINT32(at.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0));
        GUID sub{};
        at->GetGUID(MF_MT_SUBTYPE, &sub);
        out.audioCodec = CodecName(sub);
    }
    PROPVARIANT var;
    PropVariantInit(&var);
    if (SUCCEEDED(r->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &var)) && var.vt == VT_UI8)
        out.duration = static_cast<double>(var.uhVal.QuadPart) / 1e7;
    PropVariantClear(&var);
    return out.hasVideo || out.hasAudio;
}

// RGB32(BGRX) 샘플 → RGBA
bool CopyRgb32(IMFSample* s, UINT32 w, UINT32 h, LONG defaultStride, std::vector<uint8_t>& out)
{
    ComPtr<IMFMediaBuffer> buf;
    if (FAILED(s->ConvertToContiguousBuffer(&buf))) return false;
    BYTE* scan0 = nullptr;
    LONG pitch = 0;
    ComPtr<IMF2DBuffer> b2;
    bool locked2d = false;
    BYTE* raw = nullptr;
    if (SUCCEEDED(buf.As(&b2)) && SUCCEEDED(b2->Lock2D(&scan0, &pitch))) {
        locked2d = true;
    } else {
        DWORD maxLen = 0, len = 0;
        if (FAILED(buf->Lock(&raw, &maxLen, &len))) return false;
        pitch = defaultStride ? defaultStride : static_cast<LONG>(w * 4);
        scan0 = pitch < 0 ? raw + static_cast<size_t>(-pitch) * (h - 1) : raw;
        if (len < static_cast<DWORD>(std::abs(pitch)) * h) {
            buf->Unlock();
            return false;
        }
    }
    out.resize(static_cast<size_t>(w) * h * 4);
    for (UINT32 y = 0; y < h; ++y) {
        const BYTE* src = scan0 + static_cast<ptrdiff_t>(pitch) * static_cast<ptrdiff_t>(y);
        uint8_t* dst = out.data() + static_cast<size_t>(y) * w * 4;
        for (UINT32 x = 0; x < w; ++x) {
            dst[0] = src[2];
            dst[1] = src[1];
            dst[2] = src[0];
            dst[3] = 255;
            src += 4;
            dst += 4;
        }
    }
    if (locked2d) b2->Unlock2D();
    else buf->Unlock();
    return true;
}

void SeekToStart(IMFSourceReader* r)
{
    PROPVARIANT var;
    PropVariantInit(&var);
    var.vt = VT_I8;
    var.hVal.QuadPart = 0;
    r->SetCurrentPosition(GUID_NULL, var);
    PropVariantClear(&var);
}

} // namespace

bool IsSupported() { return true; }

bool Probe(const std::string& path, Info& out, std::string* error)
{
    MfScope mf;
    ComPtr<IMFSourceReader> r;
    const HRESULT hr = CreateReader(path, r);
    if (FAILED(hr)) {
        if (error) *error = "동영상을 열 수 없습니다 (" + Hr(hr) + "): " + path;
        return false;
    }
    if (!ProbeReader(r.Get(), out)) {
        if (error) *error = "영상·소리 트랙이 없습니다: " + path;
        return false;
    }
    return true;
}

double MeasureFirstFrameMs(const std::string& path)
{
    MfScope mf;
    const auto t0 = std::chrono::steady_clock::now();
    ComPtr<IMFSourceReader> r;
    if (FAILED(CreateReader(path, r))) return -1.0;
    r->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    r->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
    if (FAILED(SetVideoOutput(r.Get(), MFVideoFormat_RGB32))) return -1.0;
    for (int i = 0; i < 64; ++i) {
        DWORD flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> s;
        if (FAILED(r->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &ts, &s))) return -1.0;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) return -1.0;
        if (s) return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    return -1.0;
}

// ─── 트랜스코드 (패키징) ────────────────────────────────────────────────────
bool Transcode(const std::string& src, const std::string& dst, const TranscodeOptions& opt, TranscodeResult& res)
{
    res = {};
    const auto t0 = std::chrono::steady_clock::now();
    namespace fs = std::filesystem;
    std::error_code ec;
    res.bytesBefore = static_cast<int64_t>(fs::file_size(fs::path(reinterpret_cast<const char8_t*>(src.c_str())), ec));
    MfScope mf;
    ComPtr<IMFSourceReader> reader;
    HRESULT hr = CreateReader(src, reader);
    if (FAILED(hr)) {
        res.error = "원본을 열 수 없습니다 (" + Hr(hr) + ")";
        return false;
    }
    Info info;
    if (!ProbeReader(reader.Get(), info) || !info.hasVideo) {
        res.error = "영상 트랙이 없습니다";
        return false;
    }
    // 크기: 최대 높이를 넘으면 비율을 지켜 줄인다 (H.264 는 짝수)
    int maxH = opt.maxHeight > 0 ? opt.maxHeight : (opt.compression == VideoCompression::Small ? 720 : 0);
    int outW = info.width, outH = info.height;
    if (maxH > 0 && outH > maxH) {
        outW = static_cast<int>(std::lround(static_cast<double>(info.width) * maxH / info.height));
        outH = maxH;
    }
    outW &= ~1;
    outH &= ~1;
    const double fps = info.frameRate > 1.0 ? info.frameRate : 30.0;
    const double bpp = opt.compression == VideoCompression::Small ? 0.045 : 0.08;
    const UINT32 bitrate = static_cast<UINT32>(std::clamp(bpp * outW * outH * fps, 300000.0, 20000000.0));
    // 소리: AAC 인코더는 16비트 PCM · 44.1/48kHz · 1~2채널만
    const bool audio = info.hasAudio && info.audioChannels >= 1 && info.audioChannels <= 2 &&
                       (info.audioRate == 44100 || info.audioRate == 48000);
    if (info.hasAudio && !audio)
        CE_LOGW(Package, "동영상 소리 형식(%d ch, %d Hz)은 AAC 로 바꿀 수 없어 소리를 뺍니다: %s", info.audioChannels, info.audioRate, src.c_str());

    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
    if (FAILED(hr = SetVideoOutput(reader.Get(), MFVideoFormat_NV12, static_cast<UINT32>(outW), static_cast<UINT32>(outH)))) {
        // 크기 조절을 못 하면 원본 크기로
        outW = info.width & ~1;
        outH = info.height & ~1;
        if (FAILED(hr = SetVideoOutput(reader.Get(), MFVideoFormat_NV12))) {
            res.error = "영상 디코딩 형식 설정 실패 (" + Hr(hr) + ")";
            return false;
        }
    }
    {
        ComPtr<IMFMediaType> cur;
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &cur)) &&
            SUCCEEDED(MFGetAttributeSize(cur.Get(), MF_MT_FRAME_SIZE, &w, &h))) {
            outW = static_cast<int>(w);
            outH = static_cast<int>(h);
        }
    }
    if (audio) {
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
        if (FAILED(SetAudioOutput(reader.Get(), MFAudioFormat_PCM, 16))) {
            res.error = "소리 디코딩 형식 설정 실패";
            return false;
        }
    }

    // 쓰기
    fs::remove(fs::path(reinterpret_cast<const char8_t*>(dst.c_str())), ec);
    ComPtr<IMFAttributes> wa;
    MFCreateAttributes(&wa, 3);
    wa->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    // MF_MPEG4SINK_MOOV_BEFORE_MDAT 은 쓰지 않는다: 이 싱크 조합에서 청크 위치가 어긋난 파일이 나왔다. 로컬 파일은 moov 가 끝에 있어도
    // 첫 프레임까지 시간이 원본보다 짧았다 (측정: Video::MeasureFirstFrameMs, 패키징 로그)
    // MF_SINK_WRITER_DISABLE_THROTTLING 은 켜지 않는다: 동기 읽기 루프에서 소프트웨어 인코더가 느리면 프레임이 메모리에 끝없이 쌓인다
    ComPtr<IMFSinkWriter> writer;
    // 읽기·쓰기 바이트 스트림을 직접 만든다
    ComPtr<IMFByteStream> outStream;
    if (FAILED(hr = MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, W(dst).c_str(), &outStream)) ||
        FAILED(hr = MFCreateSinkWriterFromURL(L".mp4", outStream.Get(), wa.Get(), &writer))) {
        res.error = "출력 파일을 만들 수 없습니다 (" + Hr(hr) + ")";
        return false;
    }
    UINT32 fpsNum = static_cast<UINT32>(std::lround(fps * 1000.0)), fpsDen = 1000;
    DWORD vs = 0, as = 0;
    {
        ComPtr<IMFMediaType> o, i;
        MFCreateMediaType(&o);
        o->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        o->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        o->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
        o->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        o->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        MFSetAttributeSize(o.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(outW), static_cast<UINT32>(outH));
        MFSetAttributeRatio(o.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
        MFSetAttributeRatio(o.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (FAILED(hr = writer->AddStream(o.Get(), &vs))) {
            res.error = "H.264 인코더를 쓸 수 없습니다 (" + Hr(hr) + ")";
            return false;
        }
        MFCreateMediaType(&i);
        i->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        i->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        i->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(i.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(outW), static_cast<UINT32>(outH));
        MFSetAttributeRatio(i.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
        MFSetAttributeRatio(i.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        // 로드·탐색이 빠르도록: B 프레임 없음(첫 프레임을 바로 디코딩), GOP = keyframeSeconds, 가변 비트레이트.
        // 인코더가 만들어질 때 적용되도록 SetInputMediaType 의 인코딩 매개변수로 넘긴다 (뒤에서 ICodecAPI 로도 한 번 더)
        const UINT32 gop = static_cast<UINT32>(std::max(1.0, std::round(fps * opt.keyframeSeconds)));
        ComPtr<IMFAttributes> enc;
        MFCreateAttributes(&enc, 5);
        enc->SetUINT32(CODECAPI_AVEncMPVGOPSize, gop);
        enc->SetUINT32(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
        enc->SetUINT32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_UnconstrainedVBR);
        enc->SetUINT32(CODECAPI_AVEncCommonMeanBitRate, bitrate);
        enc->SetUINT32(CODECAPI_AVEncCommonQualityVsSpeed, 100);
        if (FAILED(hr = writer->SetInputMediaType(vs, i.Get(), enc.Get())) && FAILED(hr = writer->SetInputMediaType(vs, i.Get(), nullptr))) {
            res.error = "H.264 입력 형식 설정 실패 (" + Hr(hr) + ")";
            return false;
        }
        ComPtr<ICodecAPI> codec;
        if (SUCCEEDED(writer->GetServiceForStream(vs, GUID_NULL, IID_PPV_ARGS(&codec)))) {
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_UI4;
            v.ulVal = gop;
            codec->SetValue(&CODECAPI_AVEncMPVGOPSize, &v);
            v.ulVal = 0;
            codec->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &v);
            v.ulVal = eAVEncCommonRateControlMode_UnconstrainedVBR;
            codec->SetValue(&CODECAPI_AVEncCommonRateControlMode, &v);
            v.ulVal = bitrate;
            codec->SetValue(&CODECAPI_AVEncCommonMeanBitRate, &v);
            v.ulVal = 100; // 속도보다 화질 (패키징은 한 번)
            codec->SetValue(&CODECAPI_AVEncCommonQualityVsSpeed, &v);
        }
    }
    if (audio) {
        const int kbps = opt.audioKbps <= 96 ? 96 : opt.audioKbps <= 128 ? 128 : opt.audioKbps <= 160 ? 160 : 192;
        ComPtr<IMFMediaType> o, i;
        MFCreateMediaType(&o);
        o->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        o->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        o->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        o->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, static_cast<UINT32>(info.audioRate));
        o->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, static_cast<UINT32>(info.audioChannels));
        o->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, static_cast<UINT32>(kbps * 125));
        o->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
        if (FAILED(hr = writer->AddStream(o.Get(), &as))) {
            res.error = "AAC 인코더를 쓸 수 없습니다 (" + Hr(hr) + ")";
            return false;
        }
        MFCreateMediaType(&i);
        i->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        i->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        i->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        i->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, static_cast<UINT32>(info.audioRate));
        i->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, static_cast<UINT32>(info.audioChannels));
        i->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, static_cast<UINT32>(info.audioChannels * 2));
        i->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, static_cast<UINT32>(info.audioRate * info.audioChannels * 2));
        if (FAILED(hr = writer->SetInputMediaType(as, i.Get(), nullptr))) {
            res.error = "AAC 입력 형식 설정 실패 (" + Hr(hr) + ")";
            return false;
        }
    }
    if (FAILED(hr = writer->BeginWriting())) {
        res.error = "쓰기 시작 실패 (" + Hr(hr) + ")";
        return false;
    }
    // 리더 스트림 번호 → 쓰기 스트림
    DWORD readerVideo = MAXDWORD, readerAudio = MAXDWORD;
    for (DWORD i = 0;; ++i) {
        ComPtr<IMFMediaType> t;
        if (FAILED(reader->GetNativeMediaType(i, 0, &t))) break;
        GUID major{};
        t->GetGUID(MF_MT_MAJOR_TYPE, &major);
        if (major == MFMediaType_Video && readerVideo == MAXDWORD) readerVideo = i;
        if (major == MFMediaType_Audio && readerAudio == MAXDWORD) readerAudio = i;
    }
    bool videoDone = false, audioDone = !audio;
    while (!videoDone || !audioDone) {
        DWORD idx = 0, flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> s;
        if (FAILED(hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &idx, &flags, &ts, &s))) {
            res.error = "디코딩 실패 (" + Hr(hr) + ")";
            return false;
        }
        const bool isVideo = idx == readerVideo;
        const DWORD ws = isVideo ? vs : as;
        if (!isVideo && idx != readerAudio) continue;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            (isVideo ? videoDone : audioDone) = true;
            continue;
        }
        if (flags & MF_SOURCE_READERF_STREAMTICK) writer->SendStreamTick(ws, ts);
        if (s && FAILED(hr = writer->WriteSample(ws, s.Get()))) {
            res.error = "인코딩 실패 (" + Hr(hr) + ")";
            return false;
        }
    }
    if (FAILED(hr = writer->Finalize())) {
        res.error = "마무리 실패 (" + Hr(hr) + ")";
        return false;
    }
    writer.Reset();
    outStream->Close(); // 파일 핸들을 닫아야 크기·이름 바꾸기가 된다
    outStream.Reset();
    res.bytesAfter = static_cast<int64_t>(fs::file_size(fs::path(reinterpret_cast<const char8_t*>(dst.c_str())), ec));
    res.width = outW;
    res.height = outH;
    res.videoKbps = static_cast<int>(bitrate / 1000);
    res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

// ─── 디코더 ─────────────────────────────────────────────────────────────────
struct Decoder::Impl
{
    struct Frame
    {
        double pts = 0;
        int    w = 0, h = 0; // 프레임마다 (도중에 해상도가 바뀌어도 큐에 남은 프레임은 자기 크기)
        std::vector<uint8_t> rgba;
    };
    static constexpr size_t kMaxFrames = 4;    // 앞질러 디코딩해 두는 프레임
    static constexpr double kAudioAhead = 0.5; // 앞질러 넣어 두는 소리 (초)

    std::string path;
    Info        info;
    bool        loop = false;
    std::thread videoThread, audioThread;
    std::atomic<bool> stop{ false };
    std::mutex  mutex;
    std::condition_variable cv;
    std::deque<Frame> frames;
    std::vector<std::vector<uint8_t>> pool;
    bool        videoEnded = false;
    double      lastShownPts = -1.0;
    SDL_AudioStream* audio = nullptr;
    int         audioChannels = 0, audioRate = 0;
    std::atomic<bool> audioPaused{ false };
    std::chrono::steady_clock::time_point openTime;
    std::atomic<double> firstFrameMs{ -1.0 };

    void VideoLoop()
    {
        MfScope mf;
        ComPtr<IMFSourceReader> r;
        if (FAILED(CreateReader(path, r))) return Fail("영상 리더 열기 실패");
        r->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        r->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
        if (FAILED(SetVideoOutput(r.Get(), MFVideoFormat_RGB32))) return Fail("RGB 변환 설정 실패");
        UINT32 w = 0, h = 0;
        LONG stride = 0;
        auto readType = [&] {
            ComPtr<IMFMediaType> t;
            if (SUCCEEDED(r->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &t))) {
                MFGetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, &w, &h);
                stride = static_cast<LONG>(static_cast<INT32>(MFGetAttributeUINT32(t.Get(), MF_MT_DEFAULT_STRIDE, w * 4)));
            }
        };
        readType();
        const double frameDur = info.frameRate > 1.0 ? 1.0 / info.frameRate : 1.0 / 30.0;
        double loopBase = 0.0, lastPts = 0.0;
        while (!stop) {
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait(lock, [&] { return stop || frames.size() < kMaxFrames; });
                if (stop) break;
            }
            DWORD flags = 0;
            LONGLONG ts = 0;
            ComPtr<IMFSample> s;
            if (FAILED(r->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &ts, &s))) return Fail("영상 디코딩 실패");
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) readType();
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (!loop) {
                    std::lock_guard<std::mutex> lock(mutex);
                    videoEnded = true;
                    return;
                }
                loopBase += lastPts + frameDur; // 다음 바퀴는 마지막 프레임 다음부터
                lastPts = 0.0;
                SeekToStart(r.Get());
                continue;
            }
            if (!s || !w || !h) continue;
            Frame f;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (!pool.empty()) {
                    f.rgba = std::move(pool.back());
                    pool.pop_back();
                }
            }
            if (!CopyRgb32(s.Get(), w, h, stride, f.rgba)) continue;
            lastPts = static_cast<double>(ts) / 1e7;
            f.pts = loopBase + lastPts;
            f.w = static_cast<int>(w);
            f.h = static_cast<int>(h);
            if (firstFrameMs < 0.0) firstFrameMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - openTime).count();
            std::lock_guard<std::mutex> lock(mutex);
            frames.push_back(std::move(f));
        }
    }

    void AudioLoop()
    {
        MfScope mf;
        ComPtr<IMFSourceReader> r;
        if (FAILED(CreateReader(path, r))) return;
        r->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        r->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
        if (FAILED(SetAudioOutput(r.Get(), MFAudioFormat_Float, 32))) return;
        const int bytesPerSec = audioRate * audioChannels * static_cast<int>(sizeof(float));
        while (!stop) {
            if (audioPaused || SDL_GetAudioStreamQueued(audio) > static_cast<int>(bytesPerSec * kAudioAhead)) {
                SDL_Delay(5);
                continue;
            }
            DWORD flags = 0;
            LONGLONG ts = 0;
            ComPtr<IMFSample> s;
            if (FAILED(r->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, &ts, &s))) return;
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (!loop) {
                    SDL_FlushAudioStream(audio);
                    return;
                }
                SeekToStart(r.Get());
                continue;
            }
            if (!s) continue;
            ComPtr<IMFMediaBuffer> buf;
            if (FAILED(s->ConvertToContiguousBuffer(&buf))) continue;
            BYTE* p = nullptr;
            DWORD maxLen = 0, len = 0;
            if (FAILED(buf->Lock(&p, &maxLen, &len))) continue;
            SDL_PutAudioStreamData(audio, p, static_cast<int>(len));
            buf->Unlock();
        }
    }

    void Fail(const char* what)
    {
        CE_LOGW(Video, "%s: %s", what, path.c_str());
        std::lock_guard<std::mutex> lock(mutex);
        videoEnded = true;
    }

};

Decoder::Decoder() : m(std::make_unique<Impl>()) {}
Decoder::~Decoder() { Close(); }

bool Decoder::Open(const std::string& path, bool loop, bool withAudio, float volume, const void* /*audioOwner*/, std::string* error)
{
    Close();
    m = std::make_unique<Impl>();
    m->openTime = std::chrono::steady_clock::now();
    m->path = path;
    m->loop = loop;
    {
        MfScope mf;
        ComPtr<IMFSourceReader> r;
        const HRESULT hr = CreateReader(path, r);
        if (FAILED(hr) || !ProbeReader(r.Get(), m->info) || !m->info.hasVideo) {
            if (error) *error = "동영상을 열 수 없습니다 (" + Hr(hr) + "): " + path;
            return false;
        }
        if (withAudio && m->info.hasAudio) {
            // 디코더가 내놓는 float 형식의 채널·샘플레이트로 스트림을 만든다
            r->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
            ComPtr<IMFMediaType> t;
            if (SUCCEEDED(SetAudioOutput(r.Get(), MFAudioFormat_Float, 32)) &&
                SUCCEEDED(r->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &t))) {
                m->audioChannels = static_cast<int>(MFGetAttributeUINT32(t.Get(), MF_MT_AUDIO_NUM_CHANNELS, 0));
                m->audioRate = static_cast<int>(MFGetAttributeUINT32(t.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0));
                m->audio = Audio::OpenStream(m->audioChannels, m->audioRate, volume);
            }
        }
    }
    m->videoThread = std::thread([impl = m.get()] { impl->VideoLoop(); });
    if (m->audio) m->audioThread = std::thread([impl = m.get()] { impl->AudioLoop(); });
    return true;
}

void Decoder::Close()
{
    if (!m) return;
    {
        // mutex 안에서 세운다: 영상 스레드가 조건을 확인한 직후·잠들기 직전에 신호를 놓치면 join 이 끝나지 않는다
        std::lock_guard<std::mutex> lock(m->mutex);
        m->stop = true;
    }
    m->cv.notify_all();
    if (m->videoThread.joinable()) m->videoThread.join();
    if (m->audioThread.joinable()) m->audioThread.join();
    Audio::CloseStream(m->audio);
    m->audio = nullptr;
}

bool Decoder::IsOpen() const { return m && m->videoThread.joinable() && !m->stop; }
const Info& Decoder::GetInfo() const { return m->info; }
double Decoder::FirstFrameMs() const { return m ? m->firstFrameMs.load() : -1.0; }

bool Decoder::FetchFrame(double time, std::vector<uint8_t>& rgba, int& width, int& height)
{
    std::lock_guard<std::mutex> lock(m->mutex);
    // time 이하인 마지막 프레임 (그 앞 프레임은 버린다 — 디코딩이 느리면 건너뛰기)
    int pick = -1;
    for (size_t i = 0; i < m->frames.size(); ++i)
        if (m->frames[i].pts <= time + 1e-4) pick = static_cast<int>(i);
    if (pick < 0) return false;
    for (int i = 0; i < pick; ++i) {
        m->pool.push_back(std::move(m->frames.front().rgba));
        m->frames.pop_front();
    }
    Impl::Frame& f = m->frames.front();
    width = f.w;
    height = f.h;
    std::swap(rgba, f.rgba);
    if (!f.rgba.empty()) m->pool.push_back(std::move(f.rgba));
    m->lastShownPts = f.pts;
    m->frames.pop_front();
    m->cv.notify_all();
    return true;
}

bool Decoder::Finished(double /*time*/) const
{
    std::lock_guard<std::mutex> lock(m->mutex);
    return m->videoEnded && m->frames.empty();
}

void Decoder::SetPaused(bool paused)
{
    if (!m) return;
    m->audioPaused = paused;
    Audio::SetStreamPaused(m->audio, paused);
}

void Decoder::SetVolume(float volume)
{
    if (m && m->audio) SDL_SetAudioStreamGain(m->audio, volume);
}

#else // ─── Windows 밖: 아직 지원하지 않음 ───────────────────────────────────

bool IsSupported() { return false; }
bool Probe(const std::string&, Info&, std::string* error)
{
    if (error) *error = "이 플랫폼은 동영상을 지원하지 않습니다";
    return false;
}
double MeasureFirstFrameMs(const std::string&) { return -1.0; }
bool Transcode(const std::string&, const std::string&, const TranscodeOptions&, TranscodeResult& r)
{
    r.error = "이 플랫폼은 동영상 인코딩을 지원하지 않습니다";
    return false;
}
struct Decoder::Impl {};
Decoder::Decoder() : m(std::make_unique<Impl>()) {}
Decoder::~Decoder() = default;
bool Decoder::Open(const std::string& path, bool, bool, float, const void*, std::string* error)
{
    if (error) *error = "이 플랫폼은 동영상 재생을 지원하지 않습니다: " + path;
    return false;
}
void Decoder::Close() {}
bool Decoder::IsOpen() const { return false; }
const Info& Decoder::GetInfo() const
{
    static Info i;
    return i;
}
bool Decoder::FetchFrame(double, std::vector<uint8_t>&, int&, int&) { return false; }
bool Decoder::Finished(double) const { return true; }
void Decoder::SetPaused(bool) {}
void Decoder::SetVolume(float) {}
double Decoder::FirstFrameMs() const { return -1.0; }
#endif

} // namespace Video

// ─── VideoPlayer 컴포넌트 ───────────────────────────────────────────────────
VideoPlayer::~VideoPlayer() { Stop(); }

bool VideoPlayer::HasFrame() const { return m_frame && m_frame->width > 0 && !m_frame->pixels.empty(); }

bool VideoPlayer::DrawsOnUI() const
{
    if (target == VideoTarget::UIImage) return true;
    return target == VideoTarget::Auto && Owner() && Owner()->GetComponent<UIImage>();
}
bool VideoPlayer::DrawsOnMesh() const
{
    if (target == VideoTarget::Mesh) return true;
    return target == VideoTarget::Auto && Owner() && !Owner()->GetComponent<UIImage>();
}

void VideoPlayer::Play()
{
    // 이전 재생을 먼저 닫는다 (아래에서 실패해도 "재생 중" 으로 남지 않게)
    if (m_decoder) m_decoder->Close();
    m_playing = false;
    auto asset = AssetManager::Get<VideoAsset>(video);
    if (!asset) {
        if (video.IsSet()) CE_LOGW(Video, "동영상 애셋을 찾지 못했습니다: %s", video.guid.c_str());
        return;
    }
    const std::string path = asset->SourcePath();
    if (!m_decoder) m_decoder = std::make_unique<Video::Decoder>();
    std::string err;
    if (path.empty() || !m_decoder->Open(path, loop || asset->loop, true, volume * asset->volume, this, &err)) {
        CE_LOGW(Video, "동영상 재생 실패 (%s): %s", asset->name.c_str(), err.empty() ? "원본 파일 이름이 비었습니다" : err.c_str());
        return;
    }
    if (!m_frame) {
        m_frame = std::make_shared<TextureAsset>();
        m_frame->name = "VideoFrame";
        m_frame->srgb = true;
        m_frame->generateMips = false;
        m_frame->dynamic = true;
    }
    m_openedGuid = video.guid;
    m_frame->width = m_frame->height = 0; // 새 첫 프레임이 올 때까지 그리지 않는다
    m_time = 0.0;
    m_clockStarted = false;
    m_playing = true;
    m_paused = false;
    CE_LOGI(Video, "재생: %s (%dx%d, %.1f초%s)", asset->name.c_str(), m_decoder->GetInfo().width, m_decoder->GetInfo().height,
            m_decoder->GetInfo().duration, m_decoder->GetInfo().hasAudio ? ", 소리" : "");
}

void VideoPlayer::Stop()
{
    if (m_decoder) m_decoder->Close();
    m_playing = false;
    m_paused = false;
    m_editorPreview = false;
}

void VideoPlayer::Pause(bool paused)
{
    m_paused = paused;
    m_clockStarted = false; // 다시 시작할 때 멈춰 있던 시간을 더하지 않게
    if (m_decoder) m_decoder->SetPaused(paused);
}

void VideoPlayer::Advance(float dt)
{
    if (!m_playing || m_paused || !m_decoder) return;
    // 재생 시각은 실제 경과 시간으로 (게임 dt 는 0.05초에서 잘려 끊김·저fps 때 소리보다 영원히 뒤처진다).
    // 일시정지·Tick 이 오지 않은 긴 공백(0.25초 넘게)은 시각을 멈춘 것으로 본다
    const auto now = std::chrono::steady_clock::now();
    double elapsed = static_cast<double>(dt);
    if (m_clockStarted) elapsed = std::min(std::chrono::duration<double>(now - m_lastAdvance).count(), 0.25);
    m_lastAdvance = now;
    m_clockStarted = true;
    m_time += elapsed * std::max(0.1f, playbackSpeed);
    int w = 0, h = 0;
    if (m_decoder->FetchFrame(m_time, m_frame->pixels, w, h)) {
        if (m_frame->width == 0) // 첫 프레임: 로드 시간 기록 (패키지 압축 전후 비교, docs/VIDEO.md)
            CE_LOGI(Video, "첫 프레임 %dx%d — 열기부터 %.1fms", w, h, m_decoder->FirstFrameMs());
        m_frame->width = static_cast<uint32_t>(w);
        m_frame->height = static_cast<uint32_t>(h);
        ++m_frame->revision;
    }
    if (m_decoder->Finished(m_time)) m_playing = false; // 마지막 프레임은 남겨 둔다
}

void VideoPlayer::BeginPlay()
{
    if (playOnStart) Play();
}

void VideoPlayer::Tick(float dt) { Advance(dt); }

void VideoPlayer::EndPlay() { Stop(); }

void VideoPlayer::EditorTick(float dt)
{
    if (!previewInEditor) {
        if (m_editorPreview) {
            Stop();
            m_frame.reset();
        }
        return;
    }
    if (!m_editorPreview || m_openedGuid != video.guid) {
        Stop();
        Play();
        m_editorPreview = true; // 실패해도 매 프레임 다시 열지 않게
    }
    Advance(dt);
}

} // namespace ce
