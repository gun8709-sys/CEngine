#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// 콘텐츠 묶음 파일(.cepak)과 가상 파일 시스템 (docs/PACKAGE_PROTECTION.md).
//   패키징할 때 content/·shaders/·fonts/ 와 game.json 사본을 content.cepak 하나로 묶는다.
//   파일마다 zstd 압축(이득 있을 때) → (Full) XChaCha20-Poly1305. 목차는 항상 암호화, 헤더+목차에 Ed25519 서명.
//   키는 프로젝트마다 고정(패치 차분이 작게), 실행 파일의 키 자리에 가려 넣는다. 키 자리에는 이 묶음 파일의
//   식별값(서명 대상 해시)도 넣어, 같은 키로 서명된 예전 묶음 파일로 바꿔치기하는 것도 거부한다.
// 보호 수준
//   Off       : 묶지 않음 (원본 그대로)
//   IndexOnly : 목차 암호화 + 서명 + 파일 해시 검사. 데이터는 압축만 — 무결성 전용 (추출 방지는 약함)
//   Full      : IndexOnly + 파일 데이터 암호화
namespace ce {

enum class ContentProtection : int { Off = 0, IndexOnly = 1, Full = 2 };
const char* ContentProtectionName(ContentProtection p); // "Off" | "IndexOnly" | "Full"

namespace pak {

constexpr char     kMagic[8] = { 'C', 'E', 'P', 'A', 'K', '\0', '\1', '\0' };
constexpr uint32_t kVersion = 2;
constexpr uint32_t kFlagDataEncrypted = 1u << 0;
constexpr uint32_t kFlagCompressed = 1u << 1;
constexpr uint32_t kKnownFlags = kFlagDataEncrypted | kFlagCompressed;
constexpr uint64_t kMaxFileSize = 4ull * 1024 * 1024 * 1024; // 파일 하나 상한 (통째로 메모리에 올린다)
constexpr uint64_t kMaxIndexSize = 64ull * 1024 * 1024;

#pragma pack(push, 1)
struct Header
{
    char     magic[8];
    uint32_t version;
    uint32_t flags;
    uint64_t indexOffset;  // 목차 암호문 위치
    uint64_t indexSize;    // 목차 암호문 길이
    uint8_t  indexNonce[24];
    uint8_t  indexMac[16];
};
#pragma pack(pop)
static_assert(sizeof(Header) == 72, "Header 크기");
constexpr uint64_t kSignatureSize = 64; // 파일 끝 = Ed25519 서명 (헤더 + 목차 암호문의 BLAKE2b-512 에 대해)

// 실행 시 필요한 키 (복호 + 서명 확인 + 묶음 파일 식별값). 소멸 시 지운다
struct RuntimeKeys
{
    uint8_t master[32] = {};
    uint8_t signPublic[32] = {};
    uint8_t packId[32] = {};   // 이 실행 파일과 짝인 묶음 파일의 서명 대상 해시 앞 32바이트
    bool    checkPackId = false;
    RuntimeKeys() = default;
    RuntimeKeys(const RuntimeKeys&) = delete;
    RuntimeKeys& operator=(const RuntimeKeys&) = delete;
    ~RuntimeKeys();
};

// 마스터 키 → 용도별 하위 키 (BLAKE2b keyed, 레이블로 분리)
void DeriveKey(const uint8_t master[32], const char* label, uint8_t out[32]);
// 파일 논스 = BLAKE2b(nonceKey, 경로 ‖ 0 ‖ 암호화할 바이트(압축 후)의 해시). 같은 바이트·경로면 같은 암호문
// (패치 차분 최소), 다른 평문이 같은 논스를 쓰는 일이 없다 (SIV 방식). 사용자 API 에는 논스를 드러내지 않는다
void FileNonce(const uint8_t nonceKey[32], const std::string& path, const uint8_t plainHash[32], uint8_t out[24]);
// 파일 AEAD 의 추가 인증 데이터 = 경로 ‖ 원본 크기 (경로 바꿔치기·이름 변경 검출)
std::vector<uint8_t> FileAd(const std::string& path, uint64_t rawSize);
// 헤더 + 목차 암호문 → 서명 대상 해시 (64바이트). 앞 32바이트가 묶음 파일 식별값
void SignedDigest(const Header& h, const uint8_t* indexCipher, size_t indexSize, uint8_t out[64]);
// 엄격한 16진 해석 (소문자·대문자, 길이 정확히 n*2)
bool FromHex(const std::string& s, uint8_t* out, size_t n);
std::string ToHex(const uint8_t* p, size_t n);
// 목차 찾기 키: Windows 는 경로 대소문자를 무시하므로 소문자로 (패키저는 대소문자만 다른 경로를 거부한다)
std::string LookupKey(const std::string& path);

// 실행 파일 키 자리: 패키저가 표식을 찾아 덮어쓴다 (덮어쓴 뒤 표식 자리는 무작위 바이트가 된다)
constexpr size_t kSlotSize = 16 + 32 + 32 + 32 + 32;
void MarkerBytes(uint8_t out[16]);                        // 표식 (코드 안에 평문으로 두지 않는다)
bool SlotKeys(RuntimeKeys& out);                          // 키가 주입된 실행 파일이면 true
void MakeSlot(const uint8_t master[32], const uint8_t signPublic[32], const uint8_t packId[32], const uint8_t mask[32],
              uint8_t out[kSlotSize]);

// 암호 기본 요소 자가 진단 (RFC 7693/8439/8032 시험 벡터, BLAKE2 keyed KAT, 왕복·변조 거부). 실패 시 이유
bool SelfTest(std::string* why = nullptr);

} // namespace pak

// 묶음 파일 읽기
class PakReader
{
public:
    struct Entry
    {
        std::string path;   // 묶음 파일 루트(패키지 폴더) 기준 상대 경로 ('/' 구분, 예: content/scenes/Main.scene)
        std::string key;    // LookupKey(path)
        uint64_t offset = 0, storedSize = 0, rawSize = 0;
        bool     compressed = false;
        uint8_t  nonce[24] = {}, mac[16] = {}, hash[32] = {};
    };
    PakReader();
    ~PakReader();
    PakReader(const PakReader&) = delete;
    PakReader& operator=(const PakReader&) = delete;

