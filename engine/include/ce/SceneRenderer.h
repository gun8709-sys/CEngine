#pragma once
#include <SDL3/SDL.h>
#include <cstdint>

#include "ce/Camera.h"
#include "ce/DebugDraw.h"

namespace ce {

class GpuContext;
class World;

struct RenderOptions
{
    bool               useWorldBackground = true;      // false 면 clearColor 사용 (PIP 투명 배경 등)
    SDL_FColor         clearColor = { 0, 0, 0, 0 };
    bool               drawGrid = false;               // 에디터 바닥 격자
    const DebugLines*  lines = nullptr;                // 보조선 (기즈모 아이콘, 선택 외곽선)
};

// 월드의 MeshRenderer 들을 색/깊이 타깃에 그린다 (UE 씬 렌더러 대응).
// 에디터 Viewport(오프스크린), 독립 실행 게임(스왑체인), PIP(오프스크린→레이어드 창)가 같은 렌더러를 쓴다.
class SceneRenderer
{
public:
    // colorFormat = 그릴 대상의 색 포맷(오프스크린 텍스처 또는 스왑체인)
    bool Init(GpuContext& gpu, SDL_GPUTextureFormat colorFormat);
    void Shutdown();

    SDL_GPUTextureFormat DepthFormat() const { return m_depthFormat; }
    // 이 렌더러와 맞는 깊이 텍스처 생성 (호출자가 해제)
    SDL_GPUTexture* CreateDepthTexture(uint32_t width, uint32_t height) const;

    // color 를 배경색으로, depth 를 1 로 지우고 월드를 그린다. 보조선이 있으면 같은 커맨드 버퍼로 먼저 업로드
    void Render(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* color, SDL_GPUTexture* depth, const World& world,
                const Camera& camera, float aspect, const RenderOptions& options = {});

private:
    SDL_GPUGraphicsPipeline* CreateMeshPipeline(SDL_GPUTextureFormat colorFormat);
    SDL_GPUGraphicsPipeline* CreateLinePipeline(SDL_GPUTextureFormat colorFormat, bool depthTest);
    void UploadLines(SDL_GPUCommandBuffer* cmd, const DebugLines& lines);

    struct MeshRange { uint32_t first = 0, count = 0; };

    GpuContext*              m_gpu = nullptr;
    SDL_GPUTextureFormat     m_depthFormat = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    SDL_GPUGraphicsPipeline* m_meshPipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_linePipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_overlayLinePipeline = nullptr;
    SDL_GPUBuffer*           m_meshBuffer = nullptr;
    MeshRange                m_shapes[4];
    SDL_GPUBuffer*           m_gridBuffer = nullptr;
    uint32_t                 m_gridVertexCount = 0;
    SDL_GPUBuffer*           m_lineBuffer = nullptr;   // 프레임마다 다시 채우는 보조선
    SDL_GPUTransferBuffer*   m_lineTransfer = nullptr;
    uint32_t                 m_lineCapacity = 0;       // 정점 수
};

} // namespace ce
