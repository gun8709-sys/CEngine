// 콘텐츠 묶음 파일(.cepak) 읽기 · 가상 파일 시스템 · 키 자리 · 암호 자가 진단 (docs/PACKAGE_PROTECTION.md)
#include "ce/Pak.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <new>
#include <set>

#include <monocypher.h>
#include <monocypher-ed25519.h>
#include <nlohmann/json.hpp>
#include <zstd.h>

#include "ce/Console.h"
#include "ce/Log.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace ce {

const char* ContentProtectionName(ContentProtection p)
{
    switch (p) {
    case ContentProtection::Off: return "Off";
    case ContentProtection::IndexOnly: return "IndexOnly";
    default: return "Full";
    }
}

namespace pak {

RuntimeKeys::~RuntimeKeys()
{
    crypto_wipe(master, sizeof(master));
    crypto_wipe(signPublic, sizeof(signPublic));
    crypto_wipe(packId, sizeof(packId));
}

void DeriveKey(const uint8_t master[32], const char* label, uint8_t out[32])
{
    crypto_blake2b_keyed(out, 32, master, 32, reinterpret_cast<const uint8_t*>(label), std::strlen(label));
}

void FileNonce(const uint8_t nonceKey[32], const std::string& path, const uint8_t plainHash[32], uint8_t out[24])
{
    crypto_blake2b_ctx ctx;
    crypto_blake2b_keyed_init(&ctx, 24, nonceKey, 32);
    crypto_blake2b_update(&ctx, reinterpret_cast<const uint8_t*>(path.data()), path.size());
    const uint8_t zero = 0;
    crypto_blake2b_update(&ctx, &zero, 1);
    crypto_blake2b_update(&ctx, plainHash, 32);
    crypto_blake2b_final(&ctx, out);
}

std::vector<uint8_t> FileAd(const std::string& path, uint64_t rawSize)
{
    std::vector<uint8_t> ad(path.begin(), path.end());
    for (int i = 0; i < 8; ++i) ad.push_back(static_cast<uint8_t>(rawSize >> (8 * i)));
    return ad;
}

void ChunkNonce(const uint8_t fileNonce[24], uint64_t index, uint8_t out[24])
{
    std::memcpy(out, fileNonce, 24);
    for (int i = 0; i < 8; ++i) out[16 + i] ^= static_cast<uint8_t>(index >> (8 * i));
}

std::vector<uint8_t> ChunkAd(const std::string& path, uint64_t rawSize, uint64_t index)
{
    std::vector<uint8_t> ad = FileAd(path, rawSize);
    for (int i = 0; i < 8; ++i) ad.push_back(static_cast<uint8_t>(index >> (8 * i)));
    return ad;
}

uint64_t ChunkCount(uint64_t rawSize, uint32_t chunkSize) { return chunkSize ? (rawSize + chunkSize - 1) / chunkSize : 0; }

void SignedDigest(const Header& h, const uint8_t* indexCipher, size_t indexSize, uint8_t out[64])
{
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 64);
    crypto_blake2b_update(&ctx, reinterpret_cast<const uint8_t*>(&h), sizeof(h));
    crypto_blake2b_update(&ctx, indexCipher, indexSize);
    crypto_blake2b_final(&ctx, out);
}

