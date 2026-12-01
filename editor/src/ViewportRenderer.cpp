#include "ViewportRenderer.h"
#include "ce/GpuContext.h"
#include "ce/Log.h"
#include "ce/World.h"

namespace ce::editor {

namespace {
constexpr SDL_GPUTextureFormat kColorFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
} // namespace

bool ViewportRenderer::Init(GpuContext& gpu)
{
    m_gpu = &gpu;
    if (!m_scene.Init(gpu, kColorFormat)) return false;
    Resize(640, 360);
    return m_color != nullptr && m_depth != nullptr;
}

void ViewportRenderer::Shutdown()
{
    if (!m_gpu || !m_gpu->Device()) return;
    SDL_GPUDevice* d = m_gpu->Device();
    if (m_color) SDL_ReleaseGPUTexture(d, m_color);
    if (m_depth) SDL_ReleaseGPUTexture(d, m_depth);
    m_color = m_depth = nullptr;
    m_scene.Shutdown();
}

void ViewportRenderer::Resize(uint32_t width, uint32_t height)
{
    width = width ? width : 1;
    height = height ? height : 1;
    if (m_color && width == m_width && height == m_height) return;

    // 이전 텍스처는 SDL_GPU 가 사용 중인 커맨드 버퍼가 끝난 뒤 해제한다
    if (m_color) SDL_ReleaseGPUTexture(m_gpu->Device(), m_color);
    if (m_depth) SDL_ReleaseGPUTexture(m_gpu->Device(), m_depth);

    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = kColorFormat;
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = width;
    ti.height = height;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    // D3D12: 생성 시 최적 클리어 값을 알려 주지 않으면 매 프레임 성능 경고가 난다
    const SDL_FColor clear = { 0.36f, 0.48f, 0.64f, 1.0f }; // 기본 하늘색 (월드 배경색 기본값)
    ti.props = SDL_CreateProperties();
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_R_FLOAT, clear.r);
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_G_FLOAT, clear.g);
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_B_FLOAT, clear.b);
    SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_A_FLOAT, clear.a);
    m_color = SDL_CreateGPUTexture(m_gpu->Device(), &ti);
    SDL_DestroyProperties(ti.props);
    if (!m_color) CE_LOGE(Render, "Viewport 텍스처 생성 실패: %s", SDL_GetError());

    m_depth = m_scene.CreateDepthTexture(width, height);
    m_width = width;
    m_height = height;
}

void ViewportRenderer::Render(SDL_GPUCommandBuffer* cmd, const World& world, const Camera& camera, const RenderOptions& options)
{
    m_scene.Render(cmd, m_color, m_depth, m_width, m_height, world, camera, options);
}

} // namespace ce::editor
