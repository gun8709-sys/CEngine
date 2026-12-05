// 게임 UI 그리기 (SceneRenderer 의 일부). 톤매핑이 끝난 출력 위에 캔버스를 그린다.
// 모든 사각형·글자를 정점 버퍼 하나에 모으고, 텍스처가 바뀔 때만 드로콜을 나눈다.
#include "ce/SceneRenderer.h"
#include "ce/Asset.h"
#include "ce/BodyTracking.h"
#include "ce/Font.h"
#include "ce/GpuContext.h"
#include "ce/Log.h"
#include "ce/Profiler.h"
#include "ce/UI.h"
#include "ce/Video.h"
#include "ce/World.h"
#include "GpuUpload.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ce {

namespace {
struct UIVertex
{
    float x, y, u, v;       // 픽셀 위치, UV
    float r, g, b, a;       // 색 (감마 공간)
    float lx, ly, hw, hh;   // 사각형 중심 기준 위치, 반폭·반높이 (둥근 모서리 SDF)
    float radius, mode;     // 모서리 반경(px), 0 단색/선형 1 글자 2 sRGB 텍스처
};
} // namespace

struct SceneRenderer::UIResources
{
    Font                     font;
    bool                     fontTried = false;
    SDL_GPUTexture*          atlas = nullptr;
    SDL_GPUTransferBuffer*   atlasTransfer = nullptr;
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    SDL_GPUBuffer*           vb = nullptr;
    SDL_GPUTransferBuffer*   vtb = nullptr;
    uint32_t                 vcap = 0;
    struct Draw { SDL_GPUTexture* tex; uint32_t first, count; };
    std::vector<UIVertex>    verts;
    std::vector<Draw>        draws;
    std::vector<UINode>      nodes;
    std::vector<TextQuad>    quads;
    float                    screen[4] = {};
};