bool FromHex(const std::string& s, uint8_t* out, size_t n)
{
    if (s.size() != n * 2) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < n; ++i) {
        const int hi = nib(s[2 * i]), lo = nib(s[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>(hi << 4 | lo);
    }
    return true;
}

std::string ToHex(const uint8_t* p, size_t n)
{
    static const char* d = "0123456789abcdef";
    std::string s(n * 2, '0');
    for (size_t i = 0; i < n; ++i) {
        s[2 * i] = d[p[i] >> 4];
        s[2 * i + 1] = d[p[i] & 15];
    }
    return s;
}

std::string LookupKey(const std::string& path)
{
#ifdef _WIN32
    std::string k = path;
    for (char& c : k)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return k;
#else
    return path;
#endif
}

// ─── 실행 파일 키 자리 ───────────────────────────────────────────────────────
namespace {
// 표식 "CEPAK-KEYSLOT-01" 을 0xA7 로 가린 값 (volatile: 컴파일러가 평문 표식을 상수로 만들어 두 번째 사본이 생기지 않게).
// 패키저는 실행 파일 안에서 표식이 정확히 1곳일 때만 주입한다
volatile uint8_t kMarkerEnc[16] = { 0xE4, 0xE2, 0xF7, 0xE6, 0xEC, 0x8A, 0xEC, 0xE2, 0xFE, 0xF4, 0xEB, 0xE8, 0xF3, 0x8A, 0x97, 0x96 };
// 패키저가 덮어쓰는 자리 (volatile: 컴파일러가 상수로 접지 않게)
volatile uint8_t g_slot[kSlotSize] = { 'C', 'E', 'P', 'A', 'K', '-', 'K', 'E', 'Y', 'S', 'L', 'O', 'T', '-', '0', '1' };

void SlotMask(const uint8_t mask[32], uint8_t tag, uint8_t out[32])
{
    crypto_blake2b_keyed(out, 32, mask, 32, &tag, 1);
}
} // namespace

void MarkerBytes(uint8_t out[16])
{
    for (int i = 0; i < 16; ++i) out[i] = static_cast<uint8_t>(kMarkerEnc[i] ^ 0xA7);
}

// 자리 배치: [0,16) 무작위(표식 자리) [16,48) 마스크 [48,80) 마스터^M1 [80,112) 공개 키^M2 [112,144) 묶음 식별값^M3
// 가림은 정적 분석을 늦출 뿐 보안 경계가 아니다 (docs/PACKAGE_PROTECTION.md 한계)
void MakeSlot(const uint8_t master[32], const uint8_t signPublic[32], const uint8_t packId[32], const uint8_t mask[32], uint8_t out[kSlotSize])
{
    uint8_t m[3][32], head[32];
    SlotMask(mask, 'm', m[0]);
    SlotMask(mask, 'p', m[1]);
    SlotMask(mask, 'i', m[2]);
    SlotMask(mask, 'h', head);
    std::memcpy(out, head, 16);
    std::memcpy(out + 16, mask, 32);
    for (int i = 0; i < 32; ++i) {
        out[48 + i] = static_cast<uint8_t>(master[i] ^ m[0][i]);
        out[80 + i] = static_cast<uint8_t>(signPublic[i] ^ m[1][i]);
        out[112 + i] = static_cast<uint8_t>(packId[i] ^ m[2][i]);
    }
    crypto_wipe(m, sizeof(m));
}

bool SlotKeys(RuntimeKeys& out)
{
    uint8_t slot[kSlotSize];
    for (size_t i = 0; i < kSlotSize; ++i) slot[i] = g_slot[i];
    uint8_t marker[16];
    MarkerBytes(marker);
    if (std::memcmp(slot, marker, 16) == 0) return false; // 주입 안 된 실행 파일
    uint8_t m[3][32];
    SlotMask(slot + 16, 'm', m[0]);
    SlotMask(slot + 16, 'p', m[1]);
    SlotMask(slot + 16, 'i', m[2]);
    for (int i = 0; i < 32; ++i) {
        out.master[i] = static_cast<uint8_t>(slot[48 + i] ^ m[0][i]);
        out.signPublic[i] = static_cast<uint8_t>(slot[80 + i] ^ m[1][i]);
        out.packId[i] = static_cast<uint8_t>(slot[112 + i] ^ m[2][i]);
    }
    out.checkPackId = true;
    crypto_wipe(m, sizeof(m));
    crypto_wipe(slot, sizeof(slot));
    return true;
}

// ─── 자가 진단 ───────────────────────────────────────────────────────────────
namespace {
std::vector<uint8_t> Hex(const char* s)
{
    std::vector<uint8_t> v(std::strlen(s) / 2);
    FromHex(std::string(s, v.size() * 2), v.data(), v.size());
    return v;
}
bool Fail(std::string* why, const char* what)
{
    if (why) *why = what;
    return false;
}
} // namespace

bool SelfTest(std::string* why)
{
    // RFC 7693 부록 A: BLAKE2b-512("abc")
    {
        uint8_t h[64];
        crypto_blake2b(h, 64, reinterpret_cast<const uint8_t*>("abc"), 3);
        const auto want = Hex("ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
                              "7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923");
        if (std::memcmp(h, want.data(), 64) != 0) return Fail(why, "BLAKE2b 시험 벡터(RFC 7693) 불일치");
    }
    // BLAKE2 공식 KAT (blake2b-kat.txt): 키 00..3f, 빈 메시지 — 하위 키·논스·키 자리 가림이 쓰는 keyed 모드
    {
        uint8_t key[64];
        for (int i = 0; i < 64; ++i) key[i] = static_cast<uint8_t>(i);
        uint8_t h[64];
        crypto_blake2b_keyed(h, 64, key, 64, nullptr, 0);
        const auto want = Hex("10ebb67700b1868efb4417987acf4690ae9d972fb7a590c2f02871799aaa4786"
                              "b5e996e8f0f4eb981fc214b005f42d2ff4233499391653df7aefcbc13fc51568");
        if (std::memcmp(h, want.data(), 64) != 0) return Fail(why, "BLAKE2b keyed 시험 벡터(BLAKE2 KAT) 불일치");
    }
    const char* sunscreen = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    const size_t sunLen = std::strlen(sunscreen);
    const auto key = Hex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    const auto aad = Hex("50515253c0c1c2c3c4c5c6c7");
    // RFC 8439 2.8.2: ChaCha20-Poly1305 (IETF) 암호문 전체 + 인증 태그
    {
        const auto nonce = Hex("070000004041424344454647");
        crypto_aead_ctx ctx;
        crypto_aead_init_ietf(&ctx, key.data(), nonce.data());
        std::vector<uint8_t> c(sunLen);
        uint8_t mac[16];
        crypto_aead_write(&ctx, c.data(), mac, aad.data(), aad.size(), reinterpret_cast<const uint8_t*>(sunscreen), sunLen);
        const auto wantMac = Hex("1ae10b594f09e26a7e902ecbd0600691");
        const auto wantC = Hex("d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
                               "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
                               "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
                               "3ff4def08e4b7a9de576d26586cec64b6116");
        if (std::memcmp(mac, wantMac.data(), 16) != 0 || wantC.size() != sunLen || std::memcmp(c.data(), wantC.data(), sunLen) != 0)
            return Fail(why, "ChaCha20-Poly1305 시험 벡터(RFC 8439) 불일치");
    }
    // XChaCha20-Poly1305 (draft-irtf-cfrg-xchacha A.3.1) 인증 태그 + 왕복 + 변조 거부
    {
        const auto nonce = Hex("404142434445464748494a4b4c4d4e4f5051525354555657");
        std::vector<uint8_t> c(sunLen);
        uint8_t mac[16];
        crypto_aead_lock(c.data(), mac, key.data(), nonce.data(), aad.data(), aad.size(), reinterpret_cast<const uint8_t*>(sunscreen), sunLen);
        const auto wantMac = Hex("c0875924c1c7987947deafd8780acf49");
        if (std::memcmp(mac, wantMac.data(), 16) != 0) return Fail(why, "XChaCha20-Poly1305 시험 벡터 불일치");
        std::vector<uint8_t> p(sunLen);
        if (crypto_aead_unlock(p.data(), mac, key.data(), nonce.data(), aad.data(), aad.size(), c.data(), sunLen) != 0 ||
            std::memcmp(p.data(), sunscreen, sunLen) != 0)
            return Fail(why, "XChaCha20-Poly1305 복호 왕복 실패");
        c[5] ^= 1;
        if (crypto_aead_unlock(p.data(), mac, key.data(), nonce.data(), aad.data(), aad.size(), c.data(), sunLen) == 0)
            return Fail(why, "XChaCha20-Poly1305 가 변조된 암호문을 받아들임");
    }
    // RFC 8032 7.1 TEST 1 (빈 메시지), TEST 2 (1바이트): Ed25519
    {
        struct V { const char* seed; const char* pub; const char* msg; const char* sig; };
        const V vs[] = {
            { "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
              "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b" },
            { "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb", "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
              "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00" },
        };
        for (const V& v : vs) {
            auto seed = Hex(v.seed);
            const auto wantPub = Hex(v.pub), msg = Hex(v.msg), wantSig = Hex(v.sig);
            uint8_t sk[64], pk[32], sig[64];
            crypto_ed25519_key_pair(sk, pk, seed.data());
            crypto_ed25519_sign(sig, sk, msg.data(), msg.size());
            crypto_wipe(sk, sizeof(sk));
            if (std::memcmp(pk, wantPub.data(), 32) != 0 || std::memcmp(sig, wantSig.data(), 64) != 0)
                return Fail(why, "Ed25519 시험 벡터(RFC 8032) 불일치");
            if (crypto_ed25519_check(sig, pk, msg.data(), msg.size()) != 0) return Fail(why, "Ed25519 서명 확인 실패");
            sig[0] ^= 1;
            if (crypto_ed25519_check(sig, pk, msg.data(), msg.size()) == 0) return Fail(why, "Ed25519 가 변조된 서명을 받아들임");
        }
    }
    // 상수 시간 비교
    {
        uint8_t a[32] = {}, b[32] = {};
        if (crypto_verify32(a, b) != 0) return Fail(why, "crypto_verify32 (같음) 실패");
        b[31] = 1;
        if (crypto_verify32(a, b) == 0) return Fail(why, "crypto_verify32 (다름) 실패");
    }
    return true;
}

} // namespace pak

