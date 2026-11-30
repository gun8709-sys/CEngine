#pragma once
#include <cstdint>
#include <string>
#include <vector>

// 경량 CPU 프로파일러: 구간 이름별로 프레임당 시간(ms)을 모아 최근 평균을 낸다.
//   CE_PROFILE_SCOPE("렌더/그림자");   // 블록 끝까지 측정
// 에디터 뷰포트 '통계' 오버레이, MCP profiler_stats 에서 본다.
namespace ce::Profiler {

struct Entry
{
    const char* name;
    double      lastMs = 0.0;  // 지난 프레임
    double      avgMs = 0.0;   // 지수 이동 평균
    double      accumMs = 0.0; // 이번 프레임 누적
    uint32_t    calls = 0;
};

void   BeginFrame();
void   EndFrame();
double FrameMs();        // 지난 프레임 전체 (BeginFrame~BeginFrame)
double AvgFrameMs();
void   Add(const char* name, double ms);
const std::vector<Entry>& Entries();

class Scope
{
public:
    explicit Scope(const char* name);
    ~Scope();

private:
    const char* m_name;
    uint64_t    m_start;
};

} // namespace ce::Profiler

#define CE_PROFILE_CONCAT2(a, b) a##b
#define CE_PROFILE_CONCAT(a, b) CE_PROFILE_CONCAT2(a, b)
#define CE_PROFILE_SCOPE(name) ::ce::Profiler::Scope CE_PROFILE_CONCAT(ceProfileScope_, __LINE__)(name)