bool SceneRenderer::InitUI()
{
    m_ui = new UIResources();
    SDL_GPUVertexBufferDescription vb{ 0, sizeof(UIVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0 };
    SDL_GPUVertexAttribute attrs[4] = { { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(UIVertex, x) },
                                        { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(UIVertex, r) },
                                        { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(UIVertex, lx) },
                                        { 3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(UIVertex, radius) } };
    const SDL_GPUVertexInputState input{ &vb, 1, attrs, 4 };
    m_ui->pipeline = CreatePipeline("ui.vert", "ui.frag", 1, 1, 0, input, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST, m_outputFormat, true, false, false, 1);

    SDL_GPUDevice* d = m_gpu->Device();
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = ti.height = Font::kAtlasSize;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    m_ui->atlas = SDL_CreateGPUTexture(d, &ti);
    SDL_GPUTransferBufferCreateInfo tbi{ SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, static_cast<Uint32>(Font::kAtlasSize * Font::kAtlasSize), 0 };
    m_ui->atlasTransfer = SDL_CreateGPUTransferBuffer(d, &tbi);
    if (m_ui->pipeline && m_ui->atlas && m_ui->atlasTransfer) return true;
    ShutdownUI(); // 일부만 만들어진 채 남으면 null 아틀라스를 바인딩하게 된다 (D3D12 크래시)
    return false;
}

void SceneRenderer::ShutdownUI()
{
    if (!m_ui) return;
    SDL_GPUDevice* d = m_gpu->Device();
    if (m_ui->pipeline) SDL_ReleaseGPUGraphicsPipeline(d, m_ui->pipeline);
    if (m_ui->atlas) SDL_ReleaseGPUTexture(d, m_ui->atlas);
    if (m_ui->atlasTransfer) SDL_ReleaseGPUTransferBuffer(d, m_ui->atlasTransfer);
    if (m_ui->vb) SDL_ReleaseGPUBuffer(d, m_ui->vb);
    if (m_ui->vtb) SDL_ReleaseGPUTransferBuffer(d, m_ui->vtb);
    delete m_ui;
    m_ui = nullptr;
}

void SceneRenderer::PrepareUI(SDL_GPUCommandBuffer* cmd, const World& world, uint32_t width, uint32_t height, const RenderOptions& options)
{
    UIResources& ui = *m_ui;
    ui.verts.clear();
    ui.draws.clear();
    if (!options.drawUI || !ui.pipeline) return;
    CE_PROFILE_SCOPE("렌더/UI");
    UISystem::Layout(world, static_cast<float>(width), static_cast<float>(height), ui.nodes);
    if (ui.nodes.empty()) return;
    if (!ui.fontTried) {
        ui.fontTried = true;
        if (!ui.font.LoadDefault()) CE_LOGW(UI, "UI 기본 글꼴을 찾지 못해 글자를 그리지 않습니다 (fonts/NotoSansKR-Regular.otf)");
    }
    ui.screen[0] = static_cast<float>(width);
    ui.screen[1] = static_cast<float>(height);

    // 사각형 하나 = 삼각형 2개. (x0,y0)-(x1,y1) 픽셀, UV, SDF 영역(rect) 은 둥근 모서리 기준 사각형
    auto quad = [&](SDL_GPUTexture* tex, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, const Color& c, float radius,
                    float mode, float rx0, float ry0, float rx1, float ry1) {
        if (x1 <= x0 || y1 <= y0 || c.a <= 0.0f) return;
        if (ui.draws.empty() || ui.draws.back().tex != tex) ui.draws.push_back({ tex, static_cast<uint32_t>(ui.verts.size()), 0 });
        const float cx = (rx0 + rx1) * 0.5f, cy = (ry0 + ry1) * 0.5f, hw = (rx1 - rx0) * 0.5f, hh = (ry1 - ry0) * 0.5f;
        auto vtx = [&](float x, float y, float u, float v) {
            ui.verts.push_back({ x, y, u, v, c.r, c.g, c.b, c.a, x - cx, y - cy, hw, hh, radius, mode });
        };
        vtx(x0, y0, u0, v0); vtx(x1, y0, u1, v0); vtx(x1, y1, u1, v1);
        vtx(x0, y0, u0, v0); vtx(x1, y1, u1, v1); vtx(x0, y1, u0, v1);
        ui.draws.back().count += 6;
    };
    auto box = [&](const UINode& n, float x0, float y0, float x1, float y1, const Color& c, float radiusUnits, SDL_GPUTexture* tex = nullptr, float mode = 0) {
        quad(tex ? tex : m_white, x0, y0, x1, y1, 0, 0, 1, 1, c, radiusUnits * n.scale, mode, x0, y0, x1, y1);
    };

    // 배치 도중 글꼴 아틀라스가 가득 차 비워지면 앞서 넣은 글자 UV 가 무효 — 그 프레임은 한 번 처음부터 다시 만든다
    for (int attempt = 0; attempt < 2; ++attempt) {
    const uint32_t fontGen = ui.font.Generation();
    if (attempt) {
        ui.verts.clear();
        ui.draws.clear();
    }
    for (const UINode& n : ui.nodes) {
        const GameObject& o = *n.obj;
        if (const UIImage* img = o.GetComponent<UIImage>(); img && img->enabled) {
            SDL_GPUTexture* tex = m_white;
            Color tint = img->color;
            float mode = 0;
            const SpriteSlice* sl = nullptr;
            std::shared_ptr<TextureAsset> ta;
            const VideoPlayer* vp = o.GetComponent<VideoPlayer>();
            const BodyTracker* body = o.GetComponent<BodyTracker>();
            if (body && body->enabled && body->showPreview && body->HasPreview()) { // 몸 추적 미리보기 (영상 + 골격)
                tex = GetTexture(body->Preview(), m_white);
                if (tex != m_white) {
                    mode = 2;
                    tint = Color{ 1, 1, 1, 1 };
                }
            } else             if (vp && vp->enabled && vp->HasFrame() && vp->DrawsOnUI()) { // 동영상 프레임 (컷신·UI 영상)
                tex = GetTexture(vp->Frame(), m_white);
                if (tex != m_white) {
                    mode = 2;
                    tint = Color{ 1, 1, 1, 1 }; // 동영상은 패널 색으로 물들이지 않는다
                }
            } else if (img->runtimeTexture) { // 코드가 만든 텍스처 (썸네일 등): 영역 전체에 늘여 그린다. 알베도(sRGB) 취급
                tex = GetTexture(img->runtimeTexture, m_white);
                if (tex != m_white && img->runtimeTexture->srgb) mode = 2;
            } else if (img->texture.IsSet()) {
                tex = GetTexture(img->texture, m_white);
                ta = AssetManager::Get<TextureAsset>(img->texture);
                if (ta && ta->srgb && tex != m_white) mode = 2;
                if (ta && tex != m_white && !ta->slices.empty()) {
                    const int si = img->sprite.empty() ? 0 : ta->FindSlice(img->sprite);
                    if (si >= 0) sl = &ta->slices[static_cast<size_t>(si)];
                }
            }
            if (!sl) {
                box(n, n.x0, n.y0, n.x1, n.y1, tint, img->cornerRadius, tex, mode);
            } else {
                // 슬라이스 UV (UI 는 y 아래 방향 = 텍스처 v 방향과 같다)
                const float W = static_cast<float>(ta->width), H = static_cast<float>(ta->height);
                const float radius = img->cornerRadius * n.scale;
                if (!img->sliced || !sl->HasBorder()) {
                    quad(tex, n.x0, n.y0, n.x1, n.y1, sl->x / W, sl->y / H, (sl->x + sl->w) / W, (sl->y + sl->h) / H, img->color, radius, mode,
                         n.x0, n.y0, n.x1, n.y1);
                } else {
                    const float k = std::max(img->borderScale, 0.0f) * n.scale;
                    float bl = sl->borderL * k, br = sl->borderR * k, bt = sl->borderT * k, bb = sl->borderB * k;
                    const float w = n.x1 - n.x0, h = n.y1 - n.y0;
                    if (bl + br > w && bl + br > 0.0f) { const float s = w / (bl + br); bl *= s; br *= s; }
                    if (bt + bb > h && bt + bb > 0.0f) { const float s = h / (bt + bb); bt *= s; bb *= s; }
                    const float xs[4] = { n.x0, n.x0 + bl, n.x1 - br, n.x1 };
                    const float ys[4] = { n.y0, n.y0 + bt, n.y1 - bb, n.y1 };
                    const float us[4] = { sl->x / W, (sl->x + sl->borderL) / W, (sl->x + sl->w - sl->borderR) / W, (sl->x + sl->w) / W };
                    const float vs[4] = { sl->y / H, (sl->y + sl->borderT) / H, (sl->y + sl->h - sl->borderB) / H, (sl->y + sl->h) / H };
                    for (int j = 0; j < 3; ++j)
                        for (int i = 0; i < 3; ++i)
                            quad(tex, xs[i], ys[j], xs[i + 1], ys[j + 1], us[i], vs[j], us[i + 1], vs[j + 1], img->color, radius, mode, n.x0, n.y0, n.x1, n.y1);
                }
            }
        }
        if (const UIButton* b = o.GetComponent<UIButton>(); b && b->enabled) box(n, n.x0, n.y0, n.x1, n.y1, b->CurrentColor(), b->cornerRadius);
        if (const UIProgressBar* pb = o.GetComponent<UIProgressBar>(); pb && pb->enabled) {
            box(n, n.x0, n.y0, n.x1, n.y1, pb->backColor, pb->cornerRadius);
            const float pad = pb->padding * n.scale, v = std::clamp(pb->value, 0.0f, 1.0f);
            float x0 = n.x0 + pad, y0 = n.y0 + pad, x1 = n.x1 - pad, y1 = n.y1 - pad;
            switch (pb->direction) {
            case UIFillDirection::LeftToRight: x1 = x0 + (x1 - x0) * v; break;
            case UIFillDirection::RightToLeft: x0 = x1 - (x1 - x0) * v; break;
            case UIFillDirection::BottomToTop: y0 = y1 - (y1 - y0) * v; break;
            case UIFillDirection::TopToBottom: y1 = y0 + (y1 - y0) * v; break;
            }
            box(n, x0, y0, x1, y1, pb->fillColor, std::max(pb->cornerRadius - pb->padding, 0.0f));
        }
        if (const UIText* t = o.GetComponent<UIText>(); t && t->enabled && !t->text.empty() && ui.font.IsLoaded()) {
            const int px = std::max(1, static_cast<int>(std::lround(t->fontSize * n.scale)));
            ui.quads.clear();
            LayoutText(ui.font, t->text, px, t->lineSpacing, t->wrap, n.x1 - n.x0, n.y1 - n.y0, static_cast<int>(t->alignH), static_cast<int>(t->alignV),
                       ui.quads);
            const float ox = std::round(n.x0), oy = std::round(n.y0);
            for (const TextQuad& q : ui.quads)
                quad(ui.atlas, ox + q.x0, oy + q.y0, ox + q.x1, oy + q.y1, q.u0, q.v0, q.u1, q.v1, t->color, 0.0f, 1.0f, 0, 0, 0, 0);
        }
        if (options.uiHighlightId && o.Id() == options.uiHighlightId) { // 에디터 선택 외곽선
            const Color hl{ 1.0f, 0.62f, 0.1f, 1.0f };
            const float w = 2.0f;
            box(n, n.x0, n.y0, n.x1, n.y0 + w, hl, 0);
            box(n, n.x0, n.y1 - w, n.x1, n.y1, hl, 0);
            box(n, n.x0, n.y0, n.x0 + w, n.y1, hl, 0);
            box(n, n.x1 - w, n.y0, n.x1, n.y1, hl, 0);
        }
    }
    if (ui.font.Generation() == fontGen) break;
    }
    if (ui.verts.empty()) return;

    SDL_GPUDevice* d = m_gpu->Device();
    // 새로 래스터화된 글자 행만 아틀라스에 올린다
    int y0, y1;
    if (ui.font.DirtyRows(y0, y1)) {
        const Uint32 offset = static_cast<Uint32>(y0) * Font::kAtlasSize, bytes = static_cast<Uint32>(y1 - y0) * Font::kAtlasSize;
        if (auto* dst = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(d, ui.atlasTransfer, true))) {
            std::memcpy(dst + offset, ui.font.Pixels() + offset, bytes);
            SDL_UnmapGPUTransferBuffer(d, ui.atlasTransfer);
            SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureTransferInfo src{ ui.atlasTransfer, offset, Font::kAtlasSize, static_cast<Uint32>(y1 - y0) };
            SDL_GPUTextureRegion dstRegion{};
            dstRegion.texture = ui.atlas;
            dstRegion.y = static_cast<Uint32>(y0);
            dstRegion.w = Font::kAtlasSize;
            dstRegion.h = static_cast<Uint32>(y1 - y0);
            dstRegion.d = 1;
            SDL_UploadToGPUTexture(cp, &src, &dstRegion, false);
            SDL_EndGPUCopyPass(cp);
            ui.font.ClearDirty();
        }
    }
    const uint32_t n = static_cast<uint32_t>(ui.verts.size());
    if (void* dst = MapDynamic(d, ui.vb, ui.vtb, ui.vcap, n, sizeof(UIVertex), SDL_GPU_BUFFERUSAGE_VERTEX)) {
        std::memcpy(dst, ui.verts.data(), n * sizeof(UIVertex));
        UnmapAndUpload(d, cmd, ui.vb, ui.vtb, n * static_cast<uint32_t>(sizeof(UIVertex)));
    } else {
        ui.draws.clear();
    }
}

void SceneRenderer::DrawUI(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass)
{
    UIResources& ui = *m_ui;
    if (ui.draws.empty()) return;
    SDL_BindGPUGraphicsPipeline(pass, ui.pipeline);
    SDL_PushGPUVertexUniformData(cmd, 0, ui.screen, sizeof(ui.screen));
    SDL_GPUBufferBinding vb{ ui.vb, 0 };
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    for (const auto& dr : ui.draws) {
        SDL_GPUTextureSamplerBinding tb{ dr.tex, m_linearClamp };
        SDL_BindGPUFragmentSamplers(pass, 0, &tb, 1);
        SDL_DrawGPUPrimitives(pass, dr.count, 1, dr.first, 0);
        ++m_stats.drawCalls;
    }
}

} // namespace ce