// ─── PakReader ───────────────────────────────────────────────────────────────

struct PakReader::Impl
{
    SDL_IOStream*      io = nullptr; // 열기·목차 해석. Windows 밖에서는 데이터 읽기도 (ioMutex)
#ifdef _WIN32
    HANDLE             file = INVALID_HANDLE_VALUE; // 데이터 읽기: 위치 지정 읽기라 잠금 없이 여러 스레드가 동시에
#endif
    mutable std::mutex ioMutex;
    pak::Header        header{};
    std::vector<Entry> entries;   // key 순 정렬
    uint8_t            dataKey[32] = {};
    ~Impl()
    {
        if (io) SDL_CloseIO(io);
#ifdef _WIN32
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
#endif
        crypto_wipe(dataKey, sizeof(dataKey));
    }
};

PakReader::PakReader() : m_impl(std::make_unique<Impl>()) {}
PakReader::~PakReader() = default;

namespace {
bool ReadAt(SDL_IOStream* io, uint64_t offset, void* dst, size_t size)
{
    if (SDL_SeekIO(io, static_cast<Sint64>(offset), SDL_IO_SEEK_SET) < 0) return false;
    return SDL_ReadIO(io, dst, size) == size;
}
uint64_t U64(const nlohmann::json& f, const char* k)
{
    const nlohmann::json& v = f.at(k);
    if (!v.is_number_unsigned()) throw nlohmann::json::type_error::create(302, "음수 아닌 정수가 아님", &v);
    return v.get<uint64_t>();
}
} // namespace

bool PakReader::Open(const std::string& file, const pak::RuntimeKeys& keys, std::string& error)
{
    Close();
    Impl& m = *m_impl;
    m.io = SDL_IOFromFile(file.c_str(), "rb");
    if (!m.io) { error = "묶음 파일 열기 실패"; return false; }
#ifdef _WIN32
    {
        const int n = MultiByteToWideChar(CP_UTF8, 0, file.c_str(), -1, nullptr, 0);
        std::wstring w(n > 0 ? static_cast<size_t>(n) : 0u, L' ');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, file.c_str(), -1, w.data(), n);
        m.file = n > 0 ? CreateFileW(w.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)
                       : INVALID_HANDLE_VALUE;
        if (m.file == INVALID_HANDLE_VALUE) {
            Close();
            error = "묶음 파일 열기 실패";
            return false;
        }
    }
