#include "ce/GpuContext.h"
#include "ce/Log.h"
#include "ce/Pak.h"
#include <cstring>
#include <vector>

namespace ce {

SDL_GPUDevice* GpuContext::CreateRawDevice(bool debug)
{
    // 환경변수 CE_GPU_DEBUG=1 이면 Release 에서도 D3D12/Vulkan 디버그 레이어를 켠다 (탭 전환 크래시 같은 자원 수명 오류 재현용)
    if (const char* env = SDL_getenv("CE_GPU_DEBUG"); env && env[0] == '1') debug = true;
    const SDL_GPUShaderFormat formats = SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL;
    SDL_GPUDevice* dev = SDL_CreateGPUDevice(formats, debug, nullptr);
    if (!dev) CE_LOGE(Render, "SDL_CreateGPUDevice 실패: %s", SDL_GetError());
    return dev;
}

bool GpuContext::CreateDevice(bool debug)
{
    if (m_device) return true;
    m_device = CreateRawDevice(debug);
    return m_device != nullptr;
}

bool GpuContext::ClaimWindow(SDL_Window* window)
{
    if (!m_device || !window) return false;
    if (!SDL_ClaimWindowForGPUDevice(m_device, window)) {
        CE_LOGE(Render, "SDL_ClaimWindowForGPUDevice 실패: %s", SDL_GetError());
        return false;
    }
    SDL_SetGPUSwapchainParameters(m_device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_VSYNC);
    m_window = window;
    return true;
}

void GpuContext::ReleaseWindow()
{
    if (m_device && m_window) {
        SDL_WaitForGPUIdle(m_device);
        SDL_ReleaseWindowFromGPUDevice(m_device, m_window);
    }
    m_window = nullptr;
}

bool GpuContext::Init(SDL_Window* window, bool debug)
{
    if (!CreateDevice(debug)) return false;
    // window 가 없으면 스왑체인 없이 오프스크린 전용으로 쓴다 (PIP 창 등)
    if (window && !ClaimWindow(window)) {
        SDL_DestroyGPUDevice(m_device); // 클레임 안 된 창으로 Shutdown 이 Release 하지 않게 정리
        m_device = nullptr;
        m_window = nullptr;
        return false;
    }
    CE_LOGI(Render, "GPU 백엔드: %s", BackendName());
    return true;
}

void GpuContext::Shutdown()
{
    if (m_device) {
        SDL_WaitForGPUIdle(m_device);
        if (m_window) SDL_ReleaseWindowFromGPUDevice(m_device, m_window);
        SDL_DestroyGPUDevice(m_device);
    }
    m_device = nullptr;
    m_window = nullptr;
}

const char* GpuContext::BackendName() const
{
    return m_device ? SDL_GetGPUDeviceDriver(m_device) : "none";
}

SDL_GPUTextureFormat GpuContext::SwapchainFormat() const
{
    return SDL_GetGPUSwapchainTextureFormat(m_device, m_window);
}

SDL_GPUShader* GpuContext::LoadShader(const ShaderDesc& desc) const
{
    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(m_device);
    SDL_GPUShaderFormat format;
    const char* ext;
    const char* entry = "main";
    if (supported & SDL_GPU_SHADERFORMAT_DXIL)       { format = SDL_GPU_SHADERFORMAT_DXIL;  ext = "dxil"; }
    else if (supported & SDL_GPU_SHADERFORMAT_SPIRV) { format = SDL_GPU_SHADERFORMAT_SPIRV; ext = "spv"; }
    else if (supported & SDL_GPU_SHADERFORMAT_MSL)   { format = SDL_GPU_SHADERFORMAT_MSL;   ext = "msl"; entry = "main0"; }
    else { CE_LOGE(Render, "지원하는 셰이더 포맷 없음"); return nullptr; }

    char path[1024];
#if defined(__ANDROID__)
    // Android: APK assets/shaders (SDL 이 상대 경로를 애셋으로 연다)
    SDL_snprintf(path, sizeof(path), "shaders/%s.%s", desc.name, ext);
#else
    SDL_snprintf(path, sizeof(path), "%sshaders/%s.%s", SDL_GetBasePath(), desc.name, ext);
#endif

    std::vector<uint8_t> codeBytes; // 패키지에서는 묶음 파일 안 (docs/PACKAGE_PROTECTION.md)
    const bool loaded = Vfs::ReadFile(path, codeBytes);
    const size_t size = codeBytes.size();
    const void* code = codeBytes.data();
    if (!loaded) {
        CE_LOGE(Render, "셰이더 파일 읽기 실패 %s: %s", path, SDL_GetError());
        return nullptr;
    }

    SDL_GPUShaderCreateInfo info{};
    info.code = static_cast<const Uint8*>(code);
    info.code_size = size;
    info.entrypoint = entry;
    info.format = format;
    info.stage = desc.stage;
    info.num_samplers = desc.numSamplers;
    info.num_storage_textures = desc.numStorageTextures;
    info.num_storage_buffers = desc.numStorageBuffers;
    info.num_uniform_buffers = desc.numUniformBuffers;

    SDL_GPUShader* shader = SDL_CreateGPUShader(m_device, &info);
    if (!shader) CE_LOGE(Render, "SDL_CreateGPUShader 실패 %s: %s", path, SDL_GetError());
    return shader;
}

SDL_GPUBuffer* GpuContext::CreateBufferWithData(SDL_GPUBufferUsageFlags usage, const void* data, uint32_t size) const
{
    // SDL 3.4.22 부터 4바이트 미만 버퍼는 만들지 않는다 (libsdl-org/SDL#16819) — 빈 메시 등은 여기서 실패로 처리
    if (!data || size < 4) return nullptr;
    SDL_GPUBufferCreateInfo bi{};
    bi.usage = usage;
    bi.size = size;
    SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(m_device, &bi);
    if (!buffer) return nullptr;

    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = size;
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_device, &ti);
    void* mapped = transfer ? SDL_MapGPUTransferBuffer(m_device, transfer, false) : nullptr;
    if (!mapped) { // 메모리 부족 등 — 만든 자원을 돌려주고 실패
        CE_LOGE(Render, "업로드 버퍼 준비 실패 (%u 바이트): %s", size, SDL_GetError());
        if (transfer) SDL_ReleaseGPUTransferBuffer(m_device, transfer);
        SDL_ReleaseGPUBuffer(m_device, buffer);
        return nullptr;
    }
    std::memcpy(mapped, data, size);
    SDL_UnmapGPUTransferBuffer(m_device, transfer);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (!cmd) {
        SDL_ReleaseGPUTransferBuffer(m_device, transfer);
        SDL_ReleaseGPUBuffer(m_device, buffer);
        return nullptr;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{ transfer, 0 };
    SDL_GPUBufferRegion dst{ buffer, 0, size };
    SDL_UploadToGPUBuffer(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(m_device, transfer);
    return buffer;
}

SDL_GPUTexture* GpuContext::CreateTextureWithData(uint32_t width, uint32_t height, const void* rgba8, bool srgb) const
{
    if (!width || !height || !rgba8) return nullptr;
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = srgb ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = width;
    ti.height = height;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(m_device, &ti);
    if (!tex) return nullptr;
    const uint32_t bytes = width * height * 4;
    SDL_GPUTransferBufferCreateInfo tbi{ SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, bytes, 0 };
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(m_device, &tbi);
    void* mapped = tb ? SDL_MapGPUTransferBuffer(m_device, tb, false) : nullptr;
    SDL_GPUCommandBuffer* cmd = mapped ? SDL_AcquireGPUCommandBuffer(m_device) : nullptr;
    if (!cmd) {
        if (mapped) SDL_UnmapGPUTransferBuffer(m_device, tb);
        if (tb) SDL_ReleaseGPUTransferBuffer(m_device, tb);
        SDL_ReleaseGPUTexture(m_device, tex);
        return nullptr;
    }
    std::memcpy(mapped, rgba8, bytes);
    SDL_UnmapGPUTransferBuffer(m_device, tb);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    SDL_GPUTextureRegion dst{};
    dst.texture = tex;
    dst.w = width;
    dst.h = height;
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(m_device, tb);
    return tex;
}

} // namespace ce
