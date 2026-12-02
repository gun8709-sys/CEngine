#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ce/Pak.h"

// 콘텐츠 묶음 파일(.cepak) 만들기 · 프로젝트 키 · 실행 파일 키 주입 (docs/PACKAGE_PROTECTION.md)
namespace ce::editor {

// 프로젝트 콘텐츠 키 (기본 <프로젝트>/Saved/Keys/ContentKeys.json, 환경 변수 CE_PAK_KEY_FILE 로 바꿀 수 있다 — 팀·CI 공유).
// 프로젝트마다 고정해 패치 차분을 작게 유지한다. 잃어버리면 새 키가 만들어지고 다음 패치는 전체 교체가 된다
struct PakKeys
{
    uint8_t master[32] = {};
    uint8_t signSecret[64] = {};
    uint8_t signPublic[32] = {};
    PakKeys() = default;
    PakKeys(const PakKeys&) = delete;
    PakKeys& operator=(const PakKeys&) = delete;
    ~PakKeys();
};

bool RandomBytes(void* out, size_t size); // OS 암호 난수 (BCryptGenRandom)
std::string PakKeyFile(const std::string& defaultFile); // CE_PAK_KEY_FILE 이 있으면 그 경로
// 있으면 읽는다 (있는데 못 읽거나 형식이 틀리면 실패 — 덮어쓰지 않는다). 없으면 새로 만든다 (배타적 생성)
bool LoadOrCreatePakKeys(const std::string& file, PakKeys& keys, bool& created, std::string& error);

struct PakStats
{
    int      files = 0;
    uint64_t rawBytes = 0, storedBytes = 0;
    uint64_t pakBytes = 0;   // 데이터 영역 끝 (빈자리 포함)
    uint64_t gapBytes = 0;   // 데이터 영역의 빈자리 (지운·커진 파일 자리, 정렬 여백)
    uint64_t slotBytes = 0;  // 파일 자리 합 (크기 + 정렬·여유)
    uint64_t freeBytes = 0;  // 어느 파일 자리도 아닌 빈자리 (지운·옮긴 파일 자리) — 다시 채우기 판단 기준
    int      kept = 0;       // 이전 배치 그대로 같은 위치
    int      relocated = 0;  // 커져서 옮긴 파일
    int      added = 0;      // 새 파일
    int      chunked = 0;    // 조각 저장(부분 읽기) 파일
    bool     compacted = false; // 빈자리가 많아 이전 배치를 버리고 새로 채움
    double   seconds = 0;
    uint8_t  packId[32] = {}; // 서명 대상 해시 앞 32바이트 (실행 파일 키 자리에 넣는다)
};

// 묶음 파일 배치 기록 (패치 차분 최소: Steam 등은 파일을 약 1MB 블록으로 비교하므로, 한 파일이 바뀌어도 뒤 파일들이 밀리지 않게
// 지난 빌드의 위치를 그대로 쓴다). 파일마다 (경로, 위치, 자리 크기), 데이터 영역 끝.
//   그대로인 파일·자리 안에 들어가는 파일 → 같은 위치 / 커진 파일·새 파일 → 빈자리(앞에서부터) 또는 끝 / 지운 파일 → 빈자리
//   빈자리(어느 파일 자리도 아닌 곳)가 파일 자리 합의 절반과 64MB 를 넘으면 경로순으로 다시 채운다 (compacted, 저장 바이트 복사만)
struct PakLayoutEntry
{
    std::string path;
    uint64_t    offset = 0, slot = 0;
};
struct PakLayout
{
    uint64_t                    dataEnd = 0;
    std::vector<PakLayoutEntry> entries;
};
constexpr uint64_t kPakAlign = 256; // 파일 시작 위치 정렬. 새 자리는 크기의 1/32(최대 64KB) 여유를 더한다 (조금 커지는 수정은 같은 자리에)
// 배치 파일 (기본 <프로젝트>/PakLayout/<플랫폼>-<단계>.json, CE_PAK_LAYOUT_DIR 로 폴더를 바꿀 수 있다 — 출시 기록과 함께 저장소에 둔다)
std::string PakLayoutFile(const std::string& defaultDir, const std::string& name);
// 없으면 빈 배치로 true. 있는데 형식이 틀리면 false (error) — 호출자는 경고하고 새로 채운다
bool LoadPakLayout(const std::string& file, PakLayout& out, std::string& error);
bool SavePakLayout(const std::string& file, const PakLayout& layout);

// 넣을 것: (묶음 파일 안 경로 접두어, 디스크 경로). 디스크 경로가 폴더면 아래 모든 파일, 파일이면 그 파일 하나.
//   예: {"content", ".../content"}, {"shaders", ".../shaders"}, {"game.json", ".../game.json"}
// 같은 파일·같은 이전 배치면 빌드가 달라도 같은 바이트가 된다 (zstd 버전·레벨이 같을 때). previous 가 없으면 경로순으로 채운다.
// 압축하지 않는 큰 파일(pak::kChunkThreshold 초과)은 조각 저장 (동영상 부분 읽기)
using PakSource = std::pair<std::string, std::string>;
bool WritePak(const std::vector<PakSource>& sources, const std::string& pakFile, ContentProtection protection, const PakKeys& keys,
              int zstdLevel, const PakLayout* previous, PakLayout& layout, PakStats& stats, std::string& error);
// 실행 파일 안 키 자리(표식 1곳)에 키·묶음 식별값을 가려 넣는다. 임시 파일에 쓴 뒤 교체 (중간 실패해도 원본 유지)
bool InjectPakKeys(const std::string& exeFile, const PakKeys& keys, const uint8_t packId[32], std::string& error);
// 실행 파일 안 키 자리 표식 개수 (빌드 확인용: 1 이어야 주입 가능)
int CountPakMarkers(const std::string& exeFile);

} // namespace ce::editor