#endif
    const Sint64 total = SDL_GetIOSize(m.io);
    auto fail = [&](const char* e) { error = e; Close(); return false; };
    if (total < static_cast<Sint64>(sizeof(pak::Header) + pak::kSignatureSize)) return fail("묶음 파일이 너무 짧음");
    if (!ReadAt(m.io, 0, &m.header, sizeof(m.header))) return fail("헤더 읽기 실패");
    const pak::Header& h = m.header;
    if (std::memcmp(h.magic, pak::kMagic, 8) != 0) return fail("묶음 파일 형식이 아님");
    if (h.version != pak::kVersion) return fail("지원하지 않는 묶음 파일 버전");
    if (h.flags & ~pak::kKnownFlags) return fail("알 수 없는 묶음 파일 플래그");
    const uint64_t size = static_cast<uint64_t>(total);
    // 목차는 데이터 뒤, 서명 앞 (넘침 없는 비교)
    if (h.indexSize == 0 || h.indexSize > pak::kMaxIndexSize || h.indexOffset < sizeof(pak::Header) ||
        h.indexOffset > size - pak::kSignatureSize - h.indexSize || h.indexOffset + h.indexSize + pak::kSignatureSize != size)
        return fail("목차 위치가 잘못됨 (잘렸거나 바뀐 묶음 파일)");
    std::vector<uint8_t> cipher(h.indexSize);
    uint8_t sig[64];
    if (!ReadAt(m.io, h.indexOffset, cipher.data(), cipher.size()) || !ReadAt(m.io, h.indexOffset + h.indexSize, sig, 64))
        return fail("목차 읽기 실패");
    // 1) 서명 확인 (복호보다 먼저), 2) 이 실행 파일과 짝인 묶음 파일인지 (예전 빌드 묶음 파일로 바꿔치기 거부)
    uint8_t digest[64];
    pak::SignedDigest(h, cipher.data(), cipher.size(), digest);
    if (crypto_ed25519_check(sig, keys.signPublic, digest, sizeof(digest)) != 0) return fail("서명이 맞지 않음 (바뀐 묶음 파일이거나 다른 프로젝트의 키)");
    if (keys.checkPackId && crypto_verify32(digest, keys.packId) != 0) return fail("이 실행 파일과 짝인 묶음 파일이 아님 (다른 빌드의 묶음 파일)");
    // 3) 목차 복호
    uint8_t indexKey[32];
    pak::DeriveKey(keys.master, "ce.pak.index.v3", indexKey);
    std::string plain(cipher.size(), '\0');
    const int rc = crypto_aead_unlock(reinterpret_cast<uint8_t*>(plain.data()), h.indexMac, indexKey, h.indexNonce,
                                      reinterpret_cast<const uint8_t*>(&h), 16, cipher.data(), cipher.size());
    crypto_wipe(indexKey, sizeof(indexKey));
    if (rc != 0) return fail("목차 복호 실패 (키가 다름)");
    // 4) 목차 해석 (서명된 데이터지만 형식·범위를 그대로 믿지 않는다)
    nlohmann::json j = nlohmann::json::parse(plain, nullptr, false);
    crypto_wipe(plain.data(), plain.size());
    if (j.is_discarded() || !j.is_object() || !j.contains("files") || !j["files"].is_array()) return fail("목차 형식 오류");
    try {
        for (const auto& f : j["files"]) {
            Entry e;
            e.path = f.at("p").get<std::string>();
            e.key = pak::LookupKey(e.path);
            e.offset = U64(f, "o");
            e.storedSize = U64(f, "s");
            e.rawSize = U64(f, "r");
            e.compressed = U64(f, "z") != 0;
            if (f.contains("c")) {
                // 조각 저장: 크기는 정해진 값만, 압축하지 않은 큰 파일만, 저장 크기 = 조각표 + 원본
                if (U64(f, "c") != pak::kChunkSize || e.compressed || e.rawSize <= pak::kChunkThreshold || e.rawSize > pak::kMaxFileSize)
                    return fail("목차의 조각 정보가 잘못됨");
                e.chunkSize = pak::kChunkSize;
                if (e.storedSize != pak::ChunkCount(e.rawSize, e.chunkSize) * pak::kChunkTableEntry + e.rawSize)
                    return fail("목차의 조각 크기가 잘못됨");
            }
            if (!pak::FromHex(f.at("h").get<std::string>(), e.hash, 32)) return fail("목차 해시 형식 오류");
            if (h.flags & pak::kFlagDataEncrypted) {
                // 조각 저장 파일의 태그는 조각표에 있다
                if (!pak::FromHex(f.at("n").get<std::string>(), e.nonce, 24) ||
                    (!e.chunkSize && !pak::FromHex(f.at("m").get<std::string>(), e.mac, 16)))
                    return fail("목차 논스 형식 오류");
            }
            const std::string& p = e.path;
            if (p.empty() || p[0] == '/' || p.find('\\') != std::string::npos || p.find(':') != std::string::npos || p == ".." ||
                p.compare(0, 3, "../") == 0 || p.find("/../") != std::string::npos || (p.size() >= 3 && p.compare(p.size() - 3, 3, "/..") == 0))
                return fail("목차 경로 형식 오류");
            if (e.offset < sizeof(pak::Header) || e.storedSize > h.indexOffset || e.offset > h.indexOffset - e.storedSize ||
                e.storedSize > pak::kMaxFileSize + pak::kMaxFileSize / 1024 || e.rawSize > pak::kMaxFileSize ||
                (!e.compressed && !e.chunkSize && e.storedSize != e.rawSize))
                return fail("목차의 파일 범위가 잘못됨");
            m.entries.push_back(std::move(e));
        }
    } catch (const nlohmann::json::exception&) {
        return fail("목차 항목 형식 오류");
    }
    // 겹치는 데이터·중복 경로 거부
    std::sort(m.entries.begin(), m.entries.end(), [](const Entry& a, const Entry& b) { return a.offset < b.offset; });
    uint64_t end = 0; // 지금까지 데이터 끝 (0바이트 파일은 위치만 있고 차지하지 않는다)
    for (const Entry& e : m.entries) {
        if (!e.storedSize) continue;
        if (e.offset < end) return fail("목차의 파일 데이터가 겹침");
        end = e.offset + e.storedSize;
    }
    std::sort(m.entries.begin(), m.entries.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
    for (size_t i = 1; i < m.entries.size(); ++i)
        if (m.entries[i - 1].key == m.entries[i].key) return fail("목차에 같은 경로가 두 번 있음");
    pak::DeriveKey(keys.master, "ce.pak.data.v3", m.dataKey);
    return true;
}

void PakReader::Close()
{
    Impl& m = *m_impl;
    std::lock_guard<std::mutex> lock(m.ioMutex);
    if (m.io) SDL_CloseIO(m.io);
    m.io = nullptr;
#ifdef _WIN32
    if (m.file != INVALID_HANDLE_VALUE) CloseHandle(m.file);
    m.file = INVALID_HANDLE_VALUE;
#endif
    m.entries.clear();
    m.header = {};
    crypto_wipe(m.dataKey, sizeof(m.dataKey));
}