    bool Open(const std::string& file, const pak::RuntimeKeys& keys, std::string& error);
    void Close();
    bool IsOpen() const;
    const Entry* Find(const std::string& relPath) const;
    bool Read(const std::string& relPath, std::vector<uint8_t>& out, std::string* error = nullptr) const;
    const std::vector<Entry>& Entries() const;
    uint32_t Flags() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// 가상 파일 시스템: 묶음 파일이 올라가 있으면, 묶음 파일이 가진 최상위 폴더(content/·shaders/·fonts/) 아래 경로는
// 묶음 파일에서만 읽는다 (원본 파일로 우회 불가, 없으면 실패). 그 밖의 경로(game.json, 저장 폴더 등)는 디스크.
// 마운트·언마운트는 시작·종료 때만 (읽기 스레드와 동시에 하지 않는다)
namespace Vfs {
// 패키지 게임 시작 시: contentDir 의 상위 폴더(패키지 폴더)에서 content.cepak 를 찾아 올린다.
//   키가 주입된 실행 파일인데 묶음 파일이 없거나 검증 실패·짝이 아님·game.json 이 바뀌었으면 false (시작하지 않는다)
//   키가 없는 실행 파일(엔진 개발 빌드)이고 묶음 파일도 없으면 원본을 쓰고 true
bool MountPackaged(const std::string& contentDir, std::string& error);
// MountPackaged + 실패 시 로그·오류 창(CE_NO_DIALOGS 환경 변수가 있으면 창 없이). 게임 시작 코드용
bool MountPackagedOrReport(const std::string& contentDir);
bool Mount(const std::string& pakFile, const std::string& rootDir, const pak::RuntimeKeys& keys, std::string& error);
void Unmount();
bool IsMounted();
// 묶음 파일이 맡는 경로인가 (올라가 있지 않으면 false)
bool IsProtectedPath(const std::string& path);
bool ReadFile(const std::string& path, std::vector<uint8_t>& out);
bool ReadText(const std::string& path, std::string& out);
bool Exists(const std::string& path); // 파일만
const PakReader* Mounted();
} // namespace Vfs

} // namespace ce
