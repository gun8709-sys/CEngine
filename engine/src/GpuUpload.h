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
    if (count > capacity || !buffer || !transfer) {
        // 이전 버퍼는 SDL_GPU 가 사용 중인 명령이 끝난 뒤 해제한다
        if (buffer) SDL_ReleaseGPUBuffer(d, buffer);
        if (transfer) SDL_ReleaseGPUTransferBuffer(d, transfer);
        buffer = nullptr;
        transfer = nullptr;
        capacity = 0;
        const uint64_t want = static_cast<uint64_t>(count) + count / 2 + 256;
        if (want * elemSize > UINT32_MAX) return nullptr; // 32비트 버퍼 크기 초과
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = usage;
        bi.size = static_cast<uint32_t>(want * elemSize);
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = bi.size;
        buffer = SDL_CreateGPUBuffer(d, &bi);
        transfer = buffer ? SDL_CreateGPUTransferBuffer(d, &ti) : nullptr;
        if (!buffer || !transfer) { // 실패하면 capacity 0 으로 두어 다음 프레임에 다시 시도
            if (buffer) SDL_ReleaseGPUBuffer(d, buffer);
            buffer = nullptr;
            return nullptr;
        }
        capacity = static_cast<uint32_t>(want); // 생성에 성공한 뒤에만 갱신
    }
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