bool PakReader::IsOpen() const { return m_impl->io != nullptr; }
const std::vector<PakReader::Entry>& PakReader::Entries() const { return m_impl->entries; }
uint32_t PakReader::Flags() const { return m_impl->header.flags; }

const PakReader::Entry* PakReader::Find(const std::string& relPath) const
{
    const std::string k = pak::LookupKey(relPath);
    const auto& v = m_impl->entries;
    auto it = std::lower_bound(v.begin(), v.end(), k, [](const Entry& e, const std::string& p) { return e.key < p; });
    return it != v.end() && it->key == k ? &*it : nullptr;
}

bool PakReader::ReadStored(uint64_t offset, void* dst, size_t size) const
{
#ifdef _WIN32
    // 위치 지정 읽기 (OVERLAPPED 오프셋): 파일 위치를 공유하지 않으므로 큰 파일을 읽는 동안에도 동영상 조각 읽기가 기다리지 않는다
    const HANDLE f = m_impl->file;
    if (f == INVALID_HANDLE_VALUE) return false;
    auto* p = static_cast<uint8_t*>(dst);
    while (size) {
        const DWORD n = static_cast<DWORD>(std::min<size_t>(size, size_t{ 64 } << 20));
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(offset);
        ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
        DWORD got = 0;
        if (!::ReadFile(f, p, n, &got, &ov) || got != n) return false;
        p += n;
        offset += n;
        size -= n;
    }
    return true;
#else
    std::lock_guard<std::mutex> lock(m_impl->ioMutex);
    return m_impl->io && ReadAt(m_impl->io, offset, dst, size);
#endif
}

bool PakReader::OpenChunk(const Entry& e, const uint8_t* tableEntry, uint64_t index, uint8_t* chunk, size_t size) const
{
    uint8_t hash[32];
    crypto_blake2b(hash, 32, chunk, size);
    if (crypto_verify32(hash, tableEntry) != 0) return false;
    if (!(m_impl->header.flags & pak::kFlagDataEncrypted)) return true;
    uint8_t nonce[24];
    pak::ChunkNonce(e.nonce, index, nonce);
    const auto ad = pak::ChunkAd(e.path, e.rawSize, index);
    return crypto_aead_unlock(chunk, tableEntry + 32, m_impl->dataKey, nonce, ad.data(), ad.size(), chunk, size) == 0;
}

bool PakReader::Read(const std::string& relPath, std::vector<uint8_t>& out, std::string* error) const
{
    auto fail = [&](const char* e) {
        if (error) *error = e;
        return false;
    };
    const Entry* e = Find(relPath);
    if (!e) return fail("묶음 파일에 없음");
    try {
        if (e->chunkSize) {
            // 조각 저장: 조각표 해시(서명된 목차) → 조각마다 해시·복호. 데이터는 out 에 바로 읽는다
            const uint64_t n = pak::ChunkCount(e->rawSize, e->chunkSize);
            std::vector<uint8_t> table(static_cast<size_t>(n * pak::kChunkTableEntry));
            if (!ReadStored(e->offset, table.data(), table.size())) return fail("읽기 실패 (디스크)");
            uint8_t hash[32];
            crypto_blake2b(hash, 32, table.data(), table.size());
            if (crypto_verify32(hash, e->hash) != 0) return fail("조각표 해시가 맞지 않음 (바뀐 데이터)");
            out.resize(static_cast<size_t>(e->rawSize));
            if (!ReadStored(e->offset + table.size(), out.data(), out.size())) {
                out.clear();
                return fail("읽기 실패 (디스크)");
            }
            for (uint64_t i = 0; i < n; ++i) {
                const uint64_t at = i * e->chunkSize;
                const size_t len = static_cast<size_t>(std::min<uint64_t>(e->chunkSize, e->rawSize - at));
                if (!OpenChunk(*e, table.data() + i * pak::kChunkTableEntry, i, out.data() + at, len)) {
                    crypto_wipe(out.data(), out.size()); // 이미 복호한 앞 조각들도 지운다
                    out.clear();
                    return fail("조각 검증·복호 실패 (바뀐 데이터)");
                }
            }
            return true;
        }
        std::vector<uint8_t> stored(e->storedSize);
        if (!ReadStored(e->offset, stored.data(), stored.size())) return fail("읽기 실패 (디스크)");
        // 서명된 목차의 해시와 비교. 키는 실행 파일 안에 있으므로 AEAD 태그만으로는 위조를 막지 못한다 → 해시가 무결성 기준
        uint8_t hash[32];
        crypto_blake2b(hash, 32, stored.data(), stored.size());
        if (crypto_verify32(hash, e->hash) != 0) return fail("파일 해시가 맞지 않음 (바뀐 데이터)");
        if (m_impl->header.flags & pak::kFlagDataEncrypted) {
            const auto ad = pak::FileAd(e->path, e->rawSize);
            if (crypto_aead_unlock(stored.data(), e->mac, m_impl->dataKey, e->nonce, ad.data(), ad.size(), stored.data(), stored.size()) != 0)
                return fail("파일 복호 실패");
        }
        if (e->compressed) {
            // 스레드마다 압축 풀기 문맥을 재사용 (호출마다 할당하지 않게)
            struct DCtx
            {
                ZSTD_DCtx* p = ZSTD_createDCtx();
                ~DCtx() { ZSTD_freeDCtx(p); }
            };
            thread_local DCtx dctx;
            if (!dctx.p) return fail("압축 풀기 문맥 생성 실패");
            out.resize(e->rawSize);
            const size_t n = ZSTD_decompressDCtx(dctx.p, out.data(), out.size(), stored.data(), stored.size());
            if (ZSTD_isError(n) || n != e->rawSize) return fail("압축 풀기 실패");
        } else {
            out.swap(stored);
        }
    } catch (const std::bad_alloc&) {
        return fail("메모리 부족");
    }
    return true;
}

