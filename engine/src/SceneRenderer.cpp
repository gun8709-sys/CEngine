#include "ce/SceneRenderer.h"
#include "ce/GpuContext.h"
#include "ce/Log.h"
#include "ce/Scene.h"
#include <vector>

namespace ce {

namespace {
struct Vertex { float x, y, z; float r, g, b, a; };

void AddGrid(std::vector<Vertex>& v, int half)
{
    for (int i = -half; i <= half; ++i) {
        const float f = static_cast<float>(i), e = static_cast<float>(half);
        const float g = (i % 5 == 0) ? 0.34f : 0.22f;
        // X축(빨강)은 z=0, Z축(파랑)은 x=0 선
        const SDL_FColor cx = i == 0 ? SDL_FColor{ 0.85f, 0.25f, 0.25f, 1 } : SDL_FColor{ g, g, g, 1 };
        const SDL_FColor cz = i == 0 ? SDL_FColor{ 0.25f, 0.4f, 0.9f, 1 } : SDL_FColor{ g, g, g, 1 };
        v.push_back({ -e, 0, f, cx.r, cx.g, cx.b, 1 });
        v.push_back({  e, 0, f, cx.r, cx.g, cx.b, 1 });
        v.push_back({ f, 0, -e, cz.r, cz.g, cz.b, 1 });
        v.push_back({ f, 0,  e, cz.r, cz.g, cz.b, 1 });
    }
    // Y축(초록)
    v.push_back({ 0, 0, 0, 0.3f, 0.85f, 0.3f, 1 });
    v.push_back({ 0, 3, 0, 0.3f, 0.85f, 0.3f, 1 });
}

void AddBox(std::vector<Vertex>& v, const SceneBox& box)
{
    // 면마다 밝기를 달리해 조명 없이도 입체가 보이게
    struct Face { int axis; float sign; float shade; };
    const Face faces[6] = { { 0, 1, 0.8f }, { 0, -1, 0.55f }, { 1, 1, 1.0f }, { 1, -1, 0.4f }, { 2, 1, 0.7f }, { 2, -1, 0.6f } };
    for (const Face& f : faces) {
        const int a = (f.axis + 1) % 3, b = (f.axis + 2) % 3;
        float corners[4][3];
        const float uv[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
        for (int k = 0; k < 4; ++k) {
            corners[k][f.axis] = f.sign * box.half[f.axis];
            corners[k][a] = uv[k][0] * box.half[a];
            corners[k][b] = uv[k][1] * box.half[b];
        }
        const int idx[6] = { 0, 1, 2, 0, 2, 3 };
        for (int k : idx)
            v.push_back({ box.center[0] + corners[k][0], box.center[1] + corners[k][1], box.center[2] + corners[k][2],
                          box.color[0] * f.shade, box.color[1] * f.shade, box.color[2] * f.shade, 1 });
    }
}
} // namespace

SDL_GPUGraphicsPipeline* SceneRenderer::CreatePipeline(SDL_GPUPrimitiveType prim, SDL_GPUTextureFormat colorFormat)
{
    SDL_GPUShader* vs = m_gpu->LoadShader({ "triangle.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0, 0, 1 });
    SDL_GPUShader* fs = m_gpu->LoadShader({ "triangle.frag", SDL_GPU_SHADERSTAGE_FRAGMENT });
    if (!vs || !fs) {
        if (vs) SDL_ReleaseGPUShader(m_gpu->Device(), vs);
        if (fs) SDL_ReleaseGPUShader(m_gpu->Device(), fs);
        return nullptr;
    }

    SDL_GPUVertexBufferDescription vb{};
    vb.slot = 0;
    vb.pitch = sizeof(Vertex);
    vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_GPUVertexAttribute attrs[2]{};
    attrs[0] = { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 };
    attrs[1] = { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, sizeof(float) * 3 };
    SDL_GPUColorTargetDescription ct{};
    ct.format = colorFormat;

    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.vertex_input_state.vertex_buffer_descriptions = &vb;
    pi.vertex_input_state.num_vertex_buffers = 1;
    pi.vertex_input_state.vertex_attributes = attrs;
    pi.vertex_input_state.num_vertex_attributes = 2;
    pi.primitive_type = prim;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.depth_stencil_state.enable_depth_test = true;
    pi.depth_stencil_state.enable_depth_write = true;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pi.target_info.color_target_descriptions = &ct;
    pi.target_info.num_color_targets = 1;
    pi.target_info.has_depth_stencil_target = true;
    pi.target_info.depth_stencil_format = m_depthFormat;
    SDL_GPUGraphicsPipeline* p = SDL_CreateGPUGraphicsPipeline(m_gpu->Device(), &pi);
    SDL_ReleaseGPUShader(m_gpu->Device(), vs);
    SDL_ReleaseGPUShader(m_gpu->Device(), fs);
    if (!p) CE_LOG_ERROR("씬 파이프라인 생성 실패: %s", SDL_GetError());
    return p;
}

bool SceneRenderer::Init(GpuContext& gpu, SDL_GPUTextureFormat colorFormat, const Scene& scene)
{
    m_gpu = &gpu;
    // D32 를 못 쓰는 기기(일부 모바일)는 D16 으로
    m_depthFormat = SDL_GPUTextureSupportsFormat(gpu.Device(), SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                                 SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)
                        ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT
                        : SDL_GPU_TEXTUREFORMAT_D16_UNORM;

    m_triPipeline = CreatePipeline(SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, colorFormat);
    m_linePipeline = CreatePipeline(SDL_GPU_PRIMITIVETYPE_LINELIST, colorFormat);
    if (!m_triPipeline || !m_linePipeline) return false;

    // 버퍼 앞쪽은 삼각형(상자), 뒤쪽은 선(격자)
    std::vector<Vertex> verts;
    for (const SceneBox& b : scene.boxes) AddBox(verts, b);
    m_triVertexCount = static_cast<uint32_t>(verts.size());
    if (scene.gridHalfExtent > 0) AddGrid(verts, scene.gridHalfExtent);
    m_lineVertexCount = static_cast<uint32_t>(verts.size()) - m_triVertexCount;

    m_vertexBuffer = gpu.CreateBufferWithData(SDL_GPU_BUFFERUSAGE_VERTEX, verts.data(),
                                              static_cast<uint32_t>(verts.size() * sizeof(Vertex)));
    return m_vertexBuffer != nullptr;
}

void SceneRenderer::Shutdown()
{
    if (!m_gpu || !m_gpu->Device()) return;
    SDL_GPUDevice* d = m_gpu->Device();
    if (m_vertexBuffer) SDL_ReleaseGPUBuffer(d, m_vertexBuffer);
    if (m_triPipeline) SDL_ReleaseGPUGraphicsPipeline(d, m_triPipeline);
    if (m_linePipeline) SDL_ReleaseGPUGraphicsPipeline(d, m_linePipeline);
    m_vertexBuffer = nullptr;
    m_triPipeline = m_linePipeline = nullptr;
}

SDL_GPUTexture* SceneRenderer::CreateDepthTexture(uint32_t width, uint32_t height) const
{
    SDL_GPUTextureCreateInfo di{};
    di.type = SDL_GPU_TEXTURETYPE_2D;
    di.format = m_depthFormat;
    di.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    di.width = width ? width : 1;
    di.height = height ? height : 1;
    di.layer_count_or_depth = 1;
    di.num_levels = 1;
    di.props = SDL_CreateProperties();
    // D3D12: 최적 클리어 값을 알려 주지 않으면 매 프레임 성능 경고
    SDL_SetFloatProperty(di.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_DEPTH_FLOAT, 1.0f);
    SDL_GPUTexture* t = SDL_CreateGPUTexture(m_gpu->Device(), &di);
    SDL_DestroyProperties(di.props);
    if (!t) CE_LOG_ERROR("깊이 텍스처 생성 실패: %s", SDL_GetError());
    return t;
}

void SceneRenderer::Render(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* color, SDL_GPUTexture* depthTex, const float viewProj[16],
                           SDL_FColor clearColor) const
{
    if (!color || !depthTex || !m_vertexBuffer) return;
    SDL_GPUColorTargetInfo target{};
    target.texture = color;
    target.clear_color = clearColor;
    target.load_op = SDL_GPU_LOADOP_CLEAR;
    target.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = depthTex;
    depth.clear_depth = 1.0f;
    depth.load_op = SDL_GPU_LOADOP_CLEAR;
    depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_PushGPUVertexUniformData(cmd, 0, viewProj, sizeof(float) * 16);

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, &depth);
    SDL_GPUBufferBinding vbb{ m_vertexBuffer, 0 };
    SDL_BindGPUVertexBuffers(pass, 0, &vbb, 1);
    SDL_BindGPUGraphicsPipeline(pass, m_triPipeline);
    SDL_DrawGPUPrimitives(pass, m_triVertexCount, 1, 0, 0);
    if (m_lineVertexCount) {
        SDL_BindGPUGraphicsPipeline(pass, m_linePipeline);
        SDL_DrawGPUPrimitives(pass, m_lineVertexCount, 1, m_triVertexCount, 0);
    }
    SDL_EndGPURenderPass(pass);
}

} // namespace ce
