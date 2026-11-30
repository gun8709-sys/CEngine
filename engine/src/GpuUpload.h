#pragma once
// 엔진 내부: 프레임마다 다시 채우는 GPU 버퍼 업로드 도우미 (SceneRenderer·UI 렌더 공용)
#include <SDL3/SDL.h>
#include <cstdint>

namespace ce {

// 업로드 버퍼를 매핑해 호출자가 직접 채우게 한다 (중간 복사 없이 병렬로 쓰기). capacity 는 원소 수
inline void* MapDynamic(SDL_GPUDevice* d, SDL_GPUBuffer*& buffer, SDL_GPUTransferBuffer*& transfer, uint32_t& capacity, uint32_t count, uint32_t elemSize,
                 SDL_GPUBufferUsageFlags usage)
{
    if (count == 0) return nullptr;
    if (count > capacity) {
        if (buffer) SDL_ReleaseGPUBuffer(d, buffer);
        if (transfer) SDL_ReleaseGPUTransferBuffer(d, transfer);
        capacity = count + count / 2 + 256;
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = usage;
        bi.size = capacity * elemSize;
        buffer = SDL_CreateGPUBuffer(d, &bi);
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = bi.size;
        transfer = SDL_CreateGPUTransferBuffer(d, &ti);
    }
    if (!buffer || !transfer) return nullptr;
    return SDL_MapGPUTransferBuffer(d, transfer, true);
}
inline void UnmapAndUpload(SDL_GPUDevice* d, SDL_GPUCommandBuffer* cmd, SDL_GPUBuffer* buffer, SDL_GPUTransferBuffer* transfer, uint32_t bytes)
{
    SDL_UnmapGPUTransferBuffer(d, transfer);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{ transfer, 0 };
    SDL_GPUBufferRegion region{ buffer, 0, bytes };
    SDL_UploadToGPUBuffer(copy, &src, &region, true);
    SDL_EndGPUCopyPass(copy);
}

} // namespace ce