// ─── 부분 읽기 스트림 ────────────────────────────────────────────────────────

namespace {
using ChunkPtr = std::shared_ptr<const std::vector<uint8_t>>;
// 평문 조각 버퍼: 마지막 사용자가 놓을 때 지운다 (캐시에서 밀려나도 다른 스레드가 아직 읽고 있을 수 있다)
std::shared_ptr<std::vector<uint8_t>> NewChunkBuffer(size_t size)
{
    return std::shared_ptr<std::vector<uint8_t>>(new std::vector<uint8_t>(size), [](std::vector<uint8_t>* v) {
        crypto_wipe(v->data(), v->size());
        delete v;
    });
}
constexpr size_t kStreamCacheChunks = 4; // 영상·소리 리더가 서로 다른 위치를 읽어도 서로 밀어내지 않게
} // namespace

struct PakStream::State
{
    std::shared_ptr<const void> keepAlive; // 리더 소유자 (마운트가 풀려도 리더가 살아 있게)
    const PakReader*            reader = nullptr;
    PakReader::Entry            entry;     // 목차 항목 사본 (리더 목차와 수명을 묶지 않는다)
    std::vector<uint8_t>        whole;     // 조각 저장이 아닌 파일: 통째로 읽은 원본
    std::vector<uint8_t>        table;     // 조각표 (열 때 해시 확인, 이후 바뀌지 않음)
    std::mutex                  mutex;     // cache 만 보호 (디스크 읽기·복호는 잠금 밖에서)
    std::vector<std::pair<uint64_t, ChunkPtr>> cache; // 최근 사용 순 (앞이 최근)
};

PakStream::~PakStream()
{
    if (m_state) crypto_wipe(m_state->whole.data(), m_state->whole.size());
}

uint64_t PakStream::Size() const { return m_state->entry.rawSize; }

bool PakStream::ReadAt(uint64_t offset, void* dst, size_t size, size_t& got, std::string* error)
{
    got = 0;
    State& s = *m_state;
    const PakReader::Entry& e = s.entry;
    const uint64_t total = e.rawSize;
    if (offset >= total || size == 0) return true;
    size = static_cast<size_t>(std::min<uint64_t>(size, total - offset));
    if (!e.chunkSize) {
        std::memcpy(dst, s.whole.data() + offset, size);
        got = size;
        return true;
    }
    const uint32_t cs = e.chunkSize;
    const uint64_t n = pak::ChunkCount(total, cs);
    try {
        while (got < size) {
            const uint64_t pos = offset + got;
            const uint64_t index = pos / cs;
            ChunkPtr chunk;
            {
                std::lock_guard<std::mutex> lock(s.mutex);
                for (size_t i = 0; i < s.cache.size(); ++i)
                    if (s.cache[i].first == index) {
                        chunk = s.cache[i].second;
                        std::rotate(s.cache.begin(), s.cache.begin() + static_cast<std::ptrdiff_t>(i), s.cache.begin() + static_cast<std::ptrdiff_t>(i) + 1);
                        break;
                    }
            }
            if (!chunk) {
                // 없으면 읽고 검증·복호 (잠금 밖: 다른 스레드가 같은 조각을 동시에 풀 수는 있지만 결과는 같다)
                const uint64_t at = index * cs;
                const size_t len = static_cast<size_t>(std::min<uint64_t>(cs, total - at));
                auto buf = NewChunkBuffer(len);
                if (!s.reader->ReadStored(e.offset + n * pak::kChunkTableEntry + at, buf->data(), len)) {
                    if (error) *error = "읽기 실패 (디스크)";
                    return false;
                }
                if (!s.reader->OpenChunk(e, s.table.data() + index * pak::kChunkTableEntry, index, buf->data(), len)) {
                    if (error) *error = "조각 검증·복호 실패 (바뀐 데이터, 조각 " + std::to_string(index) + ")";
                    return false;
                }
                chunk = std::move(buf);
                std::lock_guard<std::mutex> lock(s.mutex);
                s.cache.insert(s.cache.begin(), { index, chunk });
                if (s.cache.size() > kStreamCacheChunks) s.cache.pop_back();
            }
            const size_t inChunk = static_cast<size_t>(pos - index * cs);
            const size_t take = std::min(size - got, chunk->size() - inChunk);
            std::memcpy(static_cast<uint8_t*>(dst) + got, chunk->data() + inChunk, take);
            got += take;
        }
    } catch (const std::bad_alloc&) {
        if (error) *error = "메모리 부족";
        return false;
    }
    return true;
}

std::shared_ptr<PakStream> PakReader::OpenStream(const std::string& relPath, std::shared_ptr<const void> keepAlive, std::string* error) const
{
    auto fail = [&](const char* e) {
        if (error) *error = e;
        return std::shared_ptr<PakStream>();
    };
    const Entry* e = Find(relPath);
    if (!e) return fail("묶음 파일에 없음");
    try {
        std::shared_ptr<PakStream> s(new PakStream());
        s->m_state = std::make_unique<PakStream::State>();
        PakStream::State& st = *s->m_state;
        // keepAlive 가 없으면 호출자가 이 리더를 스트림보다 오래 살려 둬야 한다 (pak.verify·패키저 검증처럼 동기 범위 안에서만)
        st.keepAlive = std::move(keepAlive);
        st.reader = this;
        st.entry = *e;
        if (!e->chunkSize) {
            if (!Read(relPath, st.whole, error)) return nullptr;
            return s;
        }
        // 조각표만 먼저 읽어 서명된 목차의 해시와 비교 (조각은 읽을 때마다 확인)
        st.table.resize(static_cast<size_t>(pak::ChunkCount(e->rawSize, e->chunkSize) * pak::kChunkTableEntry));
        if (!ReadStored(e->offset, st.table.data(), st.table.size())) return fail("읽기 실패 (디스크)");
        uint8_t hash[32];
        crypto_blake2b(hash, 32, st.table.data(), st.table.size());
        if (crypto_verify32(hash, e->hash) != 0) return fail("조각표 해시가 맞지 않음 (바뀐 데이터)");
        st.cache.reserve(kStreamCacheChunks + 1);
        return s;
    } catch (const std::bad_alloc&) {
        return fail("메모리 부족");
    }
}

