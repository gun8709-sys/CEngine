#include "ce/SceneRenderer.h"
#include "ce/Asset.h"
#include "ce/Components.h"
#include "ce/MediaComponents.h"
#include "ce/Sprite2D.h"
#include "ce/Tilemap2D.h"
#include "ce/Video.h"
#include "ce/GpuContext.h"
#include "ce/JobSystem.h"
#include "GpuUpload.h"
#include "ce/Log.h"
#include "ce/Profiler.h"
#include "ce/World.h"

#include <algorithm>
#include <atomic>
#include <string>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <vector>

namespace ce {

namespace {

struct MeshVertex { float x, y, z; float nx, ny, nz; float u, v; };

void PushV(std::vector<MeshVertex>& v, const Vec3& p, const Vec3& n, float u, float t) { v.push_back({ p.x, p.y, p.z, n.x, n.y, n.z, u, t }); }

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
            const int idx[6] = { 0, 1, 2, 0, 2, 3 };
            for (int k : idx) PushV(v, c[k], n, (uv[k][0] + 1) * 0.5f, 1.0f - (uv[k][1] + 1) * 0.5f);
        }
}

void BuildSphere(std::vector<MeshVertex>& v)
{
    constexpr int kSeg = 32, kRings = 16;
    auto P = [](int ring, int seg) {
        const float th = kPi * ring / kRings, ph = 2.0f * kPi * seg / kSeg;
        return Vec3{ std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph) };
    };
    auto U = [](int seg) { return static_cast<float>(seg) / kSeg; };
    auto T = [](int ring) { return static_cast<float>(ring) / kRings; };
    for (int r = 0; r < kRings; ++r)
        for (int s = 0; s < kSeg; ++s) {
            const Vec3 a = P(r, s), b = P(r + 1, s), c = P(r + 1, s + 1), d = P(r, s + 1);
            PushV(v, a * 0.5f, a, U(s), T(r));
            PushV(v, b * 0.5f, b, U(s), T(r + 1));
            PushV(v, c * 0.5f, c, U(s + 1), T(r + 1));
            PushV(v, a * 0.5f, a, U(s), T(r));
            PushV(v, c * 0.5f, c, U(s + 1), T(r + 1));
            PushV(v, d * 0.5f, d, U(s + 1), T(r));
        }
}

void BuildPlane(std::vector<MeshVertex>& v)
{
    const Vec3 n{ 0, 1, 0 };
    const Vec3 a{ -0.5f, 0, -0.5f }, b{ 0.5f, 0, -0.5f }, c{ 0.5f, 0, 0.5f }, d{ -0.5f, 0, 0.5f };
    PushV(v, a, n, 0, 0);
    PushV(v, c, n, 1, 1);
    PushV(v, b, n, 1, 0);
    PushV(v, a, n, 0, 0);
    PushV(v, d, n, 0, 1);
    PushV(v, c, n, 1, 1);
}

void BuildCylinder(std::vector<MeshVertex>& v)
{
    constexpr int kSeg = 32;
    const Vec3 up{ 0, 1, 0 }, down{ 0, -1, 0 };
    for (int s = 0; s < kSeg; ++s) {
        const float a0 = 2.0f * kPi * s / kSeg, a1 = 2.0f * kPi * (s + 1) / kSeg;
        const float u0 = static_cast<float>(s) / kSeg, u1 = static_cast<float>(s + 1) / kSeg;
        const Vec3 n0{ std::cos(a0), 0, std::sin(a0) }, n1{ std::cos(a1), 0, std::sin(a1) };
        const Vec3 b0 = n0 * 0.5f + Vec3{ 0, -0.5f, 0 }, b1 = n1 * 0.5f + Vec3{ 0, -0.5f, 0 };
        const Vec3 t0 = n0 * 0.5f + Vec3{ 0, 0.5f, 0 }, t1 = n1 * 0.5f + Vec3{ 0, 0.5f, 0 };
        PushV(v, b0, n0, u0, 1);
        PushV(v, t0, n0, u0, 0);
        PushV(v, t1, n1, u1, 0);
        PushV(v, b0, n0, u0, 1);
        PushV(v, t1, n1, u1, 0);
        PushV(v, b1, n1, u1, 1);
        PushV(v, Vec3{ 0, 0.5f, 0 }, up, 0.5f, 0.5f);
        PushV(v, t1, up, n1.x * 0.5f + 0.5f, n1.z * 0.5f + 0.5f);
        PushV(v, t0, up, n0.x * 0.5f + 0.5f, n0.z * 0.5f + 0.5f);
        PushV(v, Vec3{ 0, -0.5f, 0 }, down, 0.5f, 0.5f);
        PushV(v, b0, down, n0.x * 0.5f + 0.5f, n0.z * 0.5f + 0.5f);
        PushV(v, b1, down, n1.x * 0.5f + 0.5f, n1.z * 0.5f + 0.5f);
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

// ─── 상수·유니폼 배치 (HLSL cbuffer 와 같은 순서·크기) ──────────────────────

constexpr uint32_t kMaxBones = 128;      // 모델당 최대 뼈 수 (FbxImporter 가 이 범위로 자른다)
constexpr int      kMaxPointLights = 8;  // mesh.frag.hlsl 의 uPointPos 크기

struct ObjectUniforms { float mvp[16]; float model[16]; float normal[16]; uint32_t bones[4]; }; // bones = 뼈 버퍼 시작, 개수
struct MaterialUniforms { float baseColor[4]; float params[4]; float emissive[4]; };
struct FrameUniforms
{
    float eye[4], lightDir[4], lightColor[4], sky[4], ground[4], fog[4];
    float shadowVP[16];
    float shadowParams[4];
    float pointCount[4];
    float pointPos[kMaxPointLights][4];
    float pointColor[kMaxPointLights][4];
};
struct SkyUniforms { float invViewProj[16]; float eye[4], sunDir[4], sunColor[4], zenith[4], horizon[4], ground[4], mode[4]; };
struct ParticleVertex { float x, y, z; float u, v; float r, g, b, a; };

// 법선 행렬 (M3^-1)^T = cofactor(M3) / det. 열 c0,c1,c2 에 대해 cofactor 의 열은 c1×c2, c2×c0, c0×c1.
// 4x4 역행렬 없이 외적 셋으로 구하며, 비균일 스케일 부모 아래 회전한 자식처럼 전단이 있어도 정확하다
Mat4 NormalMatrixTRS(const Mat4& model)
{
    const Vec3 c0{ model.m[0], model.m[1], model.m[2] };
    const Vec3 c1{ model.m[4], model.m[5], model.m[6] };
    const Vec3 c2{ model.m[8], model.m[9], model.m[10] };
    const Vec3 n0 = Cross(c1, c2), n1 = Cross(c2, c0), n2 = Cross(c0, c1);
    const float det = Dot(c0, n0);
    // 법선은 셰이더가 정규화하므로 1/det 대신 부호만 곱한다 (det≈0 인 납작한 스케일에서도 0 벡터 → NaN 이 나지 않게)
    const float inv = det < 0.0f ? -1.0f : 1.0f;
    Mat4 n = Mat4::Identity();
    const Vec3 cols[3] = { n0 * inv, n1 * inv, n2 * inv };
    for (int c = 0; c < 3; ++c) {
        n.m[c * 4 + 0] = cols[c].x;
        n.m[c * 4 + 1] = cols[c].y;
        n.m[c * 4 + 2] = cols[c].z;
    }
    return n;
}

Mat4 NormalMatrix(const Mat4& model)
{
    const Mat4 inv = model.Inverse(); // (M^-1)^T
    Mat4 t;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) t.m[c * 4 + r] = inv.m[r * 4 + c];
    return t;
}

// 에디터에서 고르는 색은 sRGB → 셰이딩은 선형 공간
// 진단용 환경변수 스위치: 출시(Shipping) 빌드에서는 항상 꺼짐, 그 외에는 값이 정확히 "1" 일 때만 켜짐
bool DiagEnvOn(const char* name)
{
#ifndef CE_SHIPPING
    const char* v = SDL_getenv(name);
    return v && v[0] == '1' && v[1] == '\0';
#else
    (void)name;
    return false;
#endif
}
float ToLinear(float c) { return c <= 0.0f ? 0.0f : std::pow(c, 2.2f); }
void LinearColor(const Color& c, float scale, float out[4])
{
    out[0] = ToLinear(c.r) * scale;
    out[1] = ToLinear(c.g) * scale;
    out[2] = ToLinear(c.b) * scale;
    out[3] = c.a;
}
void Set4(float out[4], float x, float y, float z, float w)
{
    out[0] = x;
    out[1] = y;
    out[2] = z;
    out[3] = w;
}

SDL_GPUTexture* CreateTarget(SDL_GPUDevice* d, SDL_GPUTextureFormat fmt, SDL_GPUTextureUsageFlags usage, uint32_t w, uint32_t h,
                             bool depth, const SDL_FColor& clear)
{
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = fmt;
    ti.usage = usage;
    ti.width = w ? w : 1;
    ti.height = h ? h : 1;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    // D3D12: 최적 클리어 값을 알려 주지 않으면 매 프레임 성능 경고
    ti.props = SDL_CreateProperties();
    if (depth) {
        SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_DEPTH_FLOAT, 1.0f);
    } else {
        SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_R_FLOAT, clear.r);
        SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_G_FLOAT, clear.g);
        SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_B_FLOAT, clear.b);
        SDL_SetFloatProperty(ti.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_A_FLOAT, clear.a);
    }
    SDL_GPUTexture* t = SDL_CreateGPUTexture(d, &ti);
    SDL_DestroyProperties(ti.props);
    if (!t) CE_LOGE(Render, "렌더 타깃 생성 실패: %s", SDL_GetError());
    return t;
}

} // namespace

// ─── 파이프라인 ─────────────────────────────────────────────────────────────

SDL_GPUGraphicsPipeline* SceneRenderer::CreatePipeline(const char* vsName, const char* fsName, uint32_t vsUniforms, uint32_t fsSamplers,
                                                       uint32_t fsUniforms, const SDL_GPUVertexInputState& input, SDL_GPUPrimitiveType prim,
                                                       SDL_GPUTextureFormat colorFormat, bool hasColor, bool depthTest, bool depthWrite,
                                                       int blend, bool depthBias, bool hasDepthTarget, uint32_t vsStorageBuffers,
                                                       float pullDepthBias)
{
    SDL_GPUShader* vs = m_gpu->LoadShader({ vsName, SDL_GPU_SHADERSTAGE_VERTEX, 0, 0, vsStorageBuffers, vsUniforms });
    SDL_GPUShader* fs = m_gpu->LoadShader({ fsName, SDL_GPU_SHADERSTAGE_FRAGMENT, fsSamplers, 0, 0, fsUniforms });
    if (!vs || !fs) {
        if (vs) SDL_ReleaseGPUShader(m_gpu->Device(), vs);
        if (fs) SDL_ReleaseGPUShader(m_gpu->Device(), fs);
        return nullptr;
    }
    SDL_GPUColorTargetDescription ct{};
    ct.format = colorFormat;
    if (blend) {
        ct.blend_state.enable_blend = true;
        ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        ct.blend_state.dst_color_blendfactor = blend >= 2 ? SDL_GPU_BLENDFACTOR_ONE : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        // 3 = 곱하기 보정: dst * (1 + src) — 코스틱처럼 장면 색에 비례해 밝힌다 (알파는 건드리지 않는다)
        if (blend == 3) ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_COLOR;
        ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    }
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.vertex_input_state = input;
    pi.primitive_type = prim;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE; // 와인딩 무관 (셰이더가 양면 처리)
    // 기본값(false)은 깊이 clamp — near 앞 조각이 깊이 0 으로 눌려 전부 가린다. 그림자(depthBias)만 clamp 로
    // 빛 절두체 밖 그림자 투사체를 살리고, 나머지는 정상적으로 잘라 낸다
    pi.rasterizer_state.enable_depth_clip = !depthBias;
    if (depthBias) {
        pi.rasterizer_state.enable_depth_bias = true;
        pi.rasterizer_state.depth_bias_constant_factor = 1.0f;
        pi.rasterizer_state.depth_bias_slope_factor = 1.75f;
    } else if (pullDepthBias != 0.0f) { // 굵은 보조선: 겹치는 면보다 살짝 앞으로 당겨 반쯤 묻히지 않게
        pi.rasterizer_state.enable_depth_bias = true;
        pi.rasterizer_state.depth_bias_constant_factor = pullDepthBias;
        pi.rasterizer_state.depth_bias_slope_factor = pullDepthBias * 0.1f;
    }
    pi.depth_stencil_state.enable_depth_test = depthTest;
    pi.depth_stencil_state.enable_depth_write = depthWrite;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pi.target_info.color_target_descriptions = hasColor ? &ct : nullptr;
    pi.target_info.num_color_targets = hasColor ? 1 : 0;
    pi.target_info.has_depth_stencil_target = hasDepthTarget;
    pi.target_info.depth_stencil_format = hasColor ? m_depthFormat : m_shadowFormat;
    SDL_GPUGraphicsPipeline* p = SDL_CreateGPUGraphicsPipeline(m_gpu->Device(), &pi);
    SDL_ReleaseGPUShader(m_gpu->Device(), vs);
    SDL_ReleaseGPUShader(m_gpu->Device(), fs);
    if (!p) CE_LOGE(Render, "파이프라인 생성 실패 (%s + %s): %s", vsName, fsName, SDL_GetError());
    return p;
}

