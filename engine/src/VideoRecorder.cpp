#include "ce/VideoRecorder.h"
#include "ce/Log.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#endif

namespace ce {

namespace {
constexpr int    kSlots = 4;       // GPU 읽기 대기 슬롯 (몇 프레임 늦게 회수)
constexpr size_t kMaxQueued = 8;   // 인코더 대기열 한도 (넘치면 버림)

struct RawFrame
{
    std::vector<uint8_t> pixels; // 원본 텍스처 바이트 (RGBA 또는 BGRA)
    uint32_t             w = 0, h = 0;
    bool                 bgra = false;
    int64_t              time = 0; // 100ns
};

#ifdef _WIN32
std::wstring Widen(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

// 원본(크기가 다르면 최근접 샘플링) → NV12, BT.709 제한 범위
void ToNV12(const RawFrame& f, uint32_t W, uint32_t H, uint8_t* out)
{
    uint8_t* yPlane = out;
    uint8_t* uvPlane = out + static_cast<size_t>(W) * H;
    const int ri = f.bgra ? 2 : 0, bi = f.bgra ? 0 : 2;
    std::vector<uint32_t> xmap(W);
    for (uint32_t x = 0; x < W; ++x) xmap[x] = static_cast<uint32_t>(static_cast<uint64_t>(x) * f.w / W) * 4;
    for (uint32_t y = 0; y < H; y += 2) {
        const uint8_t* row0 = f.pixels.data() + static_cast<size_t>(static_cast<uint64_t>(y) * f.h / H) * f.w * 4;
        const uint8_t* row1 = f.pixels.data() + static_cast<size_t>(static_cast<uint64_t>(y + 1) * f.h / H) * f.w * 4;
        uint8_t* y0 = yPlane + static_cast<size_t>(y) * W;
        uint8_t* y1 = y0 + W;
        uint8_t* uv = uvPlane + static_cast<size_t>(y / 2) * W;
        for (uint32_t x = 0; x < W; x += 2) {
            int sr = 0, sg = 0, sb = 0;
            const uint8_t* px[4] = { row0 + xmap[x], row0 + xmap[x + 1], row1 + xmap[x], row1 + xmap[x + 1] };
            uint8_t* yo[4] = { y0 + x, y0 + x + 1, y1 + x, y1 + x + 1 };
            for (int i = 0; i < 4; ++i) {
                const int r = px[i][ri], g = px[i][1], b = px[i][bi];
                *yo[i] = static_cast<uint8_t>(16 + ((47 * r + 157 * g + 16 * b + 128) >> 8));
                sr += r;
                sg += g;
                sb += b;
            }
            sr = (sr + 2) >> 2;
            sg = (sg + 2) >> 2;
            sb = (sb + 2) >> 2;
            uv[x] = static_cast<uint8_t>(std::clamp(128 + ((-26 * sr - 87 * sg + 112 * sb + 128) >> 8), 0, 255));
            uv[x + 1] = static_cast<uint8_t>(std::clamp(128 + ((112 * sr - 102 * sg - 10 * sb + 128) >> 8), 0, 255));
        }
    }
}
#endif
} // namespace

struct VideoRecorder::Impl
{
    struct Slot
    {
        SDL_GPUTransferBuffer* buffer = nullptr;
        uint32_t               capacity = 0;
        SDL_GPUFence*          fence = nullptr;
        uint32_t               w = 0, h = 0;
        bool                   bgra = false;
        int64_t                time = 0;
        uint64_t               seq = 0;
    };

    SDL_GPUDevice* device = nullptr;
    Options        opts;
    bool           recording = false;
    bool           started = false; // 첫 프레임을 받았나
    Uint64         startNs = 0, nextDueNs = 0, frameNs = 0;
    uint32_t       encW = 0, encH = 0;
    Slot           slots[kSlots];
    uint64_t       seq = 0;

    // 인코더 스레드
    std::thread             thread;
    std::mutex              mutex;
    std::condition_variable cv;
    std::deque<RawFrame>    queue;
    bool                    finishing = false;
    std::atomic<uint64_t>   encoded{ 0 };
    std::atomic<uint64_t>   dropped{ 0 };
    std::atomic<bool>       failed{ false };
    std::atomic<bool>       writerReady{ false }; // 인코더 준비 끝 (그 전엔 대기열을 넉넉히 받아 시작 직후 프레임을 버리지 않는다)
    double                  lastSeconds = 0;