// ─── Vfs ─────────────────────────────────────────────────────────────────────

namespace Vfs {
namespace {
std::shared_ptr<PakReader> g_pak; // 스트림이 같이 붙잡는다 (OpenStream)
std::string                g_root;      // 정규화된 패키지 폴더 + '/'
std::string                g_cwd;       // 마운트 시 현재 폴더 (상대 경로 해석용)
std::set<std::string>      g_protected; // 묶음 파일이 맡는 최상위 폴더 (LookupKey, 끝에 '/')

std::string Norm(std::string p)
{
    std::replace(p.begin(), p.end(), '\\', '/');
    return p;
}
// 절대 경로로 정규화: 상대 경로는 현재 폴더 기준, '.'·빈 요소 제거, '..' 해석. 루트 위로 넘으면 빈 문자열
std::string Absolute(const std::string& path)
{
    std::string p = Norm(path);
    if (p.compare(0, 4, "//?/") == 0) p = p.substr(4); // \\?\C:\... 접두어
    const bool abs = (p.size() > 1 && p[1] == ':') || (!p.empty() && p[0] == '/');
    if (!abs) p = g_cwd + p;
    std::string prefix;
    size_t start = 0;
    if (p.size() > 1 && p[1] == ':') {
        prefix = p.substr(0, 2);
        start = 2;
    }
    std::vector<std::string> parts;
    for (size_t i = start; i <= p.size();) {
        size_t j = p.find('/', i);
        if (j == std::string::npos) j = p.size();
        const std::string seg = p.substr(i, j - i);
        if (seg == "..") {
            if (parts.empty()) return {};
            parts.pop_back();
        } else if (!seg.empty() && seg != ".") {
            parts.push_back(seg);
        }
        i = j + 1;
    }
    std::string r = prefix;
    for (const std::string& s : parts) r += "/" + s;
    return r;
}
bool PrefixEqual(const std::string& p, const std::string& root)
{
#ifdef _WIN32
    return SDL_strncasecmp(p.c_str(), root.c_str(), root.size()) == 0; // Windows 경로는 대소문자 무시
#else
    return p.compare(0, root.size(), root) == 0;
#endif
}
// 패키지 폴더 아래 경로면 상대 경로
bool Relative(const std::string& path, std::string& rel)
{
    if (!g_pak) return false;
    const std::string p = Absolute(path);
    if (p.size() <= g_root.size() || !PrefixEqual(p, g_root)) return false;
    rel = p.substr(g_root.size());
    return true;
}
bool Protected(const std::string& rel)
{
    const size_t slash = rel.find('/');
    return slash != std::string::npos && g_protected.count(pak::LookupKey(rel.substr(0, slash + 1))) != 0;
}
bool FileExistsOnDisk(const std::string& path)
{
    // APK 애셋은 SDL_GetPathInfo 로 안 보일 수 있어 열어 본다
    SDL_IOStream* io = SDL_IOFromFile(path.c_str(), "rb");
    if (!io) return false;
    SDL_CloseIO(io);
    return true;
}
bool LoadDisk(const std::string& path, std::vector<uint8_t>& out)
{
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) return false;
    out.assign(static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
    SDL_free(data);
    return true;
}
} // namespace

bool Mount(const std::string& pakFile, const std::string& rootDir, const pak::RuntimeKeys& keys, std::string& error)
{
    std::string why;
    if (!pak::SelfTest(&why)) {
        error = "암호 자가 진단 실패: " + why;
        return false;
    }
    auto r = std::make_shared<PakReader>();
    if (!r->Open(pakFile, keys, error)) return false;
    if (char* cwd = SDL_GetCurrentDirectory()) {
        g_cwd = Norm(cwd);
        SDL_free(cwd);
    }
    if (!g_cwd.empty() && g_cwd.back() != '/') g_cwd += '/';
    g_protected.clear();
    for (const auto& e : r->Entries()) {
        const size_t slash = e.key.find('/');
        if (slash != std::string::npos) g_protected.insert(e.key.substr(0, slash + 1));
    }
    g_pak = std::move(r);
    g_root = Absolute(rootDir);
    if (g_root.empty() || g_root.back() != '/') g_root += '/';
    CE_LOGI(Asset, "콘텐츠 묶음 파일 사용: %s (파일 %zu개, %s)", pakFile.c_str(), g_pak->Entries().size(),
            (g_pak->Flags() & pak::kFlagDataEncrypted) ? "데이터 암호화" : "목차 암호화·서명");
    return true;
}

bool MountPackaged(const std::string& contentDir, std::string& error)
{
    std::string dir = Norm(contentDir);
    while (!dir.empty() && dir.back() == '/') dir.pop_back();
    const size_t slash = dir.find_last_of('/');
    const std::string root = slash == std::string::npos ? std::string() : dir.substr(0, slash + 1); // 패키지 폴더 ('/' 로 끝)
    const std::string pakFile = root + "content.cepak";
    pak::RuntimeKeys keys;
    const bool injected = pak::SlotKeys(keys);
    const bool exists = FileExistsOnDisk(pakFile);
    if (!injected) {
        if (exists) {
            error = "이 실행 파일에는 콘텐츠 키가 없어 묶음 파일을 열 수 없음: " + pakFile;
            return false;
        }
        return true; // 엔진 개발 빌드: 원본 content/
    }
    if (!exists) {
        error = "콘텐츠 묶음 파일이 없음: " + pakFile;
        return false;
    }
    if (!Mount(pakFile, root.empty() ? std::string(".") : root, keys, error)) return false;
    // game.json (설정·시작 씬) 은 실행 파일 옆 원본으로 먼저 읽힌다 → 묶음 파일 안 사본과 같아야 한다
    std::vector<uint8_t> loose, packed;
    if (g_pak->Find("game.json")) {
        std::string why;
        if (!LoadDisk(root + "game.json", loose) || !g_pak->Read("game.json", packed, &why) || loose != packed) {
            Unmount();
            error = "game.json 이 패키징 때와 다름";
            return false;
        }
    }
    return true;
}

bool MountPackagedOrReport(const std::string& contentDir)
{
    std::string error;
    if (MountPackaged(contentDir, error)) return true;
    CE_LOGE(Asset, "콘텐츠를 열 수 없음: %s", error.c_str());
    if (SDL_getenv("CE_NO_DIALOGS")) return false; // 자동 시험: 오류 창 없이 종료
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "콘텐츠 오류", ("게임 데이터를 열 수 없습니다.\n" + error).c_str(), nullptr);
    return false;
}

