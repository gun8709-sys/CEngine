#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "ce/Camera.h"
#include "ce/DebugDraw.h"

namespace ce {

class GpuContext;
class World;
class MeshAsset;
class ModelRenderer;
class TextureAsset;
class MaterialAsset;
struct AssetRef;

struct RenderOptions
{
    bool               useWorldBackground = true;      // false 면 하늘 대신 clearColor (PIP 투명 배경 등)
    SDL_FColor         clearColor = { 0, 0, 0, 0 };
    bool               drawGrid = false;               // 에디터 바닥 격자
    const DebugLines*  lines = nullptr;                // 보조선 (기즈모 아이콘, 선택 외곽선)
    bool               drawUI = true;                  // 게임 UI (캔버스) 를 맨 위에
    uint64_t           uiHighlightId = 0;              // 이 오브젝트의 UI 영역 외곽선 (에디터 선택 표시)
};

// 렌더 통계 (에디터 표시·최적화 단계용)
struct RenderStats
{
    uint32_t drawCalls = 0;
    uint32_t shadowCasters = 0;
    uint32_t triangles = 0;
    uint32_t particles = 0;
    uint32_t pointLights = 0;
    uint32_t objects = 0;        // 그릴 후보 (메시·모델)
    uint32_t culled = 0;         // 절두체 밖이라 건너뛴 것
    uint32_t shadowCulled = 0;   // 그림자 범위 밖이라 건너뛴 것
    uint32_t lodSwitches = 0;    // LOD 1 이상으로 그린 모델
    uint32_t sprites = 0;        // 2D 스프라이트
};

// 월드를 그린다 (UE 씬 렌더러 대응). 패스 구성:
//   1) 그림자: 첫 번째 방향광 섀도맵 (카메라 주변 shadowDistance 범위, 텍셀 스냅)
//   2) HDR(RGBA16F): 절차적 하늘 → PBR 메시·스키닝 모델 → 파티클
//   3) 톤매핑(ACES·노출·감마) → 출력 색 타깃
//   4) 출력 타깃 위에 격자·보조선 (같은 깊이 버퍼로 가림 처리, 톤매핑 영향 없음)
// 에디터 Viewport(오프스크린), 독립 실행 게임(스왑체인), PIP(오프스크린→레이어드 창)가 같은 렌더러를 쓴다.
class SceneRenderer
{
public:
    // outputFormat = 최종 출력 색 포맷(오프스크린 텍스처 또는 스왑체인)
    bool Init(GpuContext& gpu, SDL_GPUTextureFormat outputFormat);
    void Shutdown();

    SDL_GPUTextureFormat DepthFormat() const { return m_depthFormat; }
    // 이 렌더러와 맞는 깊이 텍스처 생성 (호출자가 해제)
    SDL_GPUTexture* CreateDepthTexture(uint32_t width, uint32_t height) const;

    // color(출력)·depth 는 width x height. depth 는 반드시 CreateDepthTexture 로 만든 것 (물 패스가 깊이를 샘플하므로 샘플러 용도가 필요).
    // 보조선·파티클 업로드와 그림자 패스까지 같은 커맨드 버퍼에 기록
    void Render(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* color, SDL_GPUTexture* depth, uint32_t width, uint32_t height,
                const World& world, const Camera& camera, const RenderOptions& options = {});

    const RenderStats& Stats() const { return m_stats; }

private:
    struct GpuMesh
    {
        std::weak_ptr<MeshAsset> source;
        SDL_GPUBuffer*           vb = nullptr;
        SDL_GPUBuffer*           ib = nullptr;
        uint32_t                 revision = 0; // MeshAsset::revision (바뀌면 다시 올린다)
        // 코드가 매 프레임 바꾸는 메시 (revision > 0): 버퍼를 다시 만들지 않고 프레임 커맨드 버퍼로 제자리 업로드
        SDL_GPUTransferBuffer*   vbUpload = nullptr;
        SDL_GPUTransferBuffer*   ibUpload = nullptr;
        uint32_t                 vbCap = 0, ibCap = 0; // 원소 수
    };
    void ReleaseGpuMesh(GpuMesh& gm);
    struct MeshRange { uint32_t first = 0, count = 0; };

