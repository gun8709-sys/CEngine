#pragma once
#include <SDL3/SDL.h>
#include <cstdint>

namespace ce {

struct ShaderDesc
{
    const char*        name = nullptr;          // 확장자 제외. 예: "triangle.vert"
    SDL_GPUShaderStage stage = SDL_GPU_SHADERSTAGE_VERTEX;
    uint32_t           numSamplers = 0;
    uint32_t           numStorageTextures = 0;
    uint32_t           numStorageBuffers = 0;
    uint32_t           numUniformBuffers = 0;
};

// SDL_GPU 디바이스 + 스왑체인 소유. 백엔드(D3D12/Vulkan/Metal)는 SDL이 플랫폼에 맞게 고른다.
class GpuContext
{
public:
    // window = nullptr 이면 스왑체인 없이 오프스크린 렌더 전용
    bool Init(SDL_Window* window, bool debug);
    void Shutdown();

    SDL_GPUDevice* Device() const { return m_device; }
    SDL_Window*    Window() const { return m_window; }
    const char*    BackendName() const;
    SDL_GPUTextureFormat SwapchainFormat() const;

    // 백엔드가 받는 포맷(.dxil/.spv/.msl)을 골라 shaders/ 에서 읽어 생성
    SDL_GPUShader* LoadShader(const ShaderDesc& desc) const;

    // 정점/인덱스 등 정적 버퍼를 만들고 데이터 업로드
    SDL_GPUBuffer* CreateBufferWithData(SDL_GPUBufferUsageFlags usage, const void* data, uint32_t size) const;
    // RGBA8 픽셀로 2D 텍스처 생성 (밉맵 없음, 바로 업로드). srgb=false 면 값 그대로 (에디터 미리보기용)
    SDL_GPUTexture* CreateTextureWithData(uint32_t width, uint32_t height, const void* rgba8, bool srgb) const;

private:
    SDL_GPUDevice* m_device = nullptr;
    SDL_Window*    m_window = nullptr;
};

} // namespace ce
