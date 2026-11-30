#pragma once
#include <SDL3/SDL.h>
#include <cstdint>

namespace ce {

class GpuContext;
struct Scene;

// 씬(격자 + 상자)을 색/깊이 타깃에 그린다. 에디터 Viewport(오프스크린)와
// 독립 실행 게임(스왑체인)이 같은 렌더러를 쓴다 (UE의 씬 렌더러 대응).
class SceneRenderer
{
public:
    static constexpr SDL_FColor kClearColor = { 0.08f, 0.09f, 0.12f, 1.0f };

    // colorFormat = 그릴 대상의 색 포맷(오프스크린 텍스처 또는 스왑체인)
    bool Init(GpuContext& gpu, SDL_GPUTextureFormat colorFormat, const Scene& scene);
    void Shutdown();

    SDL_GPUTextureFormat DepthFormat() const { return m_depthFormat; }
    // 이 렌더러와 맞는 깊이 텍스처 생성 (호출자가 해제)
    SDL_GPUTexture* CreateDepthTexture(uint32_t width, uint32_t height) const;

    // viewProj = 열 우선 4x4. color 를 clearColor 로, depth 를 1 로 지우고 씬을 그린다 (투명 배경은 알파 0)
    void Render(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* color, SDL_GPUTexture* depth, const float viewProj[16],
                SDL_FColor clearColor = kClearColor) const;

private:
    SDL_GPUGraphicsPipeline* CreatePipeline(SDL_GPUPrimitiveType prim, SDL_GPUTextureFormat colorFormat);

    GpuContext*              m_gpu = nullptr;
    SDL_GPUTextureFormat     m_depthFormat = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    SDL_GPUGraphicsPipeline* m_triPipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_linePipeline = nullptr;
    SDL_GPUBuffer*           m_vertexBuffer = nullptr;
    uint32_t                 m_triVertexCount = 0;
    uint32_t                 m_lineVertexCount = 0;
};

} // namespace ce