    SDL_GPUGraphicsPipeline* CreatePipeline(const char* vs, const char* fs, uint32_t vsUniforms, uint32_t fsSamplers, uint32_t fsUniforms,
                                            const SDL_GPUVertexInputState& input, SDL_GPUPrimitiveType prim, SDL_GPUTextureFormat colorFormat,
                                            bool hasColor, bool depthTest, bool depthWrite, int blend /*0 없음 1 알파 2 더하기*/,
                                            bool depthBias = false, bool hasDepthTarget = true, uint32_t vsStorageBuffers = 0,
                                            float pullDepthBias = 0.0f /* 음수 = 카메라 쪽으로 당김 (깊이 단위) */);
    void UploadLines(SDL_GPUCommandBuffer* cmd, const DebugLines& lines, const Mat4& viewProj, uint32_t width, uint32_t height);
    GpuMesh* GetGpuMesh(const std::shared_ptr<MeshAsset>& mesh);
    void PruneExpiredCaches();
    void BuildAndUploadParticles(SDL_GPUCommandBuffer* cmd, const World& world, const Camera& camera);
    void BuildAndUploadSprites(SDL_GPUCommandBuffer* cmd, const World& world, const Camera& camera);
    bool EnsureHdrTarget(uint32_t width, uint32_t height);
    void RenderBloom(SDL_GPUCommandBuffer* cmd, float threshold);
    SDL_GPUTexture* GetTexture(const AssetRef& ref, SDL_GPUTexture* fallback);
    // 런타임 텍스처 (동영상 프레임 등). tex->dynamic 이면 크기가 같은 동안 GPU 텍스처를 두고 내용만 올린다
    SDL_GPUTexture* GetTexture(const std::shared_ptr<TextureAsset>& tex, SDL_GPUTexture* fallback);
    SDL_GPUTexture* CreateSolidTexture(uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    // 게임 UI (SceneRendererUI.cpp)
    struct UIResources;
    bool InitUI();
    void ShutdownUI();
    void PrepareUI(SDL_GPUCommandBuffer* cmd, const World& world, uint32_t width, uint32_t height, const RenderOptions& options);
    void DrawUI(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass);
    // 머티리얼 → 유니폼 + 텍스처 4장 (베이스·노멀·ORM·발광). mat 이 없으면 단색 값 사용
    struct MaterialBinding
    {
        float           uniforms[16];
        SDL_GPUTexture* textures[4];
    };
    MaterialBinding ResolveMaterial(const MaterialAsset* mat, const Color& color, float metallic, float roughness, const Color& emissive,
                                    float emissiveIntensity);

    GpuContext*              m_gpu = nullptr;
    SDL_GPUTextureFormat     m_outputFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUTextureFormat     m_hdrFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    SDL_GPUTextureFormat     m_depthFormat = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    SDL_GPUTextureFormat     m_shadowFormat = SDL_GPU_TEXTUREFORMAT_D16_UNORM;

    // 파이프라인
    SDL_GPUGraphicsPipeline* m_skinnedPipeline = nullptr;  // FBX 모델 PBR (HDR)
    SDL_GPUGraphicsPipeline* m_skinnedAlpha = nullptr;     // 반투명 모델 (알파 합성, 깊이 쓰기 없음)
    SDL_GPUGraphicsPipeline* m_shadowSkinned = nullptr;
    SDL_GPUGraphicsPipeline* m_skyPipeline = nullptr;      // 하늘 (HDR)
    SDL_GPUGraphicsPipeline* m_tonemapPipeline = nullptr;  // HDR → 출력
    SDL_GPUGraphicsPipeline* m_linePipeline = nullptr;     // 출력, 깊이 테스트
    SDL_GPUGraphicsPipeline* m_overlayLinePipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_thickLinePipeline = nullptr;   // 굵은 선 (NDC 삼각형), 깊이 테스트
    SDL_GPUGraphicsPipeline* m_overlayThickPipeline = nullptr;
    SDL_GPUGraphicsPipeline* m_particleAlpha = nullptr;    // HDR
    SDL_GPUGraphicsPipeline* m_particleAdd = nullptr;
    SDL_GPUGraphicsPipeline* m_bloomDown = nullptr;     // 블룸 (HDR, 깊이 없음)
    SDL_GPUGraphicsPipeline* m_bloomUp = nullptr;
    SDL_GPUGraphicsPipeline* m_waterPipeline = nullptr;   // 물 부피 겉껍질 (HDR, 깊이 버퍼 없이 셰이더에서 깊이 비교, 블렌드 없음)
    SDL_GPUGraphicsPipeline* m_causticPipeline = nullptr; // 물 속 코스틱 (화면 전체, 곱하기 합성)
    SDL_GPUTexture*          m_sceneCopy = nullptr;       // 물 그리기 직전 HDR 복사본 (굴절·뒤 장면)
    bool                     m_depthSampleable = false;   // CreateDepthTexture 의 깊이 텍스처가 샘플러 용도를 가졌나 (장치·형식 전역 속성 — 텍스처 포인터를 기억하지 않는다)
    SDL_GPUGraphicsPipeline* m_meshInst = nullptr;      // 기본 도형 인스턴싱 (HDR)
    SDL_GPUGraphicsPipeline* m_shadowInst = nullptr;    // 기본 도형 인스턴싱 그림자
    // 2D 스프라이트 (HDR, 조명 없음). 텍스처·합성·필터가 같은 연속 구간을 한 번에 그린다
    SDL_GPUGraphicsPipeline* m_spriteAlpha = nullptr;
    SDL_GPUGraphicsPipeline* m_spriteAdd = nullptr;
    SDL_GPUBuffer*           m_spriteBuffer = nullptr;
    SDL_GPUTransferBuffer*   m_spriteTransfer = nullptr;
    uint32_t                 m_spriteCapacity = 0;
    struct SpriteBatch
    {
        SDL_GPUTexture* texture;
        SDL_GPUSampler* sampler;
        bool            additive;
        uint32_t        first, count; // 정점
    };
    std::vector<SpriteBatch> m_spriteBatches;
    SDL_GPUSampler*          m_pointClamp = nullptr;  // 픽셀 아트 스프라이트
    SDL_GPUSampler*          m_pointRepeat = nullptr; // 픽셀 아트 타일 반복 스프라이트
    SDL_GPUBuffer*           m_instanceBuffer = nullptr; // 인스턴스 데이터 (정점 스토리지 버퍼)
    SDL_GPUTransferBuffer*   m_instanceTransfer = nullptr;
    uint32_t                 m_instanceCapacity = 0;
    SDL_GPUBuffer*           m_boneBuffer = nullptr;     // 스키닝 뼈 행렬 (정점 스토리지 버퍼, 0번 = 단위 행렬)
    SDL_GPUTransferBuffer*   m_boneTransfer = nullptr;
    uint32_t                 m_boneCapacity = 0;

    // 정적 버퍼
    SDL_GPUBuffer*           m_meshBuffer = nullptr;
    MeshRange                m_shapes[4];
    SDL_GPUBuffer*           m_gridBuffer = nullptr;
    uint32_t                 m_gridVertexCount = 0;

    // 프레임마다 다시 채우는 버퍼
    SDL_GPUBuffer*           m_lineBuffer = nullptr;
    SDL_GPUTransferBuffer*   m_lineTransfer = nullptr;
    uint32_t                 m_lineCapacity = 0;
    uint32_t                 m_thickDepthCount = 0;   // 굵은 선 정점 수 (보통 선 뒤에 이어 붙음)
    uint32_t                 m_thickOverlayCount = 0;
    uint32_t                 m_lineDepthCount = 0;    // 보통 선 정점 수 (깊이 / 위)
    uint32_t                 m_lineOverlayCount = 0;
    std::vector<LineVertex>  m_lineScratch;           // 업로드용 임시 (프레임마다 재사용)
    std::vector<LineVertex>  m_thickScratch;
    SDL_GPUBuffer*           m_particleBuffer = nullptr;
    SDL_GPUTransferBuffer*   m_particleTransfer = nullptr;
    uint32_t                 m_particleCapacity = 0;
    uint32_t                 m_particleAlphaCount = 0;
    uint32_t                 m_particleAddCount = 0;

    // 렌더 타깃·샘플러
    SDL_GPUTexture*          m_hdr = nullptr;
    std::vector<SDL_GPUTexture*> m_bloom;             // 1/2, 1/4 ... 해상도 단계별 텍스처
    std::vector<std::pair<uint32_t, uint32_t>> m_bloomSize;
    uint32_t                 m_hdrW = 0, m_hdrH = 0;
    SDL_GPUTexture*          m_shadowMap = nullptr;
    uint32_t                 m_shadowSize = 2048;
    SDL_GPUSampler*          m_linearClamp = nullptr;
    SDL_GPUSampler*          m_shadowSampler = nullptr;

    std::unordered_map<const MeshAsset*, GpuMesh> m_meshes; // 애셋별 GPU 버퍼 캐시
    SDL_GPUCommandBuffer*    m_frameCmd = nullptr;          // Render 중인 커맨드 버퍼 (런타임 메시 제자리 업로드용)
    struct GpuTexture
    {
        std::weak_ptr<TextureAsset> source;
        SDL_GPUTexture*             texture = nullptr;
        uint32_t                    revision = 0;
        uint32_t                    width = 0, height = 0;
        SDL_GPUTransferBuffer*      upload = nullptr; // dynamic 텍스처 업로드용 (계속 재사용)
    };
    std::unordered_map<const TextureAsset*, GpuTexture> m_textures;
    SDL_GPUTexture*          m_white = nullptr;      // 맵이 없을 때 (베이스·ORM·발광)
    SDL_GPUTexture*          m_flatNormal = nullptr;
    SDL_GPUSampler*          m_linearRepeat = nullptr; // 머티리얼 텍스처 (밉맵·이방성)
    RenderStats              m_stats;
    size_t                   m_lastPrimCount = 0;
    UIResources*             m_ui = nullptr;
    uint32_t                 m_pruneCounter = 0;   // 해제된 애셋 캐시 정리 주기
};

} // namespace ce