    void Collect(bool wait);
    void EncoderMain();
};

VideoRecorder::VideoRecorder() : m(std::make_unique<Impl>()) {}
VideoRecorder::~VideoRecorder() { Stop(); }

bool VideoRecorder::IsRecording() const { return m->recording; }
const std::string& VideoRecorder::Path() const { return m->opts.path; }
uint64_t VideoRecorder::FramesEncoded() const { return m->encoded; }
uint64_t VideoRecorder::FramesDropped() const { return m->dropped; }

double VideoRecorder::Seconds() const
{
    if (!m->recording) return m->lastSeconds;
    if (!m->started) return 0.0;
    return static_cast<double>(SDL_GetTicksNS() - m->startNs) * 1e-9;
}

std::string VideoRecorder::DefaultPath(const char* tag)
{
    const char* base = SDL_GetBasePath();
    std::string dir = std::string(base ? base : "") + "Saved/Recordings";
    SDL_Time now = 0;
    SDL_GetCurrentTime(&now);
    SDL_DateTime dt{};
    SDL_TimeToDateTime(now, &dt, true);
    char name[96];
    SDL_snprintf(name, sizeof(name), "/%s_%04d%02d%02d_%02d%02d%02d.mp4", tag ? tag : "Recording", dt.year, dt.month, dt.day, dt.hour,
                 dt.minute, dt.second);
    return dir + name;
}

bool VideoRecorder::Start(SDL_GPUDevice* device, const Options& options)
{
#ifndef _WIN32
    (void)device; (void)options;
    CE_LOGE(Video, "동영상 녹화는 아직 Windows 전용입니다");
    return false;
#else
    if (m->recording) Stop();
    if (!device) return false;
    m->device = device;
    m->opts = options;
    if (m->opts.path.empty()) m->opts.path = DefaultPath("Recording");
    for (char& c : m->opts.path)
        if (c == '\\') c = '/';
    m->opts.fps = std::clamp<uint32_t>(m->opts.fps ? m->opts.fps : 30, 1, 120);
    const size_t slash = m->opts.path.find_last_of('/');
    if (slash != std::string::npos) SDL_CreateDirectory(m->opts.path.substr(0, slash).c_str());
    m->frameNs = 1'000'000'000ull / m->opts.fps;
    m->started = false;
    m->encoded = 0;
    m->dropped = 0;
    m->failed = false;
    m->writerReady = false;
    m->finishing = false;
    m->queue.clear();
    m->recording = true;
    CE_LOGI(Video, "● 녹화 시작: %s (%u fps)", m->opts.path.c_str(), m->opts.fps);
    return true;
#endif
}

void VideoRecorder::Capture(SDL_GPUTexture* texture, uint32_t width, uint32_t height, SDL_GPUTextureFormat format)
{
    if (!m->recording || !texture || width < 2 || height < 2) return;
    const bool bgra = format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM || format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
    if (!bgra && format != SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM && format != SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB) {
        CE_LOGE(Video, "녹화할 수 없는 텍스처 포맷 (%d), 녹화를 멈춥니다", static_cast<int>(format));
        Stop();
        return;
    }
    if (m->failed) {
        CE_LOGE(Video, "인코더 오류로 녹화를 멈춥니다");
        Stop();
        return;
    }
    m->Collect(false);

    const Uint64 now = SDL_GetTicksNS();
    if (!m->started) {
        m->started = true;
        m->startNs = m->nextDueNs = now;
        m->encW = width & ~1u;
        m->encH = height & ~1u;
        m->thread = std::thread([this] { m->EncoderMain(); });
    }
    if (m->opts.maxSeconds > 0 && static_cast<double>(now - m->startNs) * 1e-9 >= m->opts.maxSeconds) {
        Stop();
        return;
    }
    if (now < m->nextDueNs) return;
    m->nextDueNs += m->frameNs;
    if (m->nextDueNs + m->frameNs < now) m->nextDueNs = now + m->frameNs; // 많이 밀렸으면 몰아 찍지 않는다

    Impl::Slot* slot = nullptr;
    for (Impl::Slot& s : m->slots)
        if (!s.fence) {
            slot = &s;
            break;
        }
    if (!slot) { // GPU 가 아직 이전 읽기를 못 끝냄
        ++m->dropped;
        return;
    }
    const uint32_t bytes = width * height * 4;
    if (slot->capacity < bytes) {
        if (slot->buffer) SDL_ReleaseGPUTransferBuffer(m->device, slot->buffer);
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        ti.size = bytes;
        slot->buffer = SDL_CreateGPUTransferBuffer(m->device, &ti);
        slot->capacity = slot->buffer ? bytes : 0;
        if (!slot->buffer) return;
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m->device);
    if (!cmd) return;
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion region{};
    region.texture = texture;
    region.w = width;
    region.h = height;
    region.d = 1;
    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = slot->buffer;
    dst.pixels_per_row = width;
    dst.rows_per_layer = height;
    SDL_DownloadFromGPUTexture(copy, &region, &dst);
    SDL_EndGPUCopyPass(copy);
    slot->fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    slot->w = width;
    slot->h = height;
    slot->bgra = bgra;
    slot->time = static_cast<int64_t>((now - m->startNs) / 100);
    slot->seq = ++m->seq;
}

void VideoRecorder::Impl::Collect(bool wait)
{
    for (;;) {
        Slot* oldest = nullptr;
        for (Slot& s : slots)
            if (s.fence && (!oldest || s.seq < oldest->seq)) oldest = &s;
        if (!oldest) return;
        if (wait) SDL_WaitForGPUFences(device, true, &oldest->fence, 1);
        else if (!SDL_QueryGPUFence(device, oldest->fence)) return; // 순서 유지: 가장 오래된 것부터
        SDL_ReleaseGPUFence(device, oldest->fence);
        oldest->fence = nullptr;

        // 인코더 준비(하드웨어 인코더 탐색, 수백 ms) 중에는 1초 분량까지 받아 둔다. 멈출 때(wait)는
        // 남은 슬롯 몇 장뿐이므로 버리지 않는다 — 짧은 녹화의 마지막 프레임이 빠지지 않게
        const size_t limit = writerReady ? kMaxQueued : std::max<size_t>(kMaxQueued, opts.fps);
        bool full;
        {
            std::lock_guard<std::mutex> lock(mutex);
            full = !wait && queue.size() >= limit;
        }
        if (full) {
            ++dropped;
            continue;
        }
        RawFrame f;
        f.w = oldest->w;
        f.h = oldest->h;
        f.bgra = oldest->bgra;
        f.time = oldest->time;
        if (const void* p = SDL_MapGPUTransferBuffer(device, oldest->buffer, false)) {
            f.pixels.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + static_cast<size_t>(f.w) * f.h * 4);
            SDL_UnmapGPUTransferBuffer(device, oldest->buffer);
            {
                std::lock_guard<std::mutex> lock(mutex);
                queue.push_back(std::move(f));
            }
            cv.notify_one();
        }
    }
}

void VideoRecorder::Stop()
{
    if (!m->recording) return;
    m->lastSeconds = Seconds();
    m->recording = false;
    if (m->started) m->Collect(true);
    for (Impl::Slot& s : m->slots) {
        if (s.fence) SDL_ReleaseGPUFence(m->device, s.fence);
        if (s.buffer) SDL_ReleaseGPUTransferBuffer(m->device, s.buffer);
        s = Impl::Slot{};
    }
    if (m->thread.joinable()) {
        {
            std::lock_guard<std::mutex> lock(m->mutex);
            m->finishing = true;
        }
        m->cv.notify_one();
        m->thread.join();
    }
    if (!m->started) CE_LOGW(Video, "녹화된 프레임이 없습니다 (파일을 만들지 않음)");
    else if (m->failed) CE_LOGE(Video, "■ 녹화 실패: %s", m->opts.path.c_str());
    else
        CE_LOGI(Video, "■ 녹화 저장: %s (%ux%u, %.1f초, %llu 프레임, 버림 %llu)", m->opts.path.c_str(), m->encW, m->encH, m->lastSeconds,
                    static_cast<unsigned long long>(m->encoded.load()), static_cast<unsigned long long>(m->dropped.load()));
}

void VideoRecorder::Impl::EncoderMain()
{
#ifdef _WIN32
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    IMFSinkWriter* writer = nullptr;
    DWORD stream = 0;
    const uint32_t W = encW, H = encH, fps = opts.fps;
    const uint32_t bitrate = opts.bitrate ? opts.bitrate
                                          : static_cast<uint32_t>(std::clamp<uint64_t>(static_cast<uint64_t>(W) * H * fps / 6, 2'000'000, 40'000'000));
    const std::wstring wpath = Widen(opts.path);

    auto create = [&](bool hardware) -> bool {
        IMFAttributes* attrs = nullptr;
        if (FAILED(MFCreateAttributes(&attrs, 2)) || !attrs) {
            CE_LOGW(Video, "녹화 인코더 속성 생성 실패");
            return false;
        }
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hardware ? TRUE : FALSE);
        attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        HRESULT hr = MFCreateSinkWriterFromURL(wpath.c_str(), nullptr, attrs, &writer);
        attrs->Release();
        IMFMediaType* outType = nullptr;
        IMFMediaType* inType = nullptr;
        if (SUCCEEDED(hr)) hr = MFCreateMediaType(&outType);
        if (SUCCEEDED(hr)) {
            outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
            outType->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
            outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            outType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
            MFSetAttributeSize(outType, MF_MT_FRAME_SIZE, W, H);
            MFSetAttributeRatio(outType, MF_MT_FRAME_RATE, fps, 1);
            MFSetAttributeRatio(outType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            hr = writer->AddStream(outType, &stream);
        }
        if (SUCCEEDED(hr)) hr = MFCreateMediaType(&inType);
        if (SUCCEEDED(hr)) {
            inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
            inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            inType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
            inType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
            MFSetAttributeSize(inType, MF_MT_FRAME_SIZE, W, H);
            MFSetAttributeRatio(inType, MF_MT_FRAME_RATE, fps, 1);
            MFSetAttributeRatio(inType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            hr = writer->SetInputMediaType(stream, inType, nullptr);
        }
        if (SUCCEEDED(hr)) hr = writer->BeginWriting();
        if (outType) outType->Release();
        if (inType) inType->Release();
        if (FAILED(hr)) {
            CE_LOGW(Video, "H.264 인코더 생성 실패 (%s, 0x%08lx)", hardware ? "하드웨어" : "소프트웨어", static_cast<unsigned long>(hr));
            if (writer) writer->Release();
            writer = nullptr;
            return false;
        }
        CE_LOGI(Video, "녹화 인코더: H.264 %ux%u %u fps %.1f Mbps (%s)", W, H, fps, bitrate / 1e6, hardware ? "하드웨어 우선" : "소프트웨어");
        return true;
    };
    if (!create(true) && !create(false)) failed = true;
    writerReady = true;

    const DWORD nvSize = W * H * 3 / 2;
    const int64_t duration = 10'000'000 / fps;
    int64_t lastTime = -1;
    for (;;) {
        RawFrame f;
        {
            std::unique_lock<std::mutex> lock(mutex);
            cv.wait(lock, [&] { return !queue.empty() || finishing; });
            if (queue.empty()) break;
            f = std::move(queue.front());
            queue.pop_front();
        }
        if (!writer) continue;
        IMFMediaBuffer* buf = nullptr;
        IMFSample* sample = nullptr;
        HRESULT hr = MFCreateMemoryBuffer(nvSize, &buf);
        BYTE* data = nullptr;
        if (SUCCEEDED(hr)) hr = buf->Lock(&data, nullptr, nullptr);
        if (SUCCEEDED(hr)) {
            ToNV12(f, W, H, data);
            buf->Unlock();
            buf->SetCurrentLength(nvSize);
            hr = MFCreateSample(&sample);
        }
        if (SUCCEEDED(hr)) {
            sample->AddBuffer(buf);
            const int64_t t = std::max(f.time, lastTime + 1);
            lastTime = t;
            sample->SetSampleTime(t);
            sample->SetSampleDuration(duration);
            hr = writer->WriteSample(stream, sample);
        }
        if (sample) sample->Release();
        if (buf) buf->Release();
        if (SUCCEEDED(hr)) ++encoded;
        else {
            CE_LOGE(Video, "프레임 인코딩 실패 (0x%08lx)", static_cast<unsigned long>(hr));
            failed = true;
        }
    }
    if (writer) {
        if (FAILED(writer->Finalize())) failed = true;
        writer->Release();
    }
    MFShutdown();
    if (SUCCEEDED(coHr)) CoUninitialize();
#endif
}

} // namespace ce
