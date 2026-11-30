#pragma once
// 잡 시스템 — 데이터 병렬 처리 (렌더 수집·컬링·인스턴스 채우기 등).
//   ce::Jobs::ParallelFor(n, 256, [&](uint32_t begin, uint32_t end) { for (i = begin..end) ... });
// 호출한 스레드도 함께 일하고, 모든 조각이 끝나야 돌아온다. 조각 단위는 grain 개.
// fn 안에서는 SDL_GPU·AssetManager·Profiler 처럼 스레드 안전하지 않은 것을 부르지 않는다.
#include <cstdint>
#include <functional>

namespace ce::Jobs {

uint32_t WorkerCount();                                  // 작업 스레드 수 (호출 스레드 제외)
uint32_t ChunkCount(uint32_t count, uint32_t grain);     // ParallelFor 가 나누는 조각 수 (조각 i = [i*grain, ...))
// 같은 grain 으로 조각 수가 너무 많지 않도록 고른다 (스레드당 약 4조각, 최소 minGrain)
uint32_t PickGrain(uint32_t count, uint32_t minGrain);
void     ParallelFor(uint32_t count, uint32_t grain, const std::function<void(uint32_t begin, uint32_t end)>& fn);
void     Shutdown();

} // namespace ce::Jobs
