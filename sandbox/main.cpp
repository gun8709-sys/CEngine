// SDL3 메인 콜백 방식: iOS/Android 에서도 같은 진입 구조로 동작한다.
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <cmath>

#include "ce/GpuContext.h"
#include "ce/Log.h"

namespace {

struct Vertex { float x, y, z; float r, g, b, a; };

struct AppState
{
    SDL_Window*              window = nullptr;
    ce::GpuContext           gpu;
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    SDL_GPUBuffer*           vertexBuffer = nullptr;
    Uint64                   startTicks = 0;
    Uint64                   frameCount = 0;
    Uint64                   maxFrames = 0;   // --frames N : N 프레임 후 자동 종료(자동 테스트용)
};

// Z축 회전 + 종횡비 보정. HLSL cbuffer 기본 column_major + mul(M, v) 기준 메모리 배치
void MakeTransform(float angle, float aspect, float out[16])
{
    const float c = std::cos(angle), s = std::sin(angle);
    const float sx = aspect > 1.0f ? 1.0f / aspect : 1.0f;
    const float sy = aspect > 1.0f ? 1.0f : aspect;
    const float m[16] = {
        c * sx, s * sy, 0, 0,
       -s * sx, c * sy, 0, 0,
        0,      0,      1, 0,
        0,      0,      0, 1,
    };
    for (int i = 0; i < 16; ++i) out[i] = m[i];
}

} // namespace

SDL_AppResult SDL_AppInit(void** appstate, int argc, char** argv)
{
    auto* app = new AppState();
    *appstate = app;
    for (int i = 1; i + 1 < argc; ++i)
        if (SDL_strcmp(argv[i], "--frames") == 0) app->maxFrames = SDL_strtoull(argv[i + 1], nullptr, 10);

    ce::InitLog(false);
    SDL_SetAppMetadata("CustomEngine Sandbox", "0.1", "dev.customengine.sandbox");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        CE_LOG_ERROR("SDL_Init 실패: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }

    app->window = SDL_CreateWindow("CustomEngine Sandbox", 1280, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!app->window) {
        CE_LOG_ERROR("SDL_CreateWindow 실패: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }

#ifdef NDEBUG
    const bool gpuDebug = false;
#else
    const bool gpuDebug = true;
#endif
    if (!app->gpu.Init(app->window, gpuDebug)) return SDL_APP_FAILURE;

    SDL_GPUShader* vs = app->gpu.LoadShader({ "triangle.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0, 0, 1 });
    SDL_GPUShader* fs = app->gpu.LoadShader({ "triangle.frag", SDL_GPU_SHADERSTAGE_FRAGMENT });
    if (!vs || !fs) return SDL_APP_FAILURE;

    SDL_GPUVertexBufferDescription vbDesc{};
    vbDesc.slot = 0;
    vbDesc.pitch = sizeof(Vertex);
    vbDesc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attrs[2]{};
    attrs[0] = { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 };
    attrs[1] = { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, sizeof(float) * 3 };

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = app->gpu.SwapchainFormat();

    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.vertex_input_state.vertex_buffer_descriptions = &vbDesc;
    pi.vertex_input_state.num_vertex_buffers = 1;
    pi.vertex_input_state.vertex_attributes = attrs;
    pi.vertex_input_state.num_vertex_attributes = 2;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.target_info.color_target_descriptions = &colorTarget;
    pi.target_info.num_color_targets = 1;
    app->pipeline = SDL_CreateGPUGraphicsPipeline(app->gpu.Device(), &pi);
    SDL_ReleaseGPUShader(app->gpu.Device(), vs);
    SDL_ReleaseGPUShader(app->gpu.Device(), fs);
    if (!app->pipeline) {
        CE_LOG_ERROR("파이프라인 생성 실패: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }

    const Vertex verts[3] = {
        {  0.0f,  0.6f, 0.0f, 1.0f, 0.2f, 0.2f, 1.0f },
        { -0.6f, -0.5f, 0.0f, 0.2f, 1.0f, 0.2f, 1.0f },
        {  0.6f, -0.5f, 0.0f, 0.2f, 0.3f, 1.0f, 1.0f },
    };
    app->vertexBuffer = app->gpu.CreateBufferWithData(SDL_GPU_BUFFERUSAGE_VERTEX, verts, sizeof(verts));
    if (!app->vertexBuffer) return SDL_APP_FAILURE;

    app->startTicks = SDL_GetTicksNS();
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event)
{
    (void)appstate;
    if (event->type == SDL_EVENT_QUIT) return SDL_APP_SUCCESS;
    if (event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_ESCAPE) return SDL_APP_SUCCESS;
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void* appstate)
{
    auto* app = static_cast<AppState*>(appstate);
    SDL_GPUDevice* device = app->gpu.Device();

    // 최소화 중엔 스왑체인이 없어 바로 돌아오므로 그대로 두면 빈 루프가 CPU 를 다 쓴다
    if (SDL_GetWindowFlags(app->window) & SDL_WINDOW_MINIMIZED) {
        SDL_Delay(50);
        return SDL_APP_CONTINUE;
    }

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
    if (!cmd) return SDL_APP_FAILURE;

    SDL_GPUTexture* swapchain = nullptr;
    Uint32 w = 0, h = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, app->window, &swapchain, &w, &h)) {
        CE_LOG_ERROR("스왑체인 획득 실패: %s", SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd); // 받은 커맨드 버퍼는 제출하거나 취소해야 한다
        return SDL_APP_FAILURE;
    }

    if (swapchain) { // 최소화 상태면 nullptr
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = { 0.08f, 0.09f, 0.12f, 1.0f };
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;

        const float t = static_cast<float>(SDL_GetTicksNS() - app->startTicks) * 1e-9f;
        float transform[16];
        MakeTransform(t, h ? static_cast<float>(w) / static_cast<float>(h) : 1.0f, transform);
        SDL_PushGPUVertexUniformData(cmd, 0, transform, sizeof(transform));

        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(pass, app->pipeline);
        SDL_GPUBufferBinding vb{ app->vertexBuffer, 0 };
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }
    SDL_SubmitGPUCommandBuffer(cmd);

    ++app->frameCount;
    if (app->maxFrames && app->frameCount >= app->maxFrames) {
        CE_LOG_INFO("%llu 프레임 렌더 완료, 종료", static_cast<unsigned long long>(app->frameCount));
        return SDL_APP_SUCCESS;
    }
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void* appstate, SDL_AppResult result)
{
    (void)result;
    auto* app = static_cast<AppState*>(appstate);
    if (!app) return;
    SDL_GPUDevice* device = app->gpu.Device();
    if (device) {
        SDL_WaitForGPUIdle(device);
        if (app->vertexBuffer) SDL_ReleaseGPUBuffer(device, app->vertexBuffer);
        if (app->pipeline) SDL_ReleaseGPUGraphicsPipeline(device, app->pipeline);
    }
    app->gpu.Shutdown();
    if (app->window) SDL_DestroyWindow(app->window);
    delete app;
}