void Unmount()
{
    g_pak.reset();
    g_root.clear();
    g_protected.clear();
}

bool IsMounted() { return g_pak != nullptr; }
const PakReader* Mounted() { return g_pak.get(); }

bool IsProtectedPath(const std::string& path)
{
    std::string rel;
    return Relative(path, rel) && Protected(rel);
}

bool ReadFile(const std::string& path, std::vector<uint8_t>& out)
{
    std::string rel;
    if (Relative(path, rel) && Protected(rel)) {
        std::string err;
        if (g_pak->Read(rel, out, &err)) return true;
        CE_LOGE(Asset, "묶음 파일 읽기 실패 %s: %s", rel.c_str(), err.c_str());
        return false; // 원본 파일로 우회하지 않는다
    }
    return LoadDisk(path, out);
}

std::shared_ptr<PakStream> OpenStream(const std::string& path)
{
    std::string rel;
    if (!Relative(path, rel) || !Protected(rel)) return nullptr;
    std::string err;
    auto s = g_pak->OpenStream(rel, g_pak, &err);
    if (!s) CE_LOGE(Asset, "묶음 파일 스트림 열기 실패 %s: %s", rel.c_str(), err.c_str());
    return s;
}

bool ReadText(const std::string& path, std::string& out)
{
    std::vector<uint8_t> v;
    if (!ReadFile(path, v)) return false;
    out.assign(reinterpret_cast<const char*>(v.data()), v.size());
    return true;
}

bool Exists(const std::string& path)
{
    std::string rel;
    if (Relative(path, rel) && Protected(rel)) return g_pak->Find(rel) != nullptr;
    SDL_PathInfo info{};
    return SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
}

} // namespace Vfs

} // namespace ce

// ─── 콘솔 명령 (MCP console_exec 로도 재현) ──────────────────────────────────

CE_CONSOLE_COMMAND("pak.selftest", "", "암호 기본 요소 자가 진단 (RFC 시험 벡터)")
{
    std::string why;
    if (ce::pak::SelfTest(&why)) out.Print("자가 진단 통과 (BLAKE2b·BLAKE2b keyed·ChaCha20-Poly1305·XChaCha20-Poly1305·Ed25519·상수 시간 비교)");
    else out.Error("자가 진단 실패: %s", why.c_str());
}

CE_CONSOLE_COMMAND("pak.verify", "", "올라간 콘텐츠 묶음 파일의 모든 파일을 읽어 검증하고 읽기 속도를 잰다")
{
    const ce::PakReader* r = ce::Vfs::Mounted();
    if (!r) {
        out.Print("묶음 파일이 올라가 있지 않음 (원본 content/ 사용)");
        return;
    }
    const Uint64 t0 = SDL_GetTicksNS();
    uint64_t bytes = 0;
    int bad = 0, chunked = 0;
    std::vector<uint8_t> buf, part(100000);
    for (const auto& e : r->Entries()) {
        std::string err;
        if (e.chunkSize) ++chunked;
        bool ok = r->Read(e.path, buf, &err);
        if (ok && e.chunkSize) {
            // 조각 저장: 부분 읽기(조각 경계를 걸치는 크기)로도 같은 바이트인지
            auto s = r->OpenStream(e.path, nullptr, &err);
            ok = s != nullptr;
            for (uint64_t at = 0; ok && at < buf.size(); at += part.size()) {
                size_t got = 0;
                ok = s->ReadAt(at, part.data(), part.size(), got, &err) && got > 0 && std::memcmp(part.data(), buf.data() + at, got) == 0;
                if (!ok && err.empty()) err = "부분 읽기 바이트가 다름";
            }
        }
        if (ok) bytes += buf.size();
        else {
            ++bad;
            out.Error("검증 실패 %s: %s", e.path.c_str(), err.c_str());
        }
    }
    const double sec = static_cast<double>(SDL_GetTicksNS() - t0) / 1e9;
    out.Print("파일 %zu개, 실패 %d개, 조각 저장 %d개, 원본 %.2fMB, %.3f초 (%.0f MB/s), %s", r->Entries().size(), bad, chunked, static_cast<double>(bytes) / (1024.0 * 1024.0), sec,
              sec > 0 ? static_cast<double>(bytes) / (1024.0 * 1024.0) / sec : 0.0,
              (r->Flags() & ce::pak::kFlagDataEncrypted) ? "데이터 암호화" : "목차 암호화·서명");
}
