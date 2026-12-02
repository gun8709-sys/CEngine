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
    double   seconds = 0;
    uint8_t  packId[32] = {}; // 서명 대상 해시 앞 32바이트 (실행 파일 키 자리에 넣는다)
};
// 넣을 것: (묶음 파일 안 경로 접두어, 디스크 경로). 디스크 경로가 폴더면 아래 모든 파일, 파일이면 그 파일 하나.
//   예: {"content", ".../content"}, {"shaders", ".../shaders"}, {"game.json", ".../game.json"}
// 경로순으로 쓰고, 같은 파일은 빌드가 달라도 같은 바이트가 된다 (zstd 버전·레벨이 같을 때)
using PakSource = std::pair<std::string, std::string>;
bool WritePak(const std::vector<PakSource>& sources, const std::string& pakFile, ContentProtection protection, const PakKeys& keys,
              int zstdLevel, PakStats& stats, std::string& error);
// 실행 파일 안 키 자리(표식 1곳)에 키·묶음 식별값을 가려 넣는다. 임시 파일에 쓴 뒤 교체 (중간 실패해도 원본 유지)
bool InjectPakKeys(const std::string& exeFile, const PakKeys& keys, const uint8_t packId[32], std::string& error);
// 실행 파일 안 키 자리 표식 개수 (빌드 확인용: 1 이어야 주입 가능)
int CountPakMarkers(const std::string& exeFile);

} // namespace ce::editor
