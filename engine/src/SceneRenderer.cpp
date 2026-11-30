#include "ce/SceneRenderer.h"
#include "ce/Components.h"
#include "ce/GpuContext.h"
#include "ce/Log.h"
#include "ce/World.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace ce {

namespace {

struct MeshVertex { float x, y, z; float nx, ny, nz; };

void PushTri(std::vector<MeshVertex>& v, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& na, const Vec3& nb, const Vec3& nc)
{
    v.push_back({ a.x, a.y, a.z, na.x, na.y, na.z });
    v.push_back({ b.x, b.y, b.z, nb.x, nb.y, nb.z });
    v.push_back({ c.x, c.y, c.z, nc.x, nc.y, nc.z });
}

void BuildCube(std::vector<MeshVertex>& v)
{
    for (int axis = 0; axis < 3; ++axis)
        for (float sign : { 1.0f, -1.0f }) {
            const int a = (axis + 1) % 3, b = (axis + 2) % 3;
            Vec3 n{};
            n[axis] = sign;
            Vec3 c[4];
            const float uv[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
            for (int k = 0; k < 4; ++k) {
                c[k][axis] = sign * 0.5f;
                c[k][a] = uv[k][0] * 0.5f;
                c[k][b] = uv[k][1] * 0.5f;
            }
            PushTri(v, c[0], c[1], c[2], n, n, n);
            PushTri(v, c[0], c[2], c[3], n, n, n);
        }
}

void BuildSphere(std::vector<MeshVertex>& v)
{
    constexpr int kSeg = 32, kRings = 16;
    auto P = [](int ring, int seg) {
        const float th = kPi * ring / kRings, ph = 2.0f * kPi * seg / kSeg;
        return Vec3{ std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph) };
    };
    for (int r = 0; r < kRings; ++r)
        for (int s = 0; s < kSeg; ++s) {
            const Vec3 a = P(r, s), b = P(r + 1, s), c = P(r + 1, s + 1), d = P(r, s + 1);
            PushTri(v, a * 0.5f, b * 0.5f, c * 0.5f, a, b, c);
            PushTri(v, a * 0.5f, c * 0.5f, d * 0.5f, a, c, d);
        }
}

void BuildPlane(std::vector<MeshVertex>& v)
{
    const Vec3 n{ 0, 1, 0 };
    const Vec3 a{ -0.5f, 0, -0.5f }, b{ 0.5f, 0, -0.5f }, c{ 0.5f, 0, 0.5f }, d{ -0.5f, 0, 0.5f };
    PushTri(v, a, c, b, n, n, n);
    PushTri(v, a, d, c, n, n, n);
}

void BuildCylinder(std::vector<MeshVertex>& v)
{
    constexpr int kSeg = 32;
    const Vec3 up{ 0, 1, 0 }, down{ 0, -1, 0 };
    for (int s = 0; s < kSeg; ++s) {
        const float a0 = 2.0f * kPi * s / kSeg, a1 = 2.0f * kPi * (s + 1) / kSeg;
        const Vec3 n0{ std::cos(a0), 0, std::sin(a0) }, n1{ std::cos(a1), 0, std::sin(a1) };
        const Vec3 b0 = n0 * 0.5f + Vec3{ 0, -0.5f, 0 }, b1 = n1 * 0.5f + Vec3{ 0, -0.5f, 0 };
        const Vec3 t0 = n0 * 0.5f + Vec3{ 0, 0.5f, 0 }, t1 = n1 * 0.5f + Vec3{ 0, 0.5f, 0 };
        PushTri(v, b0, t0, t1, n0, n0, n1);
        PushTri(v, b0, t1, b1, n0, n1, n1);
        PushTri(v, Vec3{ 0, 0.5f, 0 }, t1, t0, up, up, up);
        PushTri(v, Vec3{ 0, -0.5f, 0 }, b0, b1, down, down, down);
    }
}

void BuildGrid(std::vector<LineVertex>& v, int half)
{
    constexpr float kY = 0.003f; // 바닥 평면(y=0)과 깊이 겹침(z-fighting) 방지
    for (int i = -half; i <= half; ++i) {
        const float f = static_cast<float>(i), e = static_cast<float>(half);
        const float g = (i % 10 == 0) ? 0.42f : (i % 5 == 0 ? 0.32f : 0.24f);
        const float a = (i % 5 == 0) ? 0.9f : 0.55f;
        // X축(빨강)은 z=0, Z축(파랑)은 x=0 선
        const Color cx = i == 0 ? Color{ 0.85f, 0.25f, 0.25f, 1 } : Color{ g, g, g, a };
        const Color cz = i == 0 ? Color{ 0.25f, 0.4f, 0.9f, 1 } : Color{ g, g, g, a };
        v.push_back({ -e, kY, f, cx.r, cx.g, cx.b, cx.a });
        v.push_back({ e, kY, f, cx.r, cx.g, cx.b, cx.a });
        v.push_back({ f, kY, -e, cz.r, cz.g, cz.b, cz.a });
        v.push_back({ f, kY, e, cz.r, cz.g, cz.b, cz.a });
    }
}

struct ObjectUniforms { float mvp[16]; float model[16]; float normal[16]; };
struct MaterialUniforms { float color[4]; float lightDir[4]; float lightColor[4]; float ambient[4]; float eye[4]; };

Mat4 NormalMatrix(const Mat4& model)
{
    // (M^-1)^T — 이동은 법선에 쓰지 않으므로 그대로 둬도 w=0 으로 무시된다
    const Mat4 inv = model.Inverse();
    Mat4 t;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) t.m[c * 4 + r] = inv.m[r * 4 + c];
    return t;
}

} // namespace

