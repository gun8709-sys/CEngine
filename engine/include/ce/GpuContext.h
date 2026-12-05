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

    // 나눠서 쓰기 (창을 닫았다 다시 열 때 디바이스를 다시 만들지 않는다 — D3D12 디바이스 생성 약 250 ms):
    //   CreateRawDevice 는 어느 스레드에서나 불러도 되는 정적 함수 (미리 만들어 두기). AdoptDevice 는 만들어진 디바이스를 넘겨받는다.
    //   ClaimWindow 로 창을 물리고 ReleaseWindow 로 풀면 디바이스는 살아 있다. Shutdown 은 디바이스까지 파괴한다.
    static SDL_GPUDevice* CreateRawDevice(bool debug);
    bool AdoptDevice(SDL_GPUDevice* device) { if (m_device || !device) return false; m_device = device; return true; }
    bool CreateDevice(bool debug);
    bool ClaimWindow(SDL_Window* window);
    void ReleaseWindow();
    bool HasDevice() const { return m_device != nullptr; }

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