bool SceneRenderer::Init(GpuContext& gpu, SDL_GPUTextureFormat outputFormat)
{
    m_gpu = &gpu;
    m_outputFormat = outputFormat;
    SDL_GPUDevice* d = gpu.Device();
    // D32 를 못 쓰는 기기(일부 모바일)는 D16 으로
    m_depthFormat = SDL_GPUTextureSupportsFormat(d, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)
                        ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT
                        : SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    // 물 렌더가 장면 깊이를 샘플러로 읽을 수 있나: 형식 지원 여부로만 정해진다 (CreateDepthTexture 로 만든 모든 깊이 텍스처가 같다)
    m_depthSampleable = SDL_GPUTextureSupportsFormat(d, m_depthFormat, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
    m_shadowFormat = SDL_GPUTextureSupportsFormat(d, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                                  SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER)
                         ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT
                         : SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    if (!SDL_GPUTextureSupportsFormat(d, m_hdrFormat, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
        CE_LOGW(Render, "RGBA16F 렌더 타깃 미지원 — RGBA8 로 대체 (HDR 범위 없음)");
        m_hdrFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    }

    // 정점 입력 배치
    SDL_GPUVertexBufferDescription meshVb{ 0, sizeof(MeshVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0 };
    SDL_GPUVertexAttribute meshAttrs[3] = { { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 }, { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 12 },
                                            { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 24 } };
    const SDL_GPUVertexInputState meshInput{ &meshVb, 1, meshAttrs, 3 };

    SDL_GPUVertexBufferDescription skinVb{ 0, sizeof(SkinnedVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0 };
    SDL_GPUVertexAttribute skinAttrs[5] = {
        { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(SkinnedVertex, pos) },
        { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(SkinnedVertex, normal) },
        { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(SkinnedVertex, uv) },
        { 3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, offsetof(SkinnedVertex, bones) },
        { 4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(SkinnedVertex, weights) },
    };
    const SDL_GPUVertexInputState skinInput{ &skinVb, 1, skinAttrs, 5 };

    SDL_GPUVertexBufferDescription lineVb{ 0, sizeof(LineVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0 };
    SDL_GPUVertexAttribute lineAttrs[2] = { { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 }, { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 12 } };
    const SDL_GPUVertexInputState lineInput{ &lineVb, 1, lineAttrs, 2 };

    SDL_GPUVertexBufferDescription partVb{ 0, sizeof(ParticleVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0 };
    SDL_GPUVertexAttribute partAttrs[3] = { { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 },
                                            { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 12 },
                                            { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 20 } };
    const SDL_GPUVertexInputState partInput{ &partVb, 1, partAttrs, 3 };
    const SDL_GPUVertexInputState noInput{};

    const auto TRI = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    m_skinnedPipeline = CreatePipeline("skinned.vert", "mesh.frag", 1, 5, 2, skinInput, TRI, m_hdrFormat, true, true, true, 0, false, true, 1);
    m_skinnedAlpha = CreatePipeline("skinned.vert", "mesh_alpha.frag", 1, 5, 2, skinInput, TRI, m_hdrFormat, true, true, false, 1, false, true, 1);
    // 물 부피: 깊이 버퍼를 묶지 않는다 (같은 깊이 텍스처를 샘플러로 읽으므로). 가림 판정은 셰이더가 깊이 복사 없이 직접 한다
    m_waterPipeline = CreatePipeline("skinned.vert", "water.frag", 1, 3, 2, skinInput, TRI, m_hdrFormat, true, false, false, 0, false, false, 1);
    m_causticPipeline = CreatePipeline("fullscreen.vert", "water_caustic.frag", 0, 2, 2, noInput, TRI, m_hdrFormat, true, false, false, 3, false, false);
    if (!m_waterPipeline || !m_causticPipeline) CE_LOGW(Render, "물 부피 파이프라인 생성 실패 (water 셰이더?) — 물 모델을 반투명으로 그립니다");
    m_meshInst = CreatePipeline("mesh_inst.vert", "mesh_inst.frag", 1, 5, 2, meshInput, TRI, m_hdrFormat, true, true, true, 0, false, true, 1);
    m_shadowInst = CreatePipeline("mesh_inst.vert", "shadow.frag", 1, 0, 0, meshInput, TRI, m_hdrFormat, false, true, true, 0, true, true, 1);
    m_shadowSkinned = CreatePipeline("skinned.vert", "shadow.frag", 1, 0, 0, skinInput, TRI, m_hdrFormat, false, true, true, 0, true, true, 1);
    m_skyPipeline = CreatePipeline("fullscreen.vert", "sky.frag", 0, 0, 1, noInput, TRI, m_hdrFormat, true, false, false, 0);
    m_particleAlpha = CreatePipeline("particle.vert", "particle.frag", 1, 0, 0, partInput, TRI, m_hdrFormat, true, true, false, 1);
    m_particleAdd = CreatePipeline("particle.vert", "particle.frag", 1, 0, 0, partInput, TRI, m_hdrFormat, true, true, false, 2);
    m_spriteAlpha = CreatePipeline("particle.vert", "sprite.frag", 1, 1, 0, partInput, TRI, m_hdrFormat, true, true, false, 1);
    m_spriteAdd = CreatePipeline("particle.vert", "sprite.frag", 1, 1, 0, partInput, TRI, m_hdrFormat, true, true, false, 2);
    m_tonemapPipeline = CreatePipeline("fullscreen.vert", "tonemap.frag", 0, 2, 1, noInput, TRI, m_outputFormat, true, false, false, 0);
    m_bloomDown = CreatePipeline("fullscreen.vert", "bloom_down.frag", 0, 1, 1, noInput, TRI, m_hdrFormat, true, false, false, 0, false, false);
    m_bloomUp = CreatePipeline("fullscreen.vert", "bloom_up.frag", 0, 1, 1, noInput, TRI, m_hdrFormat, true, false, false, 2, false, false);
    m_linePipeline = CreatePipeline("triangle.vert", "triangle.frag", 1, 0, 0, lineInput, SDL_GPU_PRIMITIVETYPE_LINELIST, m_outputFormat, true, true, false, 1);
    m_overlayLinePipeline = CreatePipeline("triangle.vert", "triangle.frag", 1, 0, 0, lineInput, SDL_GPU_PRIMITIVETYPE_LINELIST, m_outputFormat, true, false, false, 1);
    // 굵은 선 (충돌체): CPU 가 NDC 삼각형으로 펼친 것을 단위 행렬로 그린다
    m_thickLinePipeline = CreatePipeline("triangle.vert", "triangle.frag", 1, 0, 0, lineInput, TRI, m_outputFormat, true, true, false, 1, false, true, 0, -24.0f);
    m_overlayThickPipeline = CreatePipeline("triangle.vert", "triangle.frag", 1, 0, 0, lineInput, TRI, m_outputFormat, true, false, false, 1);
    if (!m_thickLinePipeline || !m_overlayThickPipeline) CE_LOGW(Render, "굵은 보조선 파이프라인 생성 실패 — 굵은 선을 1px 선으로 그립니다");
    if (!m_skinnedAlpha) CE_LOGW(Render, "반투명 모델 파이프라인 생성 실패 (mesh_alpha 셰이더?) — 반투명 모델을 불투명으로 그립니다");
    if (!m_skinnedPipeline || !m_shadowSkinned || !m_skyPipeline || !m_particleAlpha || !m_particleAdd || !m_spriteAlpha || !m_spriteAdd ||
        !m_tonemapPipeline || !m_linePipeline || !m_overlayLinePipeline || !m_bloomDown || !m_bloomUp || !m_meshInst || !m_shadowInst)
        return false;

    // 샘플러
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_LINEAR;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    si.max_lod = 1000.0f; // UI 이미지는 밉맵이 있는 텍스처도 이 샘플러로 읽는다 (축소 시 반짝임 방지)
    m_linearClamp = SDL_CreateGPUSampler(d, &si);
    si.enable_compare = true;
    si.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL; // 기준 깊이 <= 섀도맵 깊이 → 빛 받음
    m_shadowSampler = SDL_CreateGPUSampler(d, &si);
    SDL_GPUSamplerCreateInfo pi{};
    pi.min_filter = pi.mag_filter = SDL_GPU_FILTER_NEAREST;
    pi.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    pi.address_mode_u = pi.address_mode_v = pi.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    pi.max_lod = 1000.0f;
    m_pointClamp = SDL_CreateGPUSampler(d, &pi);
    pi.address_mode_u = pi.address_mode_v = pi.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    m_pointRepeat = SDL_CreateGPUSampler(d, &pi);
    SDL_GPUSamplerCreateInfo ri{};
    ri.min_filter = ri.mag_filter = SDL_GPU_FILTER_LINEAR;
    ri.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    ri.address_mode_u = ri.address_mode_v = ri.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    ri.max_lod = 1000.0f;
    ri.enable_anisotropy = true;
    ri.max_anisotropy = 8.0f;
    m_linearRepeat = SDL_CreateGPUSampler(d, &ri);
    m_white = CreateSolidTexture(255, 255, 255, 255);
    m_flatNormal = CreateSolidTexture(128, 128, 255, 255);
    m_shadowMap = CreateTarget(d, m_shadowFormat, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, m_shadowSize,
                               m_shadowSize, true, {});
    if (!m_linearClamp || !m_pointClamp || !m_pointRepeat || !m_shadowSampler || !m_shadowMap || !m_linearRepeat || !m_white || !m_flatNormal) return false;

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
    if (!InitUI()) CE_LOGW(Render, "게임 UI 렌더 초기화 실패 — UI 를 그리지 않습니다");
    return m_meshBuffer && m_gridBuffer;
}

void SceneRenderer::Shutdown()
{
    if (!m_gpu || !m_gpu->Device()) return;
    SDL_GPUDevice* d = m_gpu->Device();
    ShutdownUI();
    for (SDL_GPUBuffer** b : { &m_meshBuffer, &m_gridBuffer, &m_lineBuffer, &m_particleBuffer, &m_instanceBuffer, &m_boneBuffer, &m_spriteBuffer })
        if (*b) SDL_ReleaseGPUBuffer(d, *b), *b = nullptr;
    for (SDL_GPUTransferBuffer** t : { &m_lineTransfer, &m_particleTransfer, &m_instanceTransfer, &m_boneTransfer, &m_spriteTransfer })
        if (*t) SDL_ReleaseGPUTransferBuffer(d, *t), *t = nullptr;
    for (SDL_GPUGraphicsPipeline** p : { &m_skinnedPipeline, &m_skinnedAlpha, &m_shadowSkinned, &m_skyPipeline, &m_tonemapPipeline,
                                         &m_linePipeline, &m_overlayLinePipeline, &m_thickLinePipeline, &m_overlayThickPipeline, &m_particleAlpha, &m_particleAdd, &m_bloomDown, &m_bloomUp, &m_meshInst, &m_shadowInst, &m_spriteAlpha, &m_spriteAdd, &m_waterPipeline, &m_causticPipeline })
        if (*p) SDL_ReleaseGPUGraphicsPipeline(d, *p), *p = nullptr;
    for (auto& [k, gt] : m_textures) {
        if (gt.texture) SDL_ReleaseGPUTexture(d, gt.texture);
        if (gt.upload) SDL_ReleaseGPUTransferBuffer(d, gt.upload);
    }
    m_textures.clear();
    m_depthSampleable = false;
    for (SDL_GPUTexture** t : { &m_hdr, &m_sceneCopy, &m_shadowMap, &m_white, &m_flatNormal })
        if (*t) SDL_ReleaseGPUTexture(d, *t), *t = nullptr;
    for (SDL_GPUSampler** s : { &m_linearClamp, &m_shadowSampler, &m_linearRepeat, &m_pointClamp, &m_pointRepeat })
        if (*s) SDL_ReleaseGPUSampler(d, *s), *s = nullptr;
    for (auto& [k, gm] : m_meshes) ReleaseGpuMesh(gm);
    m_meshes.clear();
    m_lineCapacity = m_particleCapacity = m_instanceCapacity = m_boneCapacity = m_spriteCapacity = 0;
    m_spriteBatches.clear();
    for (SDL_GPUTexture* t : m_bloom) SDL_ReleaseGPUTexture(d, t);
    m_bloom.clear();
    m_bloomSize.clear();
    m_hdrW = m_hdrH = 0;
}

SDL_GPUTexture* SceneRenderer::CreateDepthTexture(uint32_t width, uint32_t height) const
{
    // 물 렌더가 장면 깊이를 샘플러로 읽을 수 있게 샘플러 용도도 켠다 (지원하는 형식일 때만)
    SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    if (m_depthSampleable) usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
    return CreateTarget(m_gpu->Device(), m_depthFormat, usage, width, height, true, {});
}

bool SceneRenderer::EnsureHdrTarget(uint32_t width, uint32_t height)
{
    if (m_hdr && m_hdrW == width && m_hdrH == height) return true;
    SDL_GPUDevice* d = m_gpu->Device();
    if (m_hdr) SDL_ReleaseGPUTexture(d, m_hdr);
    if (m_sceneCopy) SDL_ReleaseGPUTexture(d, m_sceneCopy);
    m_sceneCopy = nullptr;
    for (SDL_GPUTexture* t : m_bloom) SDL_ReleaseGPUTexture(d, t);
    m_bloom.clear();
    m_bloomSize.clear();
    m_hdr = CreateTarget(d, m_hdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, width, height, false, { 0, 0, 0, 0 });
    // 물 렌더용 HDR 복사본 (물 모델이 있는 프레임에서만 복사한다)
    if (m_waterPipeline) m_sceneCopy = CreateTarget(d, m_hdrFormat, SDL_GPU_TEXTUREUSAGE_SAMPLER, width, height, false, { 0, 0, 0, 0 });
    // 블룸 단계: 1/2 부터 최대 6단계 (짧은 변이 8px 아래로 내려가면 중단)
    uint32_t w = width / 2, h = height / 2;
    for (int i = 0; i < 6 && w >= 8 && h >= 8; ++i, w /= 2, h /= 2) {
        SDL_GPUTexture* t = CreateTarget(d, m_hdrFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, w, h, false, { 0, 0, 0, 1 });
        if (!t) break;
        m_bloom.push_back(t);
        m_bloomSize.emplace_back(w, h);
    }
    m_hdrW = width;
    m_hdrH = height;
    return m_hdr != nullptr;
}

void SceneRenderer::RenderBloom(SDL_GPUCommandBuffer* cmd, float threshold)
{
    if (m_bloom.empty()) return;
    auto pass = [&](SDL_GPUTexture* target, SDL_GPULoadOp load, SDL_GPUGraphicsPipeline* pipe, SDL_GPUTexture* src, float tx, float ty, float z, float w) {
        SDL_GPUColorTargetInfo ct{};
        ct.texture = target;
        ct.clear_color = { 0, 0, 0, 1 };
        ct.load_op = load;
        ct.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* rp = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(rp, pipe);
        SDL_GPUTextureSamplerBinding b{ src, m_linearClamp };
        SDL_BindGPUFragmentSamplers(rp, 0, &b, 1);
        const float p[4] = { tx, ty, z, w };
        SDL_PushGPUFragmentUniformData(cmd, 0, p, sizeof(p));
        SDL_DrawGPUPrimitives(rp, 3, 1, 0, 0);
        SDL_EndGPURenderPass(rp);
        ++m_stats.drawCalls;
    };
    // 다운샘플: HDR → 1/2 (임계값) → 1/4 → ...
    pass(m_bloom[0], SDL_GPU_LOADOP_DONT_CARE, m_bloomDown, m_hdr, 1.0f / m_hdrW, 1.0f / m_hdrH, threshold, 1.0f);
    for (size_t i = 1; i < m_bloom.size(); ++i)
        pass(m_bloom[i], SDL_GPU_LOADOP_DONT_CARE, m_bloomDown, m_bloom[i - 1], 1.0f / m_bloomSize[i - 1].first, 1.0f / m_bloomSize[i - 1].second,
             threshold, 0.0f);
    // 업샘플: 작은 단계부터 한 단계 큰 텍스처에 더한다
    for (size_t i = m_bloom.size() - 1; i > 0; --i)
        pass(m_bloom[i - 1], SDL_GPU_LOADOP_LOAD, m_bloomUp, m_bloom[i], 1.0f / m_bloomSize[i].first, 1.0f / m_bloomSize[i].second, 1.0f, 0.0f);
}

// ─── 동적 버퍼 업로드 ───────────────────────────────────────────────────────

namespace {
template <class T>
bool UploadDynamic(SDL_GPUDevice* d, SDL_GPUCommandBuffer* cmd, SDL_GPUBuffer*& buffer, SDL_GPUTransferBuffer*& transfer, uint32_t& capacity,
                   const T* a, size_t na, const T* b, size_t nb, SDL_GPUBufferUsageFlags usage = SDL_GPU_BUFFERUSAGE_VERTEX)
{
    const uint32_t count = static_cast<uint32_t>(na + nb);
    if (count == 0) return false;
    auto* dst = static_cast<T*>(MapDynamic(d, buffer, transfer, capacity, count, static_cast<uint32_t>(sizeof(T)), usage));
    if (!dst) return false;
    if (na) std::memcpy(dst, a, na * sizeof(T));
    if (nb) std::memcpy(dst + na, b, nb * sizeof(T));
    SDL_UnmapGPUTransferBuffer(d, transfer);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{ transfer, 0 };
    SDL_GPUBufferRegion region{ buffer, 0, static_cast<Uint32>(count * sizeof(T)) };
    SDL_UploadToGPUBuffer(copy, &src, &region, true);
    SDL_EndGPUCopyPass(copy);
    return true;
}
} // namespace

void SceneRenderer::UploadLines(SDL_GPUCommandBuffer* cmd, const DebugLines& lines, const Mat4& viewProj, uint32_t width, uint32_t height)
{
    // 버퍼 배치: [보통 깊이][보통 위][굵은 깊이][굵은 위] (정점 수는 m_line*/m_thick* Count)
    m_lineDepthCount = static_cast<uint32_t>(lines.depthTested.size());
    m_lineOverlayCount = static_cast<uint32_t>(lines.overlay.size());
    m_thickDepthCount = m_thickOverlayCount = 0;
    if (lines.thickDepth.empty() && lines.thickOverlay.empty()) {
        if (!UploadDynamic(m_gpu->Device(), cmd, m_lineBuffer, m_lineTransfer, m_lineCapacity, lines.depthTested.data(), lines.depthTested.size(),
                           lines.overlay.data(), lines.overlay.size()))
            m_lineDepthCount = m_lineOverlayCount = 0;
        return;
    }
    std::vector<LineVertex>& thin = m_lineScratch;
    std::vector<LineVertex>& thick = m_thickScratch;
    thin.clear();
    thick.clear();
    thin.insert(thin.end(), lines.depthTested.begin(), lines.depthTested.end());
    if (m_thickLinePipeline && m_overlayThickPipeline) {
        thin.insert(thin.end(), lines.overlay.begin(), lines.overlay.end());
        ExpandThickLines(lines.thickDepth, viewProj, static_cast<float>(width), static_cast<float>(height), thick);
        m_thickDepthCount = static_cast<uint32_t>(thick.size());
        ExpandThickLines(lines.thickOverlay, viewProj, static_cast<float>(width), static_cast<float>(height), thick);
        m_thickOverlayCount = static_cast<uint32_t>(thick.size()) - m_thickDepthCount;
    } else { // 굵은 선 파이프라인이 없으면 1px 선으로 대신
        const auto addThin = [&](const std::vector<ThickLine>& v) {
            for (const ThickLine& l : v) {
                thin.push_back({ l.a.x, l.a.y, l.a.z, l.c.r, l.c.g, l.c.b, l.c.a });
                thin.push_back({ l.b.x, l.b.y, l.b.z, l.c.r, l.c.g, l.c.b, l.c.a });
            }
        };
        addThin(lines.thickDepth);
        m_lineDepthCount = static_cast<uint32_t>(thin.size());
        thin.insert(thin.end(), lines.overlay.begin(), lines.overlay.end());
        addThin(lines.thickOverlay);
        m_lineOverlayCount = static_cast<uint32_t>(thin.size()) - m_lineDepthCount;
    }
    if (!UploadDynamic(m_gpu->Device(), cmd, m_lineBuffer, m_lineTransfer, m_lineCapacity, thin.data(), thin.size(), thick.data(), thick.size()))
        m_lineDepthCount = m_lineOverlayCount = m_thickDepthCount = m_thickOverlayCount = 0;
}

void SceneRenderer::BuildAndUploadParticles(SDL_GPUCommandBuffer* cmd, const World& world, const Camera& camera)
{
    m_particleAlphaCount = m_particleAddCount = 0;
    const auto& instances = world.Effects().Instances();
    if (instances.empty()) return;
    static std::vector<ParticleVertex> alphaVerts, addVerts;
    alphaVerts.clear();
    addVerts.clear();
    float rr[3];
    camera.Right(rr);
    const Vec3 right{ rr[0], rr[1], rr[2] };
    const Vec3 up = Cross(right, camera.ForwardVec());
    for (const auto& inst : instances) {
        if (!inst->asset) continue;
        const EffectAsset& a = *inst->asset;
        auto& out = a.blend == ParticleBlend::Additive ? addVerts : alphaVerts;
        // 색은 HDR 선형 공간으로 (더하기 합성은 밝게 빛나도록 2배)
        const float glow = a.blend == ParticleBlend::Additive ? 2.0f : 1.0f;
        for (const Particle& p : inst->particles) {
            const float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
            const float size = (a.sizeStart + (a.sizeEnd - a.sizeStart) * t) * 0.5f;
            const float cr = ToLinear(a.colorStart.r + (a.colorEnd.r - a.colorStart.r) * t) * glow;
            const float cg = ToLinear(a.colorStart.g + (a.colorEnd.g - a.colorStart.g) * t) * glow;
            const float cb = ToLinear(a.colorStart.b + (a.colorEnd.b - a.colorStart.b) * t) * glow;
            const float ca = a.colorStart.a + (a.colorEnd.a - a.colorStart.a) * t;
            const float cs = std::cos(p.rot) * size, sn = std::sin(p.rot) * size;
            const Vec3 ax = right * cs + up * sn, ay = up * cs - right * sn;
            const Vec3 q[4] = { p.pos - ax - ay, p.pos + ax - ay, p.pos + ax + ay, p.pos - ax + ay };
            const float uv[4][2] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } };
            const int idx[6] = { 0, 1, 2, 0, 2, 3 };
            for (int k : idx) out.push_back({ q[k].x, q[k].y, q[k].z, uv[k][0], uv[k][1], cr, cg, cb, ca });
        }
    }
    if (UploadDynamic(m_gpu->Device(), cmd, m_particleBuffer, m_particleTransfer, m_particleCapacity, alphaVerts.data(), alphaVerts.size(),
                      addVerts.data(), addVerts.size())) {
        m_particleAlphaCount = static_cast<uint32_t>(alphaVerts.size());
        m_particleAddCount = static_cast<uint32_t>(addVerts.size());
        m_stats.particles = (m_particleAlphaCount + m_particleAddCount) / 6;
    }
}

void SceneRenderer::BuildAndUploadSprites(SDL_GPUCommandBuffer* cmd, const World& world, const Camera& camera)
{
    m_spriteBatches.clear();
    struct Item
    {
        const SpriteRenderer* sr; // 둘 중 하나
        const Tilemap*        tm;
        Mat4                  m;
        float                 depth; // 카메라 앞쪽 거리 (멀수록 큼)
        SDL_GPUTexture*       tex;
        int Order() const { return sr ? sr->sortingOrder : tm->sortingOrder; }
    };
    static std::vector<Item> items;
    items.clear();
    const Vec3 eye = camera.Position(), fwd = camera.ForwardVec();
    world.ForEach([&](GameObject& o) {
        if (!o.active) return false;
        if (auto* sr = o.GetComponent<SpriteRenderer>(); sr && sr->enabled && sr->color.a > 0.0f) {
            const Mat4 m = o.WorldMatrix();
            items.push_back({ sr, nullptr, m, Dot(m.GetTranslation() - eye, fwd), nullptr });
        }
        if (auto* tm = o.GetComponent<Tilemap>(); tm && tm->enabled && tm->color.a > 0.0f && tm->TileCount() > 0) {
            const Mat4 m = o.WorldMatrix();
            items.push_back({ nullptr, tm, m, Dot(m.GetTranslation() - eye, fwd), nullptr });
        }
        return true;
    });
    if (items.empty()) return;
    // 순서: sortingOrder 작은 것 → 먼 것 먼저 (뒤에서 앞으로 반투명 합성). 같으면 계층 순서 유지
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        if (a.Order() != b.Order()) return a.Order() < b.Order();
        return a.depth > b.depth;
    });
    size_t quads = 0;
    for (Item& it : items) { // 업로드는 패스 밖 (여기)
        it.tex = GetTexture(it.sr ? it.sr->texture : it.tm->tileset, m_white);
        SpriteQuad tmp[9];
        quads += it.sr ? static_cast<size_t>(it.sr->BuildQuads(tmp)) : static_cast<size_t>(it.tm->TileCount());
    }

    const uint32_t vcount = static_cast<uint32_t>(quads * 6);
    auto* dst = static_cast<ParticleVertex*>(MapDynamic(m_gpu->Device(), m_spriteBuffer, m_spriteTransfer, m_spriteCapacity, vcount,
                                                        sizeof(ParticleVertex), SDL_GPU_BUFFERUSAGE_VERTEX));
    if (!dst) return;
    uint32_t n = 0;
    static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
    const auto addBatch = [&](SDL_GPUTexture* tex, SDL_GPUSampler* samp, bool add, uint32_t first, uint32_t count) {
        if (!m_spriteBatches.empty() && m_spriteBatches.back().texture == tex && m_spriteBatches.back().sampler == samp &&
            m_spriteBatches.back().additive == add && m_spriteBatches.back().first + m_spriteBatches.back().count == first)
            m_spriteBatches.back().count += count;
        else
            m_spriteBatches.push_back({ tex, samp, add, first, count });
    };
    for (const Item& it : items) {
        if (it.tm) { // 타일맵: 칸마다 사각형 하나 (같은 텍스처라 한 번에 그린다)
            const Tilemap& tm = *it.tm;
            const float cs = tm.cellSize;
            const float cr = ToLinear(tm.color.r), cg = ToLinear(tm.color.g), cb = ToLinear(tm.color.b), ca = std::clamp(tm.color.a, 0.0f, 1.0f);
            const uint32_t first = n;
            tm.ForEachTile([&](int x, int y, int t) {
                float u0, v0, u1, v1;
                tm.TileUV(t, u0, v0, u1, v1);
                const float x0 = static_cast<float>(x) * cs, y0 = static_cast<float>(y) * cs, x1 = x0 + cs, y1 = y0 + cs;
                const Vec3 q[4] = { it.m.TransformPoint({ x0, y0, 0 }), it.m.TransformPoint({ x1, y0, 0 }), it.m.TransformPoint({ x1, y1, 0 }),
                                    it.m.TransformPoint({ x0, y1, 0 }) };
                const float uv[4][2] = { { u0, v1 }, { u1, v1 }, { u1, v0 }, { u0, v0 } };
                for (int i = 0; i < 6; ++i) {
                    const int k = idx[i];
                    dst[n + i] = { q[k].x, q[k].y, q[k].z, uv[k][0], uv[k][1], cr, cg, cb, ca };
                }
                n += 6;
            });
            addBatch(it.tex, tm.filter == SpriteFilter::Point ? m_pointClamp : m_linearClamp, false, first, n - first);
            continue;
        }
        const SpriteRenderer& sr = *it.sr;
        SpriteQuad sq[9];
        const int nq = sr.BuildQuads(sq); // 9-슬라이스면 최대 9개
        const bool add = sr.blend == SpriteBlend::Additive;
        const float cr = ToLinear(sr.color.r), cg = ToLinear(sr.color.g), cb = ToLinear(sr.color.b), ca = std::clamp(sr.color.a, 0.0f, 1.0f);
        const uint32_t first = n;
        for (int s = 0; s < nq; ++s) {
            const SpriteQuad& d = sq[s];
            const Vec3 q[4] = { it.m.TransformPoint({ d.x0, d.y0, 0 }), it.m.TransformPoint({ d.x1, d.y0, 0 }), it.m.TransformPoint({ d.x1, d.y1, 0 }),
                                it.m.TransformPoint({ d.x0, d.y1, 0 }) };
            const float uv[4][2] = { { d.u0, d.v1 }, { d.u1, d.v1 }, { d.u1, d.v0 }, { d.u0, d.v0 } };
            for (int i = 0; i < 6; ++i) {
                const int k = idx[i];
                dst[n + i] = { q[k].x, q[k].y, q[k].z, uv[k][0], uv[k][1], cr, cg, cb, ca };
            }
            n += 6;
        }
        SDL_GPUSampler* samp = sr.IsTiling() ? (sr.filter == SpriteFilter::Point ? m_pointRepeat : m_linearRepeat)
                                             : (sr.filter == SpriteFilter::Point ? m_pointClamp : m_linearClamp);
        addBatch(it.tex, samp, add, first, n - first);
    }
    UnmapAndUpload(m_gpu->Device(), cmd, m_spriteBuffer, m_spriteTransfer, n * static_cast<uint32_t>(sizeof(ParticleVertex)));
    m_stats.sprites = static_cast<uint32_t>(items.size());
}

void SceneRenderer::ReleaseGpuMesh(GpuMesh& gm)
{
    SDL_GPUDevice* d = m_gpu->Device();
    if (gm.vb) SDL_ReleaseGPUBuffer(d, gm.vb); // 사용 중인 버퍼는 SDL_GPU 가 다 쓴 뒤 해제
    if (gm.ib) SDL_ReleaseGPUBuffer(d, gm.ib);
    if (gm.vbUpload) SDL_ReleaseGPUTransferBuffer(d, gm.vbUpload);
    if (gm.ibUpload) SDL_ReleaseGPUTransferBuffer(d, gm.ibUpload);
    gm = GpuMesh{};
}

SceneRenderer::GpuMesh* SceneRenderer::GetGpuMesh(const std::shared_ptr<MeshAsset>& mesh)
{
    if (!mesh || mesh->vertices.empty() || mesh->indices.empty()) return nullptr;
    auto it = m_meshes.find(mesh.get());
    if (it != m_meshes.end() && it->second.source.expired()) { // 같은 주소에 새 애셋이 들어온 경우 (재임포트)
        ReleaseGpuMesh(it->second);
        m_meshes.erase(it);
        it = m_meshes.end();
    }
    if (it != m_meshes.end() && it->second.revision == mesh->revision) return &it->second;

    // 코드가 바꾸는 런타임 메시 (revision > 0): 이 프레임 커맨드 버퍼로 제자리 업로드 (크기가 커질 때만 버퍼를 다시 만든다)
    if (mesh->revision > 0 && m_frameCmd) {
        GpuMesh& gm = m_meshes[mesh.get()];
        gm.source = mesh;
        SDL_GPUDevice* d = m_gpu->Device();
        const uint32_t nv = static_cast<uint32_t>(mesh->vertices.size()), ni = static_cast<uint32_t>(mesh->indices.size());
        void* vdst = MapDynamic(d, gm.vb, gm.vbUpload, gm.vbCap, nv, sizeof(SkinnedVertex), SDL_GPU_BUFFERUSAGE_VERTEX);
        if (vdst) {
            std::memcpy(vdst, mesh->vertices.data(), nv * sizeof(SkinnedVertex));
            UnmapAndUpload(d, m_frameCmd, gm.vb, gm.vbUpload, nv * static_cast<uint32_t>(sizeof(SkinnedVertex)));
        }
        void* idst = vdst ? MapDynamic(d, gm.ib, gm.ibUpload, gm.ibCap, ni, sizeof(uint32_t), SDL_GPU_BUFFERUSAGE_INDEX) : nullptr;
        if (idst) {
            std::memcpy(idst, mesh->indices.data(), ni * sizeof(uint32_t));
            UnmapAndUpload(d, m_frameCmd, gm.ib, gm.ibUpload, ni * static_cast<uint32_t>(sizeof(uint32_t)));
        }
        if (!vdst || !idst) {
            ReleaseGpuMesh(gm);
            m_meshes.erase(mesh.get());
            return nullptr;
        }
        gm.revision = mesh->revision;
        return &gm;
    }

    if (it != m_meshes.end()) { // 애셋 메시를 코드가 바꾼 경우 — 다시 만든다
        ReleaseGpuMesh(it->second);
        m_meshes.erase(it);
    }
    GpuMesh gm;
    gm.source = mesh;
    gm.revision = mesh->revision;
    gm.vb = m_gpu->CreateBufferWithData(SDL_GPU_BUFFERUSAGE_VERTEX, mesh->vertices.data(),
                                        static_cast<uint32_t>(mesh->vertices.size() * sizeof(SkinnedVertex)));
    gm.ib = m_gpu->CreateBufferWithData(SDL_GPU_BUFFERUSAGE_INDEX, mesh->indices.data(),
                                        static_cast<uint32_t>(mesh->indices.size() * sizeof(uint32_t)));
    if (!gm.vb || !gm.ib) {
        if (gm.vb) SDL_ReleaseGPUBuffer(m_gpu->Device(), gm.vb);
        if (gm.ib) SDL_ReleaseGPUBuffer(m_gpu->Device(), gm.ib);
        return nullptr;
    }
    return &(m_meshes[mesh.get()] = gm);
}

// 해제된 애셋의 GPU 메시·텍스처를 정리한다 (같은 주소가 재사용되기 전까지 VRAM 에 남지 않게)
void SceneRenderer::PruneExpiredCaches()
{
    SDL_GPUDevice* d = m_gpu->Device();
    for (auto it = m_meshes.begin(); it != m_meshes.end();) {
        if (it->second.source.expired()) {
            ReleaseGpuMesh(it->second);
            it = m_meshes.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_textures.begin(); it != m_textures.end();) {
        if (it->second.source.expired()) {
            SDL_ReleaseGPUTexture(d, it->second.texture);
            if (it->second.upload) SDL_ReleaseGPUTransferBuffer(d, it->second.upload);
            it = m_textures.erase(it);
        } else {
            ++it;
        }
    }
}

// ─── 렌더 ───────────────────────────────────────────────────────────────────

void SceneRenderer::Render(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* color, SDL_GPUTexture* depthTex, uint32_t width, uint32_t height,
                           const World& world, const Camera& camera, const RenderOptions& options)
{
    m_stats = {};
    if (!color || !depthTex || !m_meshBuffer || !width || !height || !EnsureHdrTarget(width, height)) return;
    if (++m_pruneCounter >= 120) { // 약 2초마다 해제된 애셋의 GPU 자원 정리
        m_pruneCounter = 0;
        PruneExpiredCaches();
    }
    const WorldSettings& ws = world.settings;
    const float aspect = static_cast<float>(width) / static_cast<float>(height);

    m_lineDepthCount = m_lineOverlayCount = m_thickDepthCount = m_thickOverlayCount = 0;
    if (options.lines) UploadLines(cmd, *options.lines, camera.ViewProjMatrix(aspect), width, height);
    BuildAndUploadParticles(cmd, world, camera);
    BuildAndUploadSprites(cmd, world, camera);

    CE_PROFILE_SCOPE("렌더/전체");
    // 렌더 앞단(수집·컬링·머티리얼·인스턴스 채우기)은 잡 시스템으로 병렬 처리한다.
    // 병렬 구간에서는 SDL_GPU·AssetManager·Profiler 를 부르지 않는다 (그런 일은 앞뒤 직렬 구간에서).
    struct PrimDraw { const MeshRenderer* mr; Mat4 model; Vec3 mn, mx; bool vis = true, shadowVis = true, needsAsset = false; const VideoPlayer* video = nullptr; };
    struct ModelDraw { ModelRenderer* mr; GpuMesh* gm; Mat4 model; Vec3 mn, mx; bool vis = true, shadowVis = true; uint32_t lod = 0; uint32_t boneOffset = 0, boneCount = 1; bool translucent = false; float sortDist = 0.0f; bool water = false, inWater = false; };
    struct PointDraw { const PointLight* l; Vec3 pos; float dist; };
    struct ModelCand { ModelRenderer* mr; Mat4 model; };
    struct GatherOut { std::vector<PrimDraw> prims; std::vector<ModelCand> models; std::vector<PointDraw> points; const DirectionalLight* sun; };
    struct GatherTask { GameObject* obj; Mat4 parent; bool recurse; };
    static std::vector<PrimDraw> prims;
    static std::vector<GatherOut> s_gatherOut;
    static std::vector<GatherTask> s_tasks, s_tasks2;
    // 프레임마다 다시 채우는 목록은 정적으로 두어 할당을 재사용한다 (Render 는 메인 스레드에서만 순차 호출)
    static std::vector<ModelDraw> models;
    static std::vector<PointDraw> points;
    models.clear();
    points.clear();
    const DirectionalLight* sun = nullptr;
    const Vec3 eye = camera.Position();
    // 물 패스를 쓸 수 있나: 파이프라인·HDR 복사본이 있고, 이 깊이 텍스처가 샘플러 용도를 가졌다
    static const bool s_noWaterPass = DiagEnvOn("CE_NO_WATER_PASS"); // 진단용(출시 빌드 제외, 값 1): 물 패스를 꺼서 오류 원인이 물 패스인지 가른다
    const bool waterReady = !s_noWaterPass && m_waterPipeline && m_causticPipeline && m_sceneCopy && m_depthSampleable;

    // ── 1) 수집: 계층을 내려가며 월드 행렬 누적. 루트가 적으면 몇 단계 펼쳐 작업 조각을 만든 뒤 병렬로 ──
    {
        CE_PROFILE_SCOPE("렌더/수집");
        s_tasks.clear();
        for (const auto& r : world.Roots()) s_tasks.push_back({ r.get(), Mat4::Identity(), true });
        const size_t wantTasks = (Jobs::WorkerCount() + 1) * 8;
        for (int round = 0; round < 4 && s_tasks.size() < wantTasks; ++round) {
            s_tasks2.clear();
            bool expanded = false;
            for (const GatherTask& t : s_tasks) {
                if (!t.recurse || t.obj->Children().empty() || !t.obj->active) {
                    s_tasks2.push_back(t);
                    continue;
                }
                // 자기 컴포넌트는 따로, 자식은 각각 작업으로 (깊이 우선 순서 유지 → 첫 방향광 선택이 같다)
                expanded = true;
                s_tasks2.push_back({ t.obj, t.parent, false });
                const Mat4 wm = t.parent * t.obj->LocalMatrix();
                for (const auto& ch : t.obj->Children()) s_tasks2.push_back({ ch.get(), wm, true });
            }
            s_tasks.swap(s_tasks2);
            if (!expanded) break;
        }
        const uint32_t nTasks = static_cast<uint32_t>(s_tasks.size());
        const uint32_t grain = Jobs::PickGrain(nTasks, 1);
        const uint32_t nChunks = Jobs::ChunkCount(nTasks, grain);
        if (s_gatherOut.size() < nChunks) s_gatherOut.resize(nChunks);
        Jobs::ParallelFor(nTasks, grain, [&](uint32_t begin, uint32_t end) {
            GatherOut& out = s_gatherOut[begin / grain];
            out.prims.clear();
            out.models.clear();
            out.points.clear();
            out.sun = nullptr;
            // 재귀 대신 명시적 스택 (std::function 재귀 호출 비용 제거)
            struct Item { GameObject* o; Mat4 parent; };
            thread_local std::vector<Item> stack;
            for (uint32_t ti = begin; ti < end; ++ti) {
                const GatherTask& t = s_tasks[ti];
                stack.clear();
                stack.push_back({ t.obj, t.parent });
                while (!stack.empty()) {
                    const Item it = stack.back();
                    stack.pop_back();
                    GameObject& o = *it.o;
                    if (!o.active) continue;
                    const Mat4 wm = it.parent * o.LocalMatrix();
                    for (const auto& c : o.Components()) {
                        if (!c->enabled) continue;
                        if (auto* mr = c->Cast<MeshRenderer>()) {
                            if (static_cast<int>(mr->shape) < 0 || static_cast<int>(mr->shape) >= 4) continue;
                            PrimDraw d{ mr, wm, {}, {} };
                            Vec3 lmn, lmx;
                            mr->LocalBounds(lmn, lmx);
                            TransformAabb(wm, lmn, lmx, d.mn, d.mx);
                            d.needsAsset = mr->material.IsSet();
                            // 같은 오브젝트의 동영상 재생 → 베이스 컬러를 동영상 프레임으로 (직렬 머티리얼 단계에서 텍스처 업로드)
                            if (const VideoPlayer* vp = o.GetComponent<VideoPlayer>(); vp && vp->enabled && vp->HasFrame() && vp->DrawsOnMesh()) {
                                d.video = vp;
                                d.needsAsset = true;
                            }
                            out.prims.push_back(d);
                        } else if (auto* md = c->Cast<ModelRenderer>()) {
                            out.models.push_back({ md, wm });
                        } else if (auto* dl = c->Cast<DirectionalLight>()) {
                            if (!out.sun) out.sun = dl;
                        } else if (auto* pl = c->Cast<PointLight>()) {
                            const Vec3 p = wm.GetTranslation();
                            out.points.push_back({ pl, p, Length(p - eye) - pl->range });
                        }
                    }
                    if (!t.recurse) continue; // 펼쳐진 노드: 자식은 별도 작업
                    const auto& children = o.Children();
                    for (size_t k = children.size(); k-- > 0;) stack.push_back({ children[k].get(), wm }); // 역순 push → 앞 자식부터
                }
            }
        });
        // 조각 순서대로 합치기 (prims 는 병렬 복사)
        static std::vector<uint32_t> s_offsets;
        s_offsets.assign(nChunks + 1, 0);
        m_frameCmd = cmd; // 런타임 메시 업로드 (렌더 패스 전이라 복사 패스를 열 수 있다)
        for (uint32_t c = 0; c < nChunks; ++c) {
            s_offsets[c + 1] = s_offsets[c] + static_cast<uint32_t>(s_gatherOut[c].prims.size());
            for (const ModelCand& mc : s_gatherOut[c].models) {
                if (GpuMesh* gm = GetGpuMesh(mc.mr->Mesh())) {
                    ModelDraw d{ mc.mr, gm, mc.model, {}, {} };
                    Vec3 lmn, lmx;
                    mc.mr->LocalBounds(lmn, lmx);
                    TransformAabb(mc.model, lmn, lmx, d.mn, d.mx);
                    // 물 부피: 물 패스가 쓸 수 있으면 따로 그리고, 못 쓰면(깊이가 샘플 불가 등) 일반 반투명으로 대신
                    const bool waterOk = mc.mr->water && waterReady;
                    d.water = waterOk;
                    d.translucent = (mc.mr->translucent || (mc.mr->water && !waterOk)) && m_skinnedAlpha; // 명시 플래그만 (tint.a 만으로는 바뀌지 않는다)
                    if (waterOk) d.translucent = false;
                    if (waterOk) d.shadowVis = false;
                    if (d.translucent || !mc.mr->castShadows) d.shadowVis = false; // 반투명·그림자 끔 모델은 그림자를 드리우지 않는다
                    d.inWater = d.translucent && mc.mr->inWater;
                    models.push_back(d);
                }
            }
            points.insert(points.end(), s_gatherOut[c].points.begin(), s_gatherOut[c].points.end());
            if (!sun) sun = s_gatherOut[c].sun;
        }
        m_frameCmd = nullptr;
        prims.resize(s_offsets[nChunks]);
        Jobs::ParallelFor(nChunks, 1, [&](uint32_t begin, uint32_t end) {
            for (uint32_t c = begin; c < end; ++c)
                if (!s_gatherOut[c].prims.empty())
                    std::memcpy(static_cast<void*>(prims.data() + s_offsets[c]), s_gatherOut[c].prims.data(), s_gatherOut[c].prims.size() * sizeof(PrimDraw));
        });
    }
    m_stats.objects = static_cast<uint32_t>(prims.size() + models.size());
    std::sort(points.begin(), points.end(), [](const PointDraw& a, const PointDraw& b) { return a.dist < b.dist; });
    if (points.size() > kMaxPointLights) points.resize(kMaxPointLights);
    m_stats.pointLights = static_cast<uint32_t>(points.size());

    const Mat4 viewProj = camera.ViewProjMatrix(aspect);
    const Vec3 lightDir = sun ? sun->Direction() : Normalize(Vec3{ -0.4f, -1.0f, -0.3f });
    const bool shadowsOn = sun && ws.shadows;

    // ── 그림자 행렬: 카메라 앞쪽 영역을 감싸는 직교 투영, 텍셀 단위로 스냅 (카메라 이동 시 떨림 방지) ──
    Mat4 shadowVP;
    float shadowTexelWorld = 0.0f;
    if (shadowsOn) {
        const float dist = std::max(ws.shadowDistance, 1.0f);
        const float radius = dist * 0.6f;
        const Vec3 center = eye + camera.ForwardVec() * (dist * 0.4f);
        const Vec3 up = std::fabs(lightDir.y) > 0.95f ? Vec3{ 1, 0, 0 } : Vec3{ 0, 1, 0 };
        const Mat4 view = Mat4::LookAt(center - lightDir * (radius * 3.0f), center, up);
        const Mat4 proj = Mat4::Ortho(-radius, radius, -radius, radius, 0.1f, radius * 6.0f);
        shadowVP = proj * view;
        const float half = static_cast<float>(m_shadowSize) * 0.5f;
        const Vec3 o = shadowVP.TransformPoint({ 0, 0, 0 });
        shadowVP.m[12] += std::round(o.x * half) / half - o.x;
        shadowVP.m[13] += std::round(o.y * half) / half - o.y;
        shadowTexelWorld = 2.0f * radius / static_cast<float>(m_shadowSize);
    }

    // ── 2) 절두체 컬링(메인·그림자) + 단색 머티리얼 계산: 병렬 ──
    static std::vector<MaterialBinding> primMats;
    primMats.resize(prims.size());
    {
        CE_PROFILE_SCOPE("렌더/컬링");
        const Frustum camFrustum = Frustum::FromViewProj(viewProj);
        Frustum shadowFrustum = Frustum::FromViewProj(shadowVP);
        // 빛 쪽 근평면은 검사하지 않는다 — 라이트 카메라 뒤의 높은 캐스터도 그림자를 드리워야 한다
        // (파이프라인은 depth clip 이 꺼져 있어 근평면 앞 깊이가 0 으로 눌려 그려진다 = shadow pancaking)
        shadowFrustum.planes[4][0] = shadowFrustum.planes[4][1] = shadowFrustum.planes[4][2] = 0.0f;
        shadowFrustum.planes[4][3] = 1.0f;
        std::atomic<uint32_t> culled{ 0 }, shadowCulled{ 0 };
        const uint32_t n = static_cast<uint32_t>(prims.size());
        Jobs::ParallelFor(n, Jobs::PickGrain(n, 512), [&](uint32_t begin, uint32_t end) {
            uint32_t c = 0, sc = 0;
            for (uint32_t i = begin; i < end; ++i) {
                PrimDraw& p = prims[i];
                if (!(p.vis = camFrustum.IntersectsAabb(p.mn, p.mx))) ++c;
                if (shadowsOn && !(p.shadowVis = shadowFrustum.IntersectsAabb(p.mn, p.mx))) ++sc;
                // 머티리얼 애셋이 없으면 색 값만으로 정해진다 (sRGB→선형 pow 가 비싸서 병렬로)
                if (p.vis && !p.needsAsset)
                    primMats[i] = ResolveMaterial(nullptr, p.mr->color, p.mr->metallic, p.mr->roughness, p.mr->emissive, p.mr->emissiveIntensity);
            }
            culled += c;
            shadowCulled += sc;
        });
        m_stats.culled = culled;
        m_stats.shadowCulled = shadowCulled;
        for (ModelDraw& md : models) {
            if (!(md.vis = camFrustum.IntersectsAabb(md.mn, md.mx))) ++m_stats.culled;
            if (shadowsOn && md.shadowVis && !(md.shadowVis = shadowFrustum.IntersectsAabb(md.mn, md.mx))) ++m_stats.shadowCulled;
        }
        // 화면 크기 기반 LOD 선택 (경계 구 반지름 / (거리 · tan(시야각/2)) = 화면 높이 대비 크기)
        const float tanHalf = std::tan(camera.fovY * 0.5f);
        for (ModelDraw& md : models) {
            if (!md.vis) continue;
            auto mesh = md.gm->source.lock();
            if (!mesh || mesh->lods.empty() || !ws.lodEnabled) continue;
            const Vec3 c = (md.mn + md.mx) * 0.5f;
            const float radius = Length(md.mx - md.mn) * 0.5f;
            const float dist = std::max(Length(c - eye), 1e-3f);
            // 직교: 거리와 무관하게 화면 세로 절반 대비 크기
            const float screen = radius * std::max(ws.lodDistanceScale, 0.01f) /
                                 (camera.orthographic ? std::max(camera.orthoHalfHeight, 1e-3f) : dist * tanHalf);
            for (size_t i = 0; i < mesh->lods.size(); ++i)
                if (screen < mesh->lods[i].screenSize) md.lod = static_cast<uint32_t>(i + 1);
        }
    }

    // 머티리얼 애셋을 쓰는 것은 직렬 (애셋 로드·텍스처 업로드). 같은 GUID 는 한 번만 푼다
    {
        CE_PROFILE_SCOPE("렌더/머티리얼");
        const std::string* lastGuid = nullptr;
        MaterialBinding lastMb{};
        for (size_t i = 0; i < prims.size(); ++i) {
            const PrimDraw& p = prims[i];
            if (!p.vis || !p.needsAsset) continue;
            if (p.video) { // 동영상 화면: 조명 없이 프레임 색 그대로
                MaterialBinding vb = ResolveMaterial(nullptr, Color{ 1, 1, 1, 1 }, 0.0f, 1.0f, Color{ 0, 0, 0, 1 }, 0.0f);
                vb.uniforms[7] = 1.0f; // unlit
                vb.textures[0] = GetTexture(p.video->Frame(), m_white);
                primMats[i] = vb;
                continue;
            }
            if (!lastGuid || *lastGuid != p.mr->material.guid) {
                auto mat = AssetManager::Get<MaterialAsset>(p.mr->material);
                lastMb = ResolveMaterial(mat.get(), p.mr->color, p.mr->metallic, p.mr->roughness, p.mr->emissive, p.mr->emissiveIntensity);
                lastGuid = mat ? &p.mr->material.guid : nullptr; // 애셋이 없으면 색 값이 오브젝트마다 다르다
            }
            primMats[i] = lastMb;
        }
    }
    static std::vector<std::vector<MaterialBinding>> modelMats;
    modelMats.resize(models.size());
    for (auto& v : modelMats) v.clear();
    for (size_t mi = 0; mi < models.size(); ++mi) {
        if (!models[mi].vis) continue;
        auto mesh = models[mi].gm->source.lock();
        if (!mesh) continue;
        const ModelRenderer* mr = models[mi].mr;
        auto over = AssetManager::Get<MaterialAsset>(mr->materialOverride);
        for (const SubMesh& sm : mesh->submeshes) {
            auto mat = over ? over : AssetManager::Get<MaterialAsset>(AssetRef{ sm.material });
            const Color c{ sm.color.r * mr->tint.r, sm.color.g * mr->tint.g, sm.color.b * mr->tint.b, sm.color.a * mr->tint.a };
            MaterialBinding mb = ResolveMaterial(mat.get(), c, mr->metallic, mr->roughness, { 0, 0, 0, 1 }, 0.0f);
            if (mat) { // 머티리얼 색에도 틴트 곱하기 (머티리얼 색은 이미 선형이므로 틴트도 선형으로: 머티리얼 없는 경로와 밝기 일치)
                mb.uniforms[0] *= ToLinear(mr->tint.r);
                mb.uniforms[1] *= ToLinear(mr->tint.g);
                mb.uniforms[2] *= ToLinear(mr->tint.b);
                mb.uniforms[3] *= mr->tint.a;
            }
            if (mr->runtimeTexture) mb.textures[0] = GetTexture(mr->runtimeTexture, m_white); // 코드가 만든 텍스처 (화면 캡처 등)
            if (mr->unlit) mb.uniforms[7] = 1.0f;
            modelMats[mi].push_back(mb);
        }
    }

    // ── 3) 인스턴싱 묶음: 기본 도형을 (도형, 텍스처 4장) 묶음별로 계수 정렬(O(n), 안정) 후
    //       인스턴스 데이터를 업로드 버퍼에 직접 병렬로 쓴다 ──
    struct InstanceData { float model[16]; float normal[16]; float u[16]; }; // mesh_inst.vert.hlsl Instance 와 같은 배치 (192B)
    struct Batch { int shape; SDL_GPUTexture* tex[4]; uint32_t first, count; };
    static std::vector<Batch> mainBatches, shadowBatches;
    mainBatches.clear();
    shadowBatches.clear();
    {
        CE_PROFILE_SCOPE("렌더/인스턴스");
        static std::vector<uint32_t> s_group, s_dst, s_shadowDst;
        const uint32_t n = static_cast<uint32_t>(prims.size());
        s_group.resize(n);
        s_dst.assign(n, UINT32_MAX);
        s_shadowDst.assign(n, UINT32_MAX);
        // 묶음 찾기 (묶음 수는 적다: 직전 묶음 먼저 비교)
        struct Group { int shape; SDL_GPUTexture* tex[4]; uint32_t count, first, cursor; };
        static std::vector<Group> groups;
        groups.clear();
        uint32_t last = UINT32_MAX;
        for (uint32_t i = 0; i < n; ++i) {
            if (!prims[i].vis) continue;
            const int shape = static_cast<int>(prims[i].mr->shape);
            const MaterialBinding& mb = primMats[i];
            auto same = [&](const Group& g) { return g.shape == shape && std::memcmp(g.tex, mb.textures, sizeof(g.tex)) == 0; };
            if (last == UINT32_MAX || !same(groups[last])) {
                last = UINT32_MAX;
                for (uint32_t g = 0; g < groups.size(); ++g)
                    if (same(groups[g])) { last = g; break; }
                if (last == UINT32_MAX) {
                    groups.push_back({ shape, { mb.textures[0], mb.textures[1], mb.textures[2], mb.textures[3] }, 0, 0, 0 });
                    last = static_cast<uint32_t>(groups.size() - 1);
                }
            }
            s_group[i] = last;
            ++groups[last].count;
        }
        // 묶음 순서: 도형 → 텍스처 주소 (이전 정렬 기준과 같다)
        static std::vector<uint32_t> gorder;
        gorder.resize(groups.size());
        for (uint32_t g = 0; g < gorder.size(); ++g) gorder[g] = g;
        std::sort(gorder.begin(), gorder.end(), [&](uint32_t a, uint32_t b) {
            if (groups[a].shape != groups[b].shape) return groups[a].shape < groups[b].shape;
            return std::memcmp(groups[a].tex, groups[b].tex, sizeof(groups[a].tex)) < 0;
        });
        uint32_t total = 0;
        for (uint32_t g : gorder) {
            Group& gr = groups[g];
            gr.first = gr.cursor = total;
            mainBatches.push_back({ gr.shape, { gr.tex[0], gr.tex[1], gr.tex[2], gr.tex[3] }, gr.first, gr.count });
            m_stats.triangles += m_shapes[gr.shape].count / 3 * gr.count;
            total += gr.count;
        }
        for (uint32_t i = 0; i < n; ++i)
            if (prims[i].vis) s_dst[i] = groups[s_group[i]].cursor++;
        // 그림자 캐스터: 도형별 (바닥 평면은 그림자를 받기만)
        if (shadowsOn) {
            uint32_t shapeCount[4] = {}, shapeCursor[4];
            for (uint32_t i = 0; i < n; ++i)
                if (prims[i].shadowVis && prims[i].mr->shape != MeshShape::Plane) ++shapeCount[static_cast<int>(prims[i].mr->shape)];
            for (int s = 0; s < 4; ++s) {
                shapeCursor[s] = total;
                if (shapeCount[s]) shadowBatches.push_back({ s, {}, total, shapeCount[s] });
                total += shapeCount[s];
                m_stats.shadowCasters += shapeCount[s];
            }
            for (uint32_t i = 0; i < n; ++i)
                if (prims[i].shadowVis && prims[i].mr->shape != MeshShape::Plane) s_shadowDst[i] = shapeCursor[static_cast<int>(prims[i].mr->shape)]++;
        }
        if (total) {
            if (auto* dst = static_cast<InstanceData*>(MapDynamic(m_gpu->Device(), m_instanceBuffer, m_instanceTransfer, m_instanceCapacity, total, sizeof(InstanceData),
                                                                 SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ))) {
                Jobs::ParallelFor(n, Jobs::PickGrain(n, 512), [&](uint32_t begin, uint32_t end) {
                    for (uint32_t i = begin; i < end; ++i) {
                        const PrimDraw& p = prims[i];
                        if (s_dst[i] != UINT32_MAX) {
                            InstanceData& d = dst[s_dst[i]];
                            std::memcpy(d.model, p.model.m, sizeof(d.model));
                            std::memcpy(d.normal, NormalMatrixTRS(p.model).m, sizeof(d.normal));
                            std::memcpy(d.u, primMats[i].uniforms, sizeof(d.u));
                        }
                        if (s_shadowDst[i] != UINT32_MAX) {
                            InstanceData& d = dst[s_shadowDst[i]];
                            std::memcpy(d.model, p.model.m, sizeof(d.model)); // 그림자는 모델 행렬만 쓴다
                            std::memset(d.normal, 0, sizeof(d.normal));       // 나머지는 0 (업로드 버퍼의 이전 값이 남지 않게)
                            std::memset(d.u, 0, sizeof(d.u));
                        }
                    }
                });
                UnmapAndUpload(m_gpu->Device(), cmd, m_instanceBuffer, m_instanceTransfer, total * static_cast<uint32_t>(sizeof(InstanceData)));
            } else {
                mainBatches.clear();
                shadowBatches.clear();
            }
        }
    }
    struct InstFrame { float viewProj[16]; uint32_t offset[4]; };

    // ── 뼈 행렬: 보이는 모델의 스키닝 행렬을 스토리지 버퍼 하나에 모아 올린다 ──
    // (유니폼으로 모델마다 8KB 를 밀면 유니폼 블록이 금방 차고, Vulkan 백엔드는 유니폼 범위가 4KB 라 64번 뼈 이후가 깨진다)
    // 0번 = 단위 행렬 — 정적 메시는 이것만 쓴다
    {
        uint32_t boneTotal = 1;
        for (ModelDraw& md : models) {
            md.boneOffset = 0;
            md.boneCount = 1;
            if (!md.vis && !(shadowsOn && md.shadowVis)) continue;
            auto mesh = md.gm->source.lock();
            if (!mesh || !mesh->IsSkinned()) continue;
            const std::vector<Mat4>& skin = md.mr->SkinMatrices();
            if (skin.empty()) continue;
            md.boneOffset = boneTotal;
            md.boneCount = static_cast<uint32_t>(std::min<size_t>(skin.size(), kMaxBones));
            boneTotal += md.boneCount;
        }
        if (auto* dst = static_cast<Mat4*>(MapDynamic(m_gpu->Device(), m_boneBuffer, m_boneTransfer, m_boneCapacity, boneTotal, sizeof(Mat4),
                                                       SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ))) {
            dst[0] = Mat4::Identity();
            for (const ModelDraw& md : models)
                if (md.boneOffset) std::memcpy(dst + md.boneOffset, md.mr->SkinMatrices().data(), md.boneCount * sizeof(Mat4));
            UnmapAndUpload(m_gpu->Device(), cmd, m_boneBuffer, m_boneTransfer, boneTotal * static_cast<uint32_t>(sizeof(Mat4)));
        } else {
            // 업로드 실패: 초기화 안 된 뼈 행렬로 그리지 않도록 모두 단위 행렬(0번)로 되돌린다
            for (ModelDraw& md : models) {
                md.boneOffset = 0;
                md.boneCount = 1;
            }
            // 큰 버퍼 생성에 실패해 뼈 버퍼가 사라졌으면 단위 행렬 하나짜리 작은 버퍼라도 만들어
            // FBX 모델 전체(정적 메시 포함)가 화면에서 사라지지 않게 한다
            if (!m_boneBuffer) {
                if (auto* one = static_cast<Mat4*>(MapDynamic(m_gpu->Device(), m_boneBuffer, m_boneTransfer, m_boneCapacity, 1, sizeof(Mat4),
                                                               SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ))) {
                    one[0] = Mat4::Identity();
                    UnmapAndUpload(m_gpu->Device(), cmd, m_boneBuffer, m_boneTransfer, static_cast<uint32_t>(sizeof(Mat4)));
                }
            }
        }
    }

    // ── 1) 그림자 패스 ──
    {
        CE_PROFILE_SCOPE("렌더/그림자");
        SDL_GPUDepthStencilTargetInfo sd{};
        sd.texture = m_shadowMap;
        sd.clear_depth = 1.0f;
        sd.load_op = SDL_GPU_LOADOP_CLEAR;
        sd.store_op = SDL_GPU_STOREOP_STORE;
        sd.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        sd.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        // 그림자가 꺼져 있으면 패스(2048² 클리어 포함)를 아예 열지 않는다 — 셰이더도 그림자 맵을 읽지 않는다
        SDL_GPURenderPass* pass = shadowsOn ? SDL_BeginGPURenderPass(cmd, nullptr, 0, &sd) : nullptr;
        if (pass) {
            if (!shadowBatches.empty() && m_instanceBuffer) {
                SDL_GPUBufferBinding vb{ m_meshBuffer, 0 };
                SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                SDL_BindGPUGraphicsPipeline(pass, m_shadowInst);
                SDL_BindGPUVertexStorageBuffers(pass, 0, &m_instanceBuffer, 1);
                InstFrame fr{};
                std::memcpy(fr.viewProj, shadowVP.m, sizeof(fr.viewProj));
                for (const Batch& b : shadowBatches) {
                    fr.offset[0] = b.first;
                    SDL_PushGPUVertexUniformData(cmd, 0, &fr, sizeof(fr));
                    const MeshRange& r = m_shapes[b.shape];
                    SDL_DrawGPUPrimitives(pass, r.count, b.count, r.first, 0);
                }
            }
            SDL_BindGPUGraphicsPipeline(pass, m_shadowSkinned);
            if (m_boneBuffer) SDL_BindGPUVertexStorageBuffers(pass, 0, &m_boneBuffer, 1);
            for (ModelDraw& md : models) {
                if (!m_boneBuffer) break;
                if (!md.shadowVis) continue;
                auto mesh = md.gm->source.lock();
                if (!mesh) continue;
                SDL_GPUBufferBinding mvb{ md.gm->vb, 0 };
                SDL_BindGPUVertexBuffers(pass, 0, &mvb, 1);
                SDL_GPUBufferBinding ib{ md.gm->ib, 0 };
                SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                ObjectUniforms ou{};
                std::memcpy(ou.mvp, (shadowVP * md.model).m, sizeof(ou.mvp));
                ou.bones[0] = md.boneOffset;
                ou.bones[1] = md.boneCount;
                SDL_PushGPUVertexUniformData(cmd, 0, &ou, sizeof(ou));
                // 그림자는 한 단계 낮은 LOD 로 충분 (크기가 작은 그림자 디테일은 보이지 않는다)
                const uint32_t slod = ws.lodEnabled ? std::min<uint32_t>(md.lod + 1, static_cast<uint32_t>(mesh->lods.size())) : 0;
                const std::vector<SubMesh>& ssubs = slod > 0 ? mesh->lods[slod - 1].submeshes : mesh->submeshes;
                for (const SubMesh& sm : ssubs) SDL_DrawGPUIndexedPrimitives(pass, sm.indexCount, 1, sm.indexStart, 0, 0);
                ++m_stats.shadowCasters;
            }
        }
        if (pass) SDL_EndGPURenderPass(pass);
    }

    // ── 공통 프레임 유니폼 ──
    FrameUniforms fu{};
    Set4(fu.eye, eye.x, eye.y, eye.z, 1);
    Set4(fu.lightDir, lightDir.x, lightDir.y, lightDir.z, shadowsOn ? 1.0f : 0.0f);
    if (sun) LinearColor(sun->color, sun->intensity, fu.lightColor);
    const Color skyAmb{ (ws.skyZenith.r + ws.skyHorizon.r) * 0.5f, (ws.skyZenith.g + ws.skyHorizon.g) * 0.5f, (ws.skyZenith.b + ws.skyHorizon.b) * 0.5f, 1 };
    LinearColor(skyAmb, ws.ambientIntensity, fu.sky);
    LinearColor(ws.groundColor, ws.ambientIntensity * 0.6f, fu.ground);
    LinearColor(ws.fogColor, 1.0f, fu.fog);
    fu.fog[3] = ws.fogDensity;
    std::memcpy(fu.shadowVP, shadowVP.m, sizeof(fu.shadowVP));
    Set4(fu.shadowParams, ws.shadowBias, 1.0f / static_cast<float>(m_shadowSize), ws.shadowSoftness, shadowTexelWorld * 1.5f);
    fu.pointCount[0] = static_cast<float>(points.size());
    for (size_t i = 0; i < points.size(); ++i) {
        Set4(fu.pointPos[i], points[i].pos.x, points[i].pos.y, points[i].pos.z, std::max(points[i].l->range, 0.01f));
        LinearColor(points[i].l->color, points[i].l->intensity, fu.pointColor[i]);
    }
    SDL_GPUTextureSamplerBinding shadowBinding{ m_shadowMap, m_shadowSampler };

    // 물이 있는 프레임이면 물 밖 반투명(유리 등)·스프라이트·파티클은 물 합성(코스틱 → HDR 복사 → 물) 뒤에 따로 그린다.
    // 물은 깊이 테스트 없이 장면을 덮어쓰므로, 먼저 그려 두면 물 앞의 반투명이 물 색으로 다시 칠해진다.
    // 단 inWater 반투명(부유 입자·고스트)은 물에 잠긴 물체라 기존처럼 물 앞 HDR 패스에 그려 물 흡수·굴절을 받는다
    static const bool s_legacyWaterOrder = DiagEnvOn("CE_WATER_LEGACY_ORDER"); // 진단용(출시 빌드 제외, 값 1): 예전 합성 순서로 전/후 비교
    bool splitWater = false;
    if (waterReady && m_boneBuffer && !s_legacyWaterOrder)
        for (const ModelDraw& md : models) splitWater = splitWater || (md.water && md.vis);

    auto bindMaterial = [&](SDL_GPURenderPass* rp, const MaterialBinding& mb) {
        SDL_GPUTextureSamplerBinding tb[5] = { shadowBinding,
                                               { mb.textures[0], m_linearRepeat },
                                               { mb.textures[1], m_linearRepeat },
                                               { mb.textures[2], m_linearRepeat },
                                               { mb.textures[3], m_linearRepeat } };
        SDL_BindGPUFragmentSamplers(rp, 0, tb, 5);
        SDL_PushGPUFragmentUniformData(cmd, 0, mb.uniforms, sizeof(mb.uniforms));
    };
    // FBX 모델 (스키닝, 정적 메시는 뼈 0 = 단위 행렬). 반투명 모델은 따로 모아 뒤에 그린다
    auto drawModel = [&](SDL_GPURenderPass* rp, size_t mi) {
        ModelDraw& md = models[mi];
        auto mesh = md.gm->source.lock();
        if (!mesh) return;
        SDL_GPUBufferBinding vb{ md.gm->vb, 0 };
        SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
        SDL_GPUBufferBinding ib{ md.gm->ib, 0 };
        SDL_BindGPUIndexBuffer(rp, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        ObjectUniforms ou{};
        std::memcpy(ou.mvp, (viewProj * md.model).m, sizeof(ou.mvp));
        std::memcpy(ou.model, md.model.m, sizeof(ou.model));
        std::memcpy(ou.normal, NormalMatrix(md.model).m, sizeof(ou.normal));
        ou.bones[0] = md.boneOffset;
        ou.bones[1] = md.boneCount;
        SDL_PushGPUVertexUniformData(cmd, 0, &ou, sizeof(ou));
        const std::vector<SubMesh>& subs = md.lod > 0 && md.lod <= mesh->lods.size() ? mesh->lods[md.lod - 1].submeshes : mesh->submeshes;
        if (md.lod > 0) ++m_stats.lodSwitches;
        for (size_t si = 0; si < subs.size() && si < modelMats[mi].size(); ++si) {
            const SubMesh& sm = subs[si];
            bindMaterial(rp, modelMats[mi][si]);
            SDL_DrawGPUIndexedPrimitives(rp, sm.indexCount, 1, sm.indexStart, 0, 0);
            ++m_stats.drawCalls;
            m_stats.triangles += sm.indexCount / 3;
        }
    };
    static std::vector<size_t> s_translucent;
    const Vec3 camFwd = camera.ForwardVec();

    // 2D 스프라이트 (깊이 테스트, 깊이 쓰기 없음 — 정렬한 순서대로 합성)
    auto drawSprites = [&](SDL_GPURenderPass* rp) {
        if (m_spriteBatches.empty() || !m_spriteBuffer) return;
        SDL_PushGPUVertexUniformData(cmd, 0, viewProj.m, sizeof(viewProj.m));
        SDL_GPUBufferBinding vb{ m_spriteBuffer, 0 };
        SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
        SDL_GPUGraphicsPipeline* bound = nullptr;
        for (const SpriteBatch& b : m_spriteBatches) {
            SDL_GPUGraphicsPipeline* p = b.additive ? m_spriteAdd : m_spriteAlpha;
            if (p != bound) {
                SDL_BindGPUGraphicsPipeline(rp, p);
                bound = p;
            }
            SDL_GPUTextureSamplerBinding tb{ b.texture, b.sampler };
            SDL_BindGPUFragmentSamplers(rp, 0, &tb, 1);
            SDL_DrawGPUPrimitives(rp, b.count, 1, b.first, 0);
            ++m_stats.drawCalls;
            m_stats.triangles += b.count / 3;
        }
    };
    // 반투명 모델 (깊이 테스트, 깊이 쓰기 없음) — 먼 것부터. which: 0 = 전부, 1 = inWater 만, 2 = inWater 아닌 것만
    auto drawTranslucentModels = [&](SDL_GPURenderPass* rp, int which) {
        if (s_translucent.empty()) return;
        std::stable_sort(s_translucent.begin(), s_translucent.end(), [](size_t a, size_t b) { return models[a].sortDist > models[b].sortDist; });
        SDL_BindGPUGraphicsPipeline(rp, m_skinnedAlpha);
        SDL_PushGPUFragmentUniformData(cmd, 1, &fu, sizeof(fu));
        SDL_BindGPUVertexStorageBuffers(rp, 0, &m_boneBuffer, 1);
        for (size_t mi : s_translucent) {
            if ((which == 1 && !models[mi].inWater) || (which == 2 && models[mi].inWater)) continue;
            drawModel(rp, mi);
        }
    };
    // 파티클 (깊이 테스트, 깊이 쓰기 없음) — 반투명 먼저, 더하기 나중
    auto drawParticles = [&](SDL_GPURenderPass* rp) {
        if ((!m_particleAlphaCount && !m_particleAddCount) || !m_particleBuffer) return;
        SDL_PushGPUVertexUniformData(cmd, 0, viewProj.m, sizeof(viewProj.m));
        SDL_GPUBufferBinding vb{ m_particleBuffer, 0 };
        SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
        if (m_particleAlphaCount) {
            SDL_BindGPUGraphicsPipeline(rp, m_particleAlpha);
            SDL_DrawGPUPrimitives(rp, m_particleAlphaCount, 1, 0, 0);
            ++m_stats.drawCalls;
        }
        if (m_particleAddCount) {
            SDL_BindGPUGraphicsPipeline(rp, m_particleAdd);
            SDL_DrawGPUPrimitives(rp, m_particleAddCount, 1, m_particleAlphaCount, 0);
            ++m_stats.drawCalls;
        }
    };

    // ── 2) HDR 패스 ──
    {
        CE_PROFILE_SCOPE("렌더/HDR");
        SDL_GPUColorTargetInfo ct{};
        ct.texture = m_hdr;
        // 하늘이 모든 픽셀을 덮는다 (생성 시 클리어 값과 같게 — 다르면 D3D12 가 느린 클리어 경고).
        // 단색 배경(2D)도 클리어 색을 바꾸지 않고 하늘 셰이더에 같은 색 셋을 넣어 그린다
        const bool solidBg = options.useWorldBackground && ws.solidBackground;
        SDL_FColor clearLinear = options.clearColor; // clearColor 는 sRGB — HDR 타깃은 선형이고 톤매핑이 노출을 곱하므로 되돌려 둔다
        {
            const float inv = ws.exposure > 1e-6f ? 1.0f / ws.exposure : 1.0f;
            clearLinear.r = ToLinear(clearLinear.r) * inv;
            clearLinear.g = ToLinear(clearLinear.g) * inv;
            clearLinear.b = ToLinear(clearLinear.b) * inv;
        }
        ct.clear_color = options.useWorldBackground ? SDL_FColor{ 0, 0, 0, 0 } : clearLinear;
        ct.load_op = SDL_GPU_LOADOP_CLEAR;
        ct.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPUDepthStencilTargetInfo dt{};
        dt.texture = depthTex;
        dt.clear_depth = 1.0f;
        dt.load_op = SDL_GPU_LOADOP_CLEAR;
        dt.store_op = SDL_GPU_STOREOP_STORE; // 톤매핑 뒤 선 그리기에서 다시 쓴다
        dt.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, &dt);

        // 하늘
        if (options.useWorldBackground) {
            SkyUniforms su{};
            std::memcpy(su.invViewProj, viewProj.Inverse().m, sizeof(su.invViewProj));
            Set4(su.eye, eye.x, eye.y, eye.z, 1);
            Set4(su.sunDir, -lightDir.x, -lightDir.y, -lightDir.z, sun && !solidBg ? ws.sunDiskSize : 0.0f);
            if (sun) LinearColor(sun->color, sun->intensity, su.sunColor);
            LinearColor(solidBg ? ws.backgroundColor : ws.skyZenith, 1.0f, su.zenith);
            LinearColor(solidBg ? ws.backgroundColor : ws.skyHorizon, 1.0f, su.horizon);
            LinearColor(solidBg ? (ws.backgroundGradient ? ws.backgroundColorBottom : ws.backgroundColor) : ws.groundColor, 1.0f, su.ground);
            su.mode[0] = solidBg && ws.backgroundGradient ? 1.0f : 0.0f;
            SDL_BindGPUGraphicsPipeline(pass, m_skyPipeline);
            SDL_PushGPUFragmentUniformData(cmd, 0, &su, sizeof(su));
            SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
            ++m_stats.drawCalls;
        }

        // 기본 도형 (인스턴싱)
        if (!mainBatches.empty() && m_instanceBuffer) {
            SDL_BindGPUGraphicsPipeline(pass, m_meshInst);
            SDL_PushGPUFragmentUniformData(cmd, 1, &fu, sizeof(fu));
            SDL_GPUBufferBinding meshVb{ m_meshBuffer, 0 };
            SDL_BindGPUVertexBuffers(pass, 0, &meshVb, 1);
            SDL_BindGPUVertexStorageBuffers(pass, 0, &m_instanceBuffer, 1);
            InstFrame fr{};
            std::memcpy(fr.viewProj, viewProj.m, sizeof(fr.viewProj));
            for (const Batch& b : mainBatches) {
                SDL_GPUTextureSamplerBinding tb[5] = { shadowBinding,
                                                       { b.tex[0], m_linearRepeat },
                                                       { b.tex[1], m_linearRepeat },
                                                       { b.tex[2], m_linearRepeat },
                                                       { b.tex[3], m_linearRepeat } };
                SDL_BindGPUFragmentSamplers(pass, 0, tb, 5);
                fr.offset[0] = b.first;
                SDL_PushGPUVertexUniformData(cmd, 0, &fr, sizeof(fr));
                const MeshRange& r = m_shapes[b.shape];
                SDL_DrawGPUPrimitives(pass, r.count, b.count, r.first, 0);
                ++m_stats.drawCalls;
            }
        }

        s_translucent.clear();
        if (m_boneBuffer) {
            SDL_BindGPUGraphicsPipeline(pass, m_skinnedPipeline);
            SDL_PushGPUFragmentUniformData(cmd, 1, &fu, sizeof(fu));
            SDL_BindGPUVertexStorageBuffers(pass, 0, &m_boneBuffer, 1);
            for (size_t mi = 0; mi < models.size(); ++mi) {
                if (!models[mi].vis || models[mi].water) continue; // 물은 아래 물 패스에서
                if (models[mi].translucent) {
                    models[mi].sortDist = Dot((models[mi].mn + models[mi].mx) * 0.5f - eye, camFwd); // 시선 깊이 (스프라이트 정렬과 같은 기준)
                    s_translucent.push_back(mi);
                    continue;
                }
                drawModel(pass, mi);
            }
        }

        // 물이 없는 프레임: 스프라이트 → 반투명 모델 → 파티클. 물이 있으면 inWater 반투명만 여기서 그리고 나머지는 물 합성 뒤에 (같은 순서로)
        if (!splitWater) {
            drawSprites(pass);
            drawTranslucentModels(pass, 0);
            drawParticles(pass);
        } else {
            drawTranslucentModels(pass, 1);
        }
        SDL_EndGPURenderPass(pass);
    }

    // ── 2.2) 물 부피: 코스틱(곱하기) → HDR 복사 → 물 겉껍질 (굴절·흡수·반사). 불투명·inWater 반투명이 그려진 뒤 (물 밖 반투명·스프라이트·파티클은 2.3 에서 물 위에) ──
    if (waterReady && m_boneBuffer) {
        struct WaterU { float invModel[16], invViewProj[16], boxHalf[4], plane[4], planeWorld[4], absorb[4], scatter[4], view[4], camRight[4], camUp[4], surface[4], surface2[4], camFwd[4], surfTint[4]; };
        struct CausticU { float invModel[16], invViewProj[16], boxHalf[4], plane[4], params[4], view[4]; };
        bool anyWater = false;
        for (const ModelDraw& md : models) anyWater = anyWater || (md.water && md.vis);
        if (anyWater) {
            CE_PROFILE_SCOPE("렌더/물");
            const Mat4 invVP = viewProj.Inverse();
            const Mat4 view = camera.ViewMatrix();
            const float invW = 1.0f / static_cast<float>(width), invH = 1.0f / static_cast<float>(height);
            auto beginPass = [&]() {
                SDL_GPUColorTargetInfo ct{};
                ct.texture = m_hdr;
                ct.load_op = SDL_GPU_LOADOP_LOAD;
                ct.store_op = SDL_GPU_STOREOP_STORE;
                return SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
            };
            // 1) 코스틱: 깊이에서 월드 위치를 복원해 물 부피 안의 불투명 면을 밝힌다
            {
                SDL_GPURenderPass* pass = beginPass();
                SDL_BindGPUGraphicsPipeline(pass, m_causticPipeline);
                SDL_GPUTextureSamplerBinding tb[2] = { { depthTex, m_pointClamp }, shadowBinding };
                SDL_BindGPUFragmentSamplers(pass, 0, tb, 2);
                SDL_PushGPUFragmentUniformData(cmd, 1, &fu, sizeof(fu));
                for (const ModelDraw& md : models) {
                    if (!md.water || !md.vis) continue;
                    const WaterShading& ws2 = md.mr->waterShading;
                    if (ws2.causticStrength <= 0.0f || ws2.surfaceOnly) continue;
                    CausticU cu{};
                    std::memcpy(cu.invModel, md.model.Inverse().m, sizeof(cu.invModel));
                    std::memcpy(cu.invViewProj, invVP.m, sizeof(cu.invViewProj));
                    Set4(cu.boxHalf, ws2.boxHalf.x, ws2.boxHalf.y, ws2.boxHalf.z, 0);
                    Set4(cu.plane, ws2.planeN.x, ws2.planeN.y, ws2.planeN.z, ws2.planeD);
                    Set4(cu.params, ws2.causticStrength, ws2.causticScale, ws2.time, ws2.causticFade);
                    Set4(cu.view, invW, invH, 0, 0);
                    SDL_PushGPUFragmentUniformData(cmd, 0, &cu, sizeof(cu));
                    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
                    ++m_stats.drawCalls;
                }
                SDL_EndGPURenderPass(pass);
            }
            // 2) 물을 그리기 전 장면 복사 (굴절 샘플용)
            {
                SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
                SDL_GPUTextureLocation src{}, dst{};
                src.texture = m_hdr;
                dst.texture = m_sceneCopy;
                SDL_CopyGPUTextureToTexture(cp, &src, &dst, width, height, 1, false);
                SDL_EndGPUCopyPass(cp);
            }
            // 3) 물 겉껍질
            {
                SDL_GPURenderPass* pass = beginPass();
                SDL_BindGPUGraphicsPipeline(pass, m_waterPipeline);
                SDL_GPUTextureSamplerBinding tb[3] = { { m_sceneCopy, m_linearClamp }, { depthTex, m_pointClamp }, shadowBinding };
                SDL_BindGPUFragmentSamplers(pass, 0, tb, 3);
                SDL_PushGPUFragmentUniformData(cmd, 1, &fu, sizeof(fu));
                SDL_BindGPUVertexStorageBuffers(pass, 0, &m_boneBuffer, 1);
                for (const ModelDraw& md : models) {
                    if (!md.water || !md.vis) continue;
                    auto mesh = md.gm->source.lock();
                    if (!mesh) continue;
                    const WaterShading& w2 = md.mr->waterShading;
                    WaterU wu{};
                    std::memcpy(wu.invModel, md.model.Inverse().m, sizeof(wu.invModel));
                    std::memcpy(wu.invViewProj, invVP.m, sizeof(wu.invViewProj));
                    Set4(wu.boxHalf, w2.boxHalf.x, w2.boxHalf.y, w2.boxHalf.z, 0);
                    Set4(wu.plane, w2.planeN.x, w2.planeN.y, w2.planeN.z, w2.planeD);
                    const Vec3 pnw = Normalize(md.model.TransformDir(w2.planeN));
                    Set4(wu.planeWorld, pnw.x, pnw.y, pnw.z, 0);
                    Set4(wu.absorb, w2.absorb[0], w2.absorb[1], w2.absorb[2], w2.time);
                    Set4(wu.scatter, w2.scatter[0], w2.scatter[1], w2.scatter[2], w2.refraction);
                    Set4(wu.view, invW, invH, w2.detail, w2.reflection);
                    Set4(wu.camRight, view.m[0], view.m[4], view.m[8], 0);
                    Set4(wu.camUp, view.m[1], view.m[5], view.m[9], 0);
                    Set4(wu.surface, w2.surfaceOnly ? 1.0f : 0.0f, w2.surfMixBase, w2.surfMixFresnel, w2.surfEdgeFade);
                    Set4(wu.surface2, w2.surfIor, w2.surfRoughness, 0, 0);
                    Set4(wu.surfTint, w2.surfTint[0], w2.surfTint[1], w2.surfTint[2], 0);
                    Set4(wu.camFwd, -view.m[2], -view.m[6], -view.m[10], camera.orthographic ? 1.0f : 0.0f); // 직교면 시선 방향이 어디서나 같다
                    SDL_PushGPUFragmentUniformData(cmd, 0, &wu, sizeof(wu));
                    SDL_GPUBufferBinding vb{ md.gm->vb, 0 };
                    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                    SDL_GPUBufferBinding ib{ md.gm->ib, 0 };
                    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                    ObjectUniforms ou{};
                    std::memcpy(ou.mvp, (viewProj * md.model).m, sizeof(ou.mvp));
                    std::memcpy(ou.model, md.model.m, sizeof(ou.model));
                    std::memcpy(ou.normal, NormalMatrix(md.model).m, sizeof(ou.normal));
                    ou.bones[0] = 0;
                    ou.bones[1] = 1;
                    SDL_PushGPUVertexUniformData(cmd, 0, &ou, sizeof(ou));
                    for (const SubMesh& sm : mesh->submeshes) {
                        SDL_DrawGPUIndexedPrimitives(pass, sm.indexCount, 1, sm.indexStart, 0, 0);
                        ++m_stats.drawCalls;
                        m_stats.triangles += sm.indexCount / 3;
                    }
                }
                SDL_EndGPURenderPass(pass);
            }
        }
    }

    // ── 2.3) 물 합성 뒤: 스프라이트 → 물 밖 반투명 모델(먼 것부터) → 파티클. 불투명 깊이를 읽어 깊이 테스트만 한다 (물 부피는 깊이에 쓰지 않으므로 물 앞/뒤 구분은 불투명 면 기준).
    //    그릴 것이 없으면 패스를 열지 않는다 ──
    bool hasPost = (!m_spriteBatches.empty() && m_spriteBuffer) || ((m_particleAlphaCount || m_particleAddCount) && m_particleBuffer);
    for (size_t mi : s_translucent) hasPost = hasPost || !models[mi].inWater;
    if (splitWater && hasPost) {
        CE_PROFILE_SCOPE("렌더/반투명");
        SDL_GPUColorTargetInfo ct{};
        ct.texture = m_hdr;
        ct.load_op = SDL_GPU_LOADOP_LOAD;
        ct.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPUDepthStencilTargetInfo dt{};
        dt.texture = depthTex;
        dt.load_op = SDL_GPU_LOADOP_LOAD;
        dt.store_op = SDL_GPU_STOREOP_STORE; // 톤매핑 뒤 선 그리기에서 다시 쓴다
        dt.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, &dt);
        drawSprites(pass);
        drawTranslucentModels(pass, 2);
        drawParticles(pass);
        SDL_EndGPURenderPass(pass);
    }

    // ── 2.5) 블룸 ──
    const bool bloomOn = ws.bloomIntensity > 0.0f && !m_bloom.empty();
    if (bloomOn) RenderBloom(cmd, ws.bloomThreshold);

    if (m_ui) PrepareUI(cmd, world, width, height, options); // 업로드는 렌더 패스 밖에서

    // ── 3) 톤매핑 → 출력, 4) 격자·보조선 ──
    {
        SDL_GPUColorTargetInfo ct{};
        ct.texture = color;
        ct.load_op = SDL_GPU_LOADOP_DONT_CARE; // 전체 화면 삼각형이 모두 덮는다
        ct.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPUDepthStencilTargetInfo dt{};
        dt.texture = depthTex;
        dt.load_op = SDL_GPU_LOADOP_LOAD;
        dt.store_op = SDL_GPU_STOREOP_DONT_CARE;
        dt.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, &dt);
        SDL_BindGPUGraphicsPipeline(pass, m_tonemapPipeline);
        SDL_GPUTextureSamplerBinding post2[2] = { { m_hdr, m_linearClamp }, { bloomOn ? m_bloom[0] : m_white, m_linearClamp } };
        SDL_BindGPUFragmentSamplers(pass, 0, post2, 2);
        const float post[4] = { ws.exposure, bloomOn ? ws.bloomIntensity : 0.0f, ws.tonemapper == Tonemapper::None ? 1.0f : (ws.tonemapper == Tonemapper::AgX ? 2.0f : 0.0f), ws.agxLookContrast };
        SDL_PushGPUFragmentUniformData(cmd, 0, post, sizeof(post));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        ++m_stats.drawCalls;

        SDL_PushGPUVertexUniformData(cmd, 0, viewProj.m, sizeof(viewProj.m));
        if (options.drawGrid && m_gridVertexCount) {
            SDL_GPUBufferBinding vb{ m_gridBuffer, 0 };
            SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
            SDL_BindGPUGraphicsPipeline(pass, m_linePipeline);
            SDL_DrawGPUPrimitives(pass, m_gridVertexCount, 1, 0, 0);
        }
        // 그리는 순서: 보통 깊이 → 굵은 깊이 → 굵은 위 → 보통 위 (선택 외곽선 같은 보통 '위' 선이 항상 맨 마지막)
        const uint32_t nDepth = m_lineDepthCount, nOver = m_lineOverlayCount;
        if ((nDepth || nOver || m_thickDepthCount || m_thickOverlayCount) && m_lineBuffer) {
            SDL_GPUBufferBinding vb{ m_lineBuffer, 0 };
            SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
            if (nDepth) {
                SDL_BindGPUGraphicsPipeline(pass, m_linePipeline);
                SDL_DrawGPUPrimitives(pass, nDepth, 1, 0, 0);
            }
            if (m_thickDepthCount || m_thickOverlayCount) {
                const Mat4 identity = Mat4::Identity(); // 이미 NDC 로 펼친 정점
                SDL_PushGPUVertexUniformData(cmd, 0, identity.m, sizeof(identity.m));
                const uint32_t first = nDepth + nOver;
                if (m_thickDepthCount) {
                    SDL_BindGPUGraphicsPipeline(pass, m_thickLinePipeline);
                    SDL_DrawGPUPrimitives(pass, m_thickDepthCount, 1, first, 0);
                }
                if (m_thickOverlayCount) {
                    SDL_BindGPUGraphicsPipeline(pass, m_overlayThickPipeline);
                    SDL_DrawGPUPrimitives(pass, m_thickOverlayCount, 1, first + m_thickDepthCount, 0);
                }
                m_stats.drawCalls += (m_thickDepthCount ? 1u : 0u) + (m_thickOverlayCount ? 1u : 0u);
                SDL_PushGPUVertexUniformData(cmd, 0, viewProj.m, sizeof(viewProj.m)); // 뒤 그리기용으로 되돌린다
            }
            if (nOver) {
                SDL_BindGPUGraphicsPipeline(pass, m_overlayLinePipeline);
                SDL_DrawGPUPrimitives(pass, nOver, 1, nDepth, 0);
            }
        }
        if (m_ui) DrawUI(cmd, pass); // 게임 UI 는 맨 위
        SDL_EndGPURenderPass(pass);
    }
}

} // namespace ce