SDL_GPUGraphicsPipeline* SceneRenderer::CreateMeshPipeline(SDL_GPUTextureFormat colorFormat)
{
    SDL_GPUShader* vs = m_gpu->LoadShader({ "mesh.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0, 0, 1 });
    SDL_GPUShader* fs = m_gpu->LoadShader({ "mesh.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0, 0, 1 });
    if (!vs || !fs) {
        if (vs) SDL_ReleaseGPUShader(m_gpu->Device(), vs);
        if (fs) SDL_ReleaseGPUShader(m_gpu->Device(), fs);
        return nullptr;
    }
    SDL_GPUVertexBufferDescription vb{};
    vb.pitch = sizeof(MeshVertex);
    vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_GPUVertexAttribute attrs[2]{};
    attrs[0] = { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 };
    attrs[1] = { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, sizeof(float) * 3 };
    SDL_GPUColorTargetDescription ct{};
    ct.format = colorFormat;

    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.vertex_input_state.vertex_buffer_descriptions = &vb;
    pi.vertex_input_state.num_vertex_buffers = 1;
    pi.vertex_input_state.vertex_attributes = attrs;
    pi.vertex_input_state.num_vertex_attributes = 2;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE; // 와인딩 무관 (셰이더가 양면 조명)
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
    if (!p) CE_LOG_ERROR("메시 파이프라인 생성 실패: %s", SDL_GetError());
    return p;
}

SDL_GPUGraphicsPipeline* SceneRenderer::CreateLinePipeline(SDL_GPUTextureFormat colorFormat, bool depthTest)
{
    SDL_GPUShader* vs = m_gpu->LoadShader({ "triangle.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0, 0, 1 });
    SDL_GPUShader* fs = m_gpu->LoadShader({ "triangle.frag", SDL_GPU_SHADERSTAGE_FRAGMENT });
    if (!vs || !fs) {
        if (vs) SDL_ReleaseGPUShader(m_gpu->Device(), vs);
        if (fs) SDL_ReleaseGPUShader(m_gpu->Device(), fs);
        return nullptr;
    }
    SDL_GPUVertexBufferDescription vb{};
    vb.pitch = sizeof(LineVertex);
    vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_GPUVertexAttribute attrs[2]{};
    attrs[0] = { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 };
    attrs[1] = { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, sizeof(float) * 3 };
    SDL_GPUColorTargetDescription ct{};
    ct.format = colorFormat;
    // 알파 블렌딩 (격자 보조선을 옅게)
    ct.blend_state.enable_blend = true;
    ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    ct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.vertex_input_state.vertex_buffer_descriptions = &vb;
    pi.vertex_input_state.num_vertex_buffers = 1;
    pi.vertex_input_state.vertex_attributes = attrs;
    pi.vertex_input_state.num_vertex_attributes = 2;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_LINELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.depth_stencil_state.enable_depth_test = depthTest;
    pi.depth_stencil_state.enable_depth_write = false;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pi.target_info.color_target_descriptions = &ct;
    pi.target_info.num_color_targets = 1;
    pi.target_info.has_depth_stencil_target = true;
    pi.target_info.depth_stencil_format = m_depthFormat;
    SDL_GPUGraphicsPipeline* p = SDL_CreateGPUGraphicsPipeline(m_gpu->Device(), &pi);
    SDL_ReleaseGPUShader(m_gpu->Device(), vs);
    SDL_ReleaseGPUShader(m_gpu->Device(), fs);
    if (!p) CE_LOG_ERROR("선 파이프라인 생성 실패: %s", SDL_GetError());
    return p;
}

bool SceneRenderer::Init(GpuContext& gpu, SDL_GPUTextureFormat colorFormat)
{
    m_gpu = &gpu;
    // D32 를 못 쓰는 기기(일부 모바일)는 D16 으로
    m_depthFormat = SDL_GPUTextureSupportsFormat(gpu.Device(), SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                                 SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)
                        ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT
                        : SDL_GPU_TEXTUREFORMAT_D16_UNORM;

    m_meshPipeline = CreateMeshPipeline(colorFormat);
    m_linePipeline = CreateLinePipeline(colorFormat, true);
    m_overlayLinePipeline = CreateLinePipeline(colorFormat, false);
    if (!m_meshPipeline || !m_linePipeline || !m_overlayLinePipeline) return false;

    // 기본 도형 메시 (MeshShape 순서)
    std::vector<MeshVertex> verts;
    void (*builders[4])(std::vector<MeshVertex>&) = { BuildCube, BuildSphere, BuildPlane, BuildCylinder };
    for (int i = 0; i < 4; ++i) {
        m_shapes[i].first = static_cast<uint32_t>(verts.size());
        builders[i](verts);
        m_shapes[i].count = static_cast<uint32_t>(verts.size()) - m_shapes[i].first;
    }
    m_meshBuffer = gpu.CreateBufferWithData(SDL_GPU_BUFFERUSAGE_VERTEX, verts.data(), static_cast<uint32_t>(verts.size() * sizeof(MeshVertex)));

    std::vector<LineVertex> grid;
    BuildGrid(grid, 50);
    m_gridVertexCount = static_cast<uint32_t>(grid.size());
    m_gridBuffer = gpu.CreateBufferWithData(SDL_GPU_BUFFERUSAGE_VERTEX, grid.data(), static_cast<uint32_t>(grid.size() * sizeof(LineVertex)));
    return m_meshBuffer && m_gridBuffer;
}

void SceneRenderer::Shutdown()
{
    if (!m_gpu || !m_gpu->Device()) return;
    SDL_GPUDevice* d = m_gpu->Device();
    if (m_meshBuffer) SDL_ReleaseGPUBuffer(d, m_meshBuffer);
    if (m_gridBuffer) SDL_ReleaseGPUBuffer(d, m_gridBuffer);
    if (m_lineBuffer) SDL_ReleaseGPUBuffer(d, m_lineBuffer);
    if (m_lineTransfer) SDL_ReleaseGPUTransferBuffer(d, m_lineTransfer);
    if (m_meshPipeline) SDL_ReleaseGPUGraphicsPipeline(d, m_meshPipeline);
    if (m_linePipeline) SDL_ReleaseGPUGraphicsPipeline(d, m_linePipeline);
    if (m_overlayLinePipeline) SDL_ReleaseGPUGraphicsPipeline(d, m_overlayLinePipeline);
    m_meshBuffer = m_gridBuffer = m_lineBuffer = nullptr;
    m_lineTransfer = nullptr;
    m_meshPipeline = m_linePipeline = m_overlayLinePipeline = nullptr;
    m_lineCapacity = 0;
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

void SceneRenderer::UploadLines(SDL_GPUCommandBuffer* cmd, const DebugLines& lines)
{
    const uint32_t count = static_cast<uint32_t>(lines.depthTested.size() + lines.overlay.size());
    if (count == 0) return;
    SDL_GPUDevice* d = m_gpu->Device();
    if (count > m_lineCapacity) {
        // 이전 버퍼는 SDL_GPU 가 사용 중인 명령이 끝난 뒤 해제한다
        if (m_lineBuffer) SDL_ReleaseGPUBuffer(d, m_lineBuffer);
        if (m_lineTransfer) SDL_ReleaseGPUTransferBuffer(d, m_lineTransfer);
        m_lineCapacity = count + count / 2 + 256;
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = m_lineCapacity * sizeof(LineVertex);
        m_lineBuffer = SDL_CreateGPUBuffer(d, &bi);
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = bi.size;
        m_lineTransfer = SDL_CreateGPUTransferBuffer(d, &ti);
    }
    if (!m_lineBuffer || !m_lineTransfer) return;
    auto* dst = static_cast<LineVertex*>(SDL_MapGPUTransferBuffer(d, m_lineTransfer, true));
    if (!dst) return;
    std::memcpy(dst, lines.depthTested.data(), lines.depthTested.size() * sizeof(LineVertex));
    std::memcpy(dst + lines.depthTested.size(), lines.overlay.data(), lines.overlay.size() * sizeof(LineVertex));
    SDL_UnmapGPUTransferBuffer(d, m_lineTransfer);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{ m_lineTransfer, 0 };
    SDL_GPUBufferRegion region{ m_lineBuffer, 0, static_cast<Uint32>(count * sizeof(LineVertex)) };
    SDL_UploadToGPUBuffer(copy, &src, &region, true);
    SDL_EndGPUCopyPass(copy);
}

void SceneRenderer::Render(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* color, SDL_GPUTexture* depthTex, const World& world,
                           const Camera& camera, float aspect, const RenderOptions& options)
{
    if (!color || !depthTex || !m_meshBuffer) return;
    if (options.lines) UploadLines(cmd, *options.lines);

    const Mat4 viewProj = camera.ViewProjMatrix(aspect);

    // 조명: 첫 번째 활성 방향광
    MaterialUniforms mat{};
    Vec3 lightDir = Normalize(Vec3{ -0.4f, -1.0f, -0.3f });
    Color lightColor{ 0, 0, 0, 1 };
    bool foundLight = false;
    world.ForEach([&](GameObject& o) {
        if (!o.active || foundLight) return false;
        if (auto* l = o.GetComponent<DirectionalLight>(); l && l->enabled) {
            lightDir = l->Direction();
            lightColor = { l->color.r * l->intensity, l->color.g * l->intensity, l->color.b * l->intensity, 1 };
            foundLight = true;
        }
        return !foundLight;
    });
    mat.lightDir[0] = lightDir.x;
    mat.lightDir[1] = lightDir.y;
    mat.lightDir[2] = lightDir.z;
    mat.lightColor[0] = lightColor.r;
    mat.lightColor[1] = lightColor.g;
    mat.lightColor[2] = lightColor.b;
    mat.ambient[0] = world.ambientColor.r;
    mat.ambient[1] = world.ambientColor.g;
    mat.ambient[2] = world.ambientColor.b;
    mat.eye[0] = camera.pos[0];
    mat.eye[1] = camera.pos[1];
    mat.eye[2] = camera.pos[2];

    SDL_GPUColorTargetInfo target{};
    target.texture = color;
    target.clear_color = options.useWorldBackground
                             ? SDL_FColor{ world.backgroundColor.r, world.backgroundColor.g, world.backgroundColor.b, 1.0f }
                             : options.clearColor;
    target.load_op = SDL_GPU_LOADOP_CLEAR;
    target.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = depthTex;
    depth.clear_depth = 1.0f;
    depth.load_op = SDL_GPU_LOADOP_CLEAR;
    depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, &depth);

    // 1) 메시
    SDL_GPUBufferBinding meshVb{ m_meshBuffer, 0 };
    SDL_BindGPUVertexBuffers(pass, 0, &meshVb, 1);
    SDL_BindGPUGraphicsPipeline(pass, m_meshPipeline);
    world.ForEach([&](GameObject& o) {
        if (!o.active) return false;
        for (const auto& c : o.Components()) {
            if (!c->enabled || !c->IsA<MeshRenderer>()) continue;
            const auto* mr = static_cast<const MeshRenderer*>(c.get());
            const int shape = static_cast<int>(mr->shape);
            if (shape < 0 || shape >= 4) continue;
            const Mat4 model = o.WorldMatrix();
            ObjectUniforms ou;
            std::memcpy(ou.mvp, (viewProj * model).m, sizeof(ou.mvp));
            std::memcpy(ou.model, model.m, sizeof(ou.model));
            std::memcpy(ou.normal, NormalMatrix(model).m, sizeof(ou.normal));
            std::memcpy(mat.color, mr->color.Data(), sizeof(mat.color));
            SDL_PushGPUVertexUniformData(cmd, 0, &ou, sizeof(ou));
            SDL_PushGPUFragmentUniformData(cmd, 0, &mat, sizeof(mat));
            SDL_DrawGPUPrimitives(pass, m_shapes[shape].count, 1, m_shapes[shape].first, 0);
        }
        return true;
    });

    // 2) 격자·보조선 (같은 viewProj)
    SDL_PushGPUVertexUniformData(cmd, 0, viewProj.m, sizeof(viewProj.m));
    if (options.drawGrid && m_gridVertexCount) {
        SDL_GPUBufferBinding vb{ m_gridBuffer, 0 };
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        SDL_BindGPUGraphicsPipeline(pass, m_linePipeline);
        SDL_DrawGPUPrimitives(pass, m_gridVertexCount, 1, 0, 0);
    }
    if (options.lines && m_lineBuffer && !options.lines->Empty()) {
        const uint32_t nDepth = static_cast<uint32_t>(options.lines->depthTested.size());
        const uint32_t nOver = static_cast<uint32_t>(options.lines->overlay.size());
        SDL_GPUBufferBinding vb{ m_lineBuffer, 0 };
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        if (nDepth) {
            SDL_BindGPUGraphicsPipeline(pass, m_linePipeline);
            SDL_DrawGPUPrimitives(pass, nDepth, 1, 0, 0);
        }
        if (nOver) {
            SDL_BindGPUGraphicsPipeline(pass, m_overlayLinePipeline);
            SDL_DrawGPUPrimitives(pass, nOver, 1, nDepth, 0);
        }
    }
    SDL_EndGPURenderPass(pass);
}

} // namespace ce
