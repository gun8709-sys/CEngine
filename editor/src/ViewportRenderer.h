#pragma once
#include <SDL3/SDL.h>
#include <cstdint>

#include "ce/SceneRenderer.h"

namespace ce { class GpuContext; class World; struct Camera; }

namespace ce::editor {

// 에디터 Viewport 패널용 오프스크린 렌더 타깃.
// 엔진 SceneRenderer 로 월드를 텍스처에 그린 뒤 ImGui::Image 로 표시한다 (UE의 SceneViewport 대응).
class ViewportRenderer
{
public:
    bool Init(GpuContext& gpu);
    void Shutdown();

    // 패널 크기가 바뀌면 다음 프레임 전에 호출. 크기가 같으면 아무것도 안 함
    void Resize(uint32_t width, uint32_t height);

    // ImGui 렌더 패스보다 먼저 같은 커맨드 버퍼에 기록
    void Render(SDL_GPUCommandBuffer* cmd, const World& world, const Camera& camera, const RenderOptions& options);

    SDL_GPUTexture* Texture() const { return m_color; }
    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }
    float Aspect() const { return m_height ? static_cast<float>(m_width) / static_cast<float>(m_height) : 1.0f; }
    const RenderStats& Stats() const { return m_scene.Stats(); }

private:
    GpuContext*     m_gpu = nullptr;
    SceneRenderer   m_scene;
    SDL_GPUTexture* m_color = nullptr;
    SDL_GPUTexture* m_depth = nullptr;
    uint32_t        m_width = 0;
    uint32_t        m_height = 0;
};

} // namespace ce::editor