// ─── 텍스처·머티리얼 ────────────────────────────────────────────────────────

namespace ce {

SDL_GPUTexture* SceneRenderer::CreateSolidTexture(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = ti.height = 1;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    SDL_GPUTexture* t = SDL_CreateGPUTexture(m_gpu->Device(), &ti);
    if (!t) return nullptr;
    const uint8_t px[4] = { r, g, b, a };
    SDL_GPUTransferBufferCreateInfo tbi{ SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, 4, 0 };
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(m_gpu->Device(), &tbi);
    void* mapped = tb ? SDL_MapGPUTransferBuffer(m_gpu->Device(), tb, false) : nullptr;
    SDL_GPUCommandBuffer* cmd = mapped ? SDL_AcquireGPUCommandBuffer(m_gpu->Device()) : nullptr;
    if (!cmd) {
        if (mapped) SDL_UnmapGPUTransferBuffer(m_gpu->Device(), tb);
        if (tb) SDL_ReleaseGPUTransferBuffer(m_gpu->Device(), tb);
        SDL_ReleaseGPUTexture(m_gpu->Device(), t);
        return nullptr;
    }
    std::memcpy(mapped, px, 4);
    SDL_UnmapGPUTransferBuffer(m_gpu->Device(), tb);
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{ tb, 0, 1, 1 };
    SDL_GPUTextureRegion dst{};
    dst.texture = t;
    dst.w = dst.h = dst.d = 1;
    SDL_UploadToGPUTexture(cp, &src, &dst, false);
    SDL_EndGPUCopyPass(cp);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(m_gpu->Device(), tb);
    return t;
}

SDL_GPUTexture* SceneRenderer::GetTexture(const AssetRef& ref, SDL_GPUTexture* fallback)
{
    return GetTexture(AssetManager::Get<TextureAsset>(ref), fallback);
}

SDL_GPUTexture* SceneRenderer::GetTexture(const std::shared_ptr<TextureAsset>& tex, SDL_GPUTexture* fallback)
{
    if (!tex || !tex->width || !tex->height || tex->pixels.size() < static_cast<size_t>(tex->width) * tex->height * 4) return fallback;
    SDL_GPUDevice* d = m_gpu->Device();
    auto it = m_textures.find(tex.get());
    if (it != m_textures.end()) {
        GpuTexture& gt = it->second;
        if (!gt.source.expired() && gt.revision == tex->revision) return gt.texture;
        // 동영상 프레임: 같은 크기면 텍스처·업로드 버퍼를 그대로 두고 픽셀만 올린다 (매 프레임 생성·밉 생성 없음)
        if (tex->dynamic && !gt.source.expired() && gt.width == tex->width && gt.height == tex->height && gt.upload) {
            const Uint32 bytes = tex->width * tex->height * 4;
            void* mapped = SDL_MapGPUTransferBuffer(d, gt.upload, true);
            SDL_GPUCommandBuffer* cmd = mapped ? SDL_AcquireGPUCommandBuffer(d) : nullptr;
            if (!cmd) {
                if (mapped) SDL_UnmapGPUTransferBuffer(d, gt.upload);
                return gt.texture; // 이번 프레임은 이전 내용
            }
            std::memcpy(mapped, tex->pixels.data(), bytes);
            SDL_UnmapGPUTransferBuffer(d, gt.upload);
            SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureTransferInfo src{ gt.upload, 0, tex->width, tex->height };
            SDL_GPUTextureRegion dst{};
            dst.texture = gt.texture;
            dst.w = tex->width;
            dst.h = tex->height;
            dst.d = 1;
            SDL_UploadToGPUTexture(cp, &src, &dst, true);
            SDL_EndGPUCopyPass(cp);
            SDL_SubmitGPUCommandBuffer(cmd);
            gt.revision = tex->revision;
            return gt.texture;
        }
        SDL_ReleaseGPUTexture(d, gt.texture);
        if (gt.upload) SDL_ReleaseGPUTransferBuffer(d, gt.upload);
        m_textures.erase(it);
    }
    uint32_t levels = 1;
    // 밉 단계는 짧은 변 기준: SDL 3.4.22 D3D12 BeginRenderPass 가 밉 크기를 (크기 >> 단계)로 계산하며 1 로 올리지 않아
    // 128x16 같은 긴 텍스처의 작은 밉은 가위 사각형이 0 이 되어 아무것도 그려지지 않는다 (#695 경고 + 쓰레기 밉)
    if (tex->generateMips && !tex->dynamic)
        for (uint32_t s = std::min(tex->width, tex->height); s > 1; s >>= 1) ++levels;
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = tex->srgb ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | (levels > 1 ? SDL_GPU_TEXTUREUSAGE_COLOR_TARGET : 0);
    ti.width = tex->width;
    ti.height = tex->height;
    ti.layer_count_or_depth = 1;
    ti.num_levels = levels;
    SDL_GPUTexture* t = SDL_CreateGPUTexture(d, &ti);
    if (!t) return fallback;
    const Uint32 bytes = tex->width * tex->height * 4;
    SDL_GPUTransferBufferCreateInfo tbi{ SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, bytes, 0 };
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(d, &tbi);
    void* mapped = tb ? SDL_MapGPUTransferBuffer(d, tb, false) : nullptr;
    SDL_GPUCommandBuffer* cmd = mapped ? SDL_AcquireGPUCommandBuffer(d) : nullptr;
    if (!cmd) { // 메모리 부족 등 — 이번 프레임은 대체 텍스처로 그린다
        if (mapped) SDL_UnmapGPUTransferBuffer(d, tb);
        if (tb) SDL_ReleaseGPUTransferBuffer(d, tb);
        SDL_ReleaseGPUTexture(d, t);
        return fallback;
    }
    std::memcpy(mapped, tex->pixels.data(), bytes);
    SDL_UnmapGPUTransferBuffer(d, tb);
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{ tb, 0, tex->width, tex->height };
    SDL_GPUTextureRegion dst{};
    dst.texture = t;
    dst.w = tex->width;
    dst.h = tex->height;
    dst.d = 1;
    SDL_UploadToGPUTexture(cp, &src, &dst, false);
    SDL_EndGPUCopyPass(cp);
    if (levels > 1) SDL_GenerateMipmapsForGPUTexture(cmd, t);
    SDL_SubmitGPUCommandBuffer(cmd);
    GpuTexture gt{ tex, t, tex->revision, tex->width, tex->height, nullptr };
    if (tex->dynamic) gt.upload = tb; // 다음 프레임 업로드에 재사용
    else SDL_ReleaseGPUTransferBuffer(d, tb);
    m_textures[tex.get()] = gt;
    return t;
}

SceneRenderer::MaterialBinding SceneRenderer::ResolveMaterial(const MaterialAsset* mat, const Color& color, float metallic, float roughness,
                                                              const Color& emissive, float emissiveIntensity)
{
    MaterialBinding mb{};
    float* u = mb.uniforms; // baseColor[4] params[4] emissive[4] uv[4] — mesh.frag.hlsl 의 Material 순서
    mb.textures[0] = mb.textures[2] = mb.textures[3] = m_white;
    mb.textures[1] = m_flatNormal;
    if (!mat) {
        LinearColor(color, 1.0f, u + 0);
        Set4(u + 4, metallic, roughness, 1.0f, 0.0f);
        LinearColor(emissive, emissiveIntensity, u + 8);
        Set4(u + 12, 1, 1, 0, 0);
        return mb;
    }
    LinearColor(mat->baseColor, 1.0f, u + 0);
    Set4(u + 4, mat->metallic, mat->roughness, mat->normalStrength, mat->unlit ? 1.0f : 0.0f);
    LinearColor(mat->emissive, mat->emissiveIntensity, u + 8);
    mb.textures[0] = GetTexture(mat->baseColorMap, m_white);
    mb.textures[1] = GetTexture(mat->normalMap, m_flatNormal);
    mb.textures[2] = GetTexture(mat->ormMap, m_white);
    mb.textures[3] = GetTexture(mat->emissiveMap, m_white);
    // 발광 맵만 있고 색이 검정이면 맵 색 그대로 빛나도록
    if (mat->emissiveMap.IsSet() && mat->emissive.r + mat->emissive.g + mat->emissive.b <= 0.0f)
        Set4(u + 8, mat->emissiveIntensity, mat->emissiveIntensity, mat->emissiveIntensity, 1);
    Set4(u + 12, mat->tiling.x, mat->tiling.y, mat->normalGreenDown ? 1.0f : 0.0f, mb.textures[1] != m_flatNormal ? 1.0f : 0.0f);
    return mb;
}

} // namespace ce
