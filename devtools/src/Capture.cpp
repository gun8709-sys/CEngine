#include "ce/dev/Capture.h"
#include "ce/Log.h"

namespace ce::dev {

namespace {
// 텍스처 형식 → 같은 바이트 순서의 SDL 표면 형식 (리틀 엔디언: R8G8B8A8 바이트 = ABGR8888)
SDL_PixelFormat SurfaceFormat(SDL_GPUTextureFormat f)
{
    switch (f) {
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB:
        return SDL_PIXELFORMAT_ABGR8888;
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM:
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB:
        return SDL_PIXELFORMAT_ARGB8888;
    default:
        return SDL_PIXELFORMAT_UNKNOWN;
    }
}
} // namespace

bool SaveTexturePng(SDL_GPUDevice* dev, SDL_GPUTexture* tex, uint32_t w, uint32_t h, SDL_GPUTextureFormat format, const std::string& pngPath)
{
    const SDL_PixelFormat pf = SurfaceFormat(format);
    if (!dev || !tex || !w || !h || pf == SDL_PIXELFORMAT_UNKNOWN) return false;
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    ti.size = w * h * 4;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(dev, &ti);
    if (!tb) return false;
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
    if (!cmd) { // 명령 버퍼를 못 얻으면 전송 버퍼를 돌려주고 실패
        SDL_ReleaseGPUTransferBuffer(dev, tb);
        return false;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (!copy) {
        SDL_CancelGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(dev, tb);
        return false;
    }
    SDL_GPUTextureRegion region{};
    region.texture = tex;
    region.w = w;
    region.h = h;
    region.d = 1;
    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = tb;
    dst.pixels_per_row = w;
    dst.rows_per_layer = h;
    SDL_DownloadFromGPUTexture(copy, &region, &dst);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    bool ok = false;
    if (fence) {
        SDL_WaitForGPUFences(dev, true, &fence, 1);
        SDL_ReleaseGPUFence(dev, fence);
        if (void* pixels = SDL_MapGPUTransferBuffer(dev, tb, false)) {
            if (SDL_Surface* s = SDL_CreateSurfaceFrom(static_cast<int>(w), static_cast<int>(h), pf, pixels, static_cast<int>(w * 4))) {
                const size_t slash = pngPath.find_last_of("/\\");
                if (slash != std::string::npos) SDL_CreateDirectory(pngPath.substr(0, slash).c_str());
                ok = SDL_SavePNG(s, pngPath.c_str());
                SDL_DestroySurface(s);
            }
            SDL_UnmapGPUTransferBuffer(dev, tb);
        }
    }
    SDL_ReleaseGPUTransferBuffer(dev, tb);
    if (!ok) CE_LOGW(MCP, "캡처 저장 실패: %s (%s)", pngPath.c_str(), SDL_GetError());
    return ok;
}

std::string Base64(const uint8_t* d, size_t n)
{
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    o.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = (static_cast<uint32_t>(d[i]) << 16) | (i + 1 < n ? static_cast<uint32_t>(d[i + 1]) << 8 : 0u) | (i + 2 < n ? d[i + 2] : 0u);
        o += t[(v >> 18) & 63];
        o += t[(v >> 12) & 63];
        o += i + 1 < n ? t[(v >> 6) & 63] : '=';
        o += i + 2 < n ? t[v & 63] : '=';
    }
    return o;
}

nlohmann::json McpImageContent(const std::string& path, const char* mimeType)
{
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) return nullptr;
    nlohmann::json j = { { "type", "image" }, { "data", Base64(static_cast<const uint8_t*>(data), size) }, { "mimeType", mimeType } };
    SDL_free(data);
    return j;
}

} // namespace ce::dev
