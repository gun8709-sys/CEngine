// 콘텐츠 묶음 파일(.cepak) 쓰기 · 프로젝트 키 · 실행 파일 키 주입 (docs/PACKAGE_PROTECTION.md)
#include "PakWriter.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <new>
#include <set>
#include <vector>

#include <monocypher.h>
#include <monocypher-ed25519.h>
#include <nlohmann/json.hpp>
#include <zstd.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace ce::editor {

namespace fs = std::filesystem;

namespace {
fs::path U8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string FromU8(const fs::path& p)
{
    const std::u8string s = p.generic_u8string();
    return std::string(s.begin(), s.end());
}
bool ReadAll(const std::string& file, std::vector<uint8_t>& out)
{
    SDL_IOStream* io = SDL_IOFromFile(file.c_str(), "rb");
    if (!io) return false;
    const Sint64 size = SDL_GetIOSize(io);
    bool ok = size >= 0;
    if (ok) {
        out.resize(static_cast<size_t>(size));
        ok = out.empty() || SDL_ReadIO(io, out.data(), out.size()) == out.size();
    }
    SDL_CloseIO(io);
    return ok;
}
// 임시 파일에 쓴 뒤 바꿔 넣는다 (중간 실패 시 원본 유지)
bool WriteAtomic(const std::string& file, const void* data, size_t size, bool failIfExists = false)
{
    const std::string tmp = file + ".tmp";
    SDL_IOStream* io = SDL_IOFromFile(tmp.c_str(), "wb");
    if (!io) return false;
    bool ok = size == 0 || SDL_WriteIO(io, data, size) == size;
    ok = SDL_CloseIO(io) && ok;
    if (!ok) {
        SDL_RemovePath(tmp.c_str());
        return false;
    }
    std::error_code ec;
#ifdef _WIN32
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (failIfExists ? 0 : MOVEFILE_REPLACE_EXISTING);
    ok = MoveFileExW(U8(tmp).c_str(), U8(file).c_str(), flags) != 0;
#else
    if (failIfExists && fs::exists(U8(file), ec)) ok = false;
    else fs::rename(U8(tmp), U8(file), ec), ok = !ec;
#endif
    if (!ok) SDL_RemovePath(tmp.c_str());
    return ok;
}
// 압축해도 거의 줄지 않는 형식 (압축 시도 비용만 든다)
bool AlreadyCompressed(const std::string& path)
{
    static const char* exts[] = { ".mp4", ".mov", ".m4v", ".png", ".jpg", ".jpeg", ".ogg", ".mp3", ".zip", ".webp" };
    std::string lower = pak::LookupKey(path);
    for (char& c : lower) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    for (const char* e : exts) {
        const size_t n = std::strlen(e);
        if (lower.size() >= n && lower.compare(lower.size() - n, n, e) == 0) return true;
    }
    return false;
}
} // namespace

PakKeys::~PakKeys()
{
    crypto_wipe(master, sizeof(master));
    crypto_wipe(signSecret, sizeof(signSecret));
    crypto_wipe(signPublic, sizeof(signPublic));
}

bool RandomBytes(void* out, size_t size)
{
#ifdef _WIN32
    auto* p = static_cast<uint8_t*>(out);
    while (size > 0) {
        const ULONG n = static_cast<ULONG>(std::min<size_t>(size, 0x10000000));
        if (BCryptGenRandom(nullptr, p, n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return false;
        p += n;
        size -= n;
    }
    return true;
#else
    (void)out;
    (void)size;
    return false;
#endif
}

std::string PakKeyFile(const std::string& defaultFile)
{
    const char* env = SDL_getenv("CE_PAK_KEY_FILE");
    return env && *env ? std::string(env) : defaultFile;
}

bool LoadOrCreatePakKeys(const std::string& file, PakKeys& keys, bool& created, std::string& error)
{
    created = false;
    std::error_code ec;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (fs::exists(U8(file), ec)) {
            std::vector<uint8_t> bytes;
            if (!ReadAll(file, bytes)) {
                error = "콘텐츠 키 파일을 읽지 못함 (잠김·권한?): " + file + " — 덮어쓰지 않는다";
                return false;
            }
            nlohmann::json j = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, false);
            crypto_wipe(bytes.data(), bytes.size());
            uint8_t seed[32];
            if (j.is_discarded() || !j.is_object() || j.value("format", "") != "CustomEngine.PakKeys" ||
                !pak::FromHex(j.value("master", ""), keys.master, 32) || !pak::FromHex(j.value("signSeed", ""), seed, 32)) {
                error = "콘텐츠 키 파일 형식 오류: " + file + " (백업에서 되살리거나, 지우면 새 키를 만든다)";
                return false;
            }
            crypto_ed25519_key_pair(keys.signSecret, keys.signPublic, seed); // seed 는 지워진다
            return true;
        }
        // 새 키: 배타적으로 만든다 (에디터 두 개가 동시에 처음 패키징해도 하나만 이긴다 → 진 쪽은 다시 읽는다)
        uint8_t master[32], seed[32];
        if (!RandomBytes(master, 32) || !RandomBytes(seed, 32)) {
            error = "난수 생성 실패";
            return false;
        }
        std::string text = nlohmann::json{ { "format", "CustomEngine.PakKeys" },
                                           { "note", "콘텐츠 묶음 파일 키. 저장소·패키지에 넣지 말고 따로 백업 (docs/PACKAGE_PROTECTION.md)" },
                                           { "master", pak::ToHex(master, 32) },
                                           { "signSeed", pak::ToHex(seed, 32) } }
                               .dump(1);
        crypto_wipe(master, sizeof(master));
        crypto_wipe(seed, sizeof(seed));
        fs::create_directories(U8(file).parent_path(), ec);
        const bool ok = WriteAtomic(file, text.data(), text.size(), true);
        crypto_wipe(text.data(), text.size());
        if (ok) created = true; // 다음 반복에서 방금 쓴 파일을 읽는다
        else if (!fs::exists(U8(file), ec)) {
            error = "콘텐츠 키 파일 쓰기 실패: " + file;
            return false;
        }
    }
    error = "콘텐츠 키 파일을 만들지 못함: " + file;
    return false;
}

bool WritePak(const std::vector<PakSource>& sources, const std::string& pakFile, ContentProtection protection, const PakKeys& keys,
              int zstdLevel, PakStats& stats, std::string& error)
{
    const auto t0 = std::chrono::steady_clock::now();
    stats = {};
    if (protection == ContentProtection::Off) {
        error = "보호 수준이 Off";
        return false;
    }
    const bool encrypt = protection == ContentProtection::Full;
    // 1) 파일 목록 (경로순 → 결과 바이트가 결정적). 링크는 따라가지 않고 건너뛴다, 동영상 압축 임시 파일 제외
    std::vector<std::pair<std::string, std::string>> files; // (묶음 경로, 디스크 경로)
    std::error_code ec;
    for (const auto& [prefix, disk] : sources) {
        const fs::path root = U8(disk);
        if (fs::is_regular_file(root, ec)) {
            files.emplace_back(prefix, disk);
            continue;
        }
        if (!fs::is_directory(root, ec)) continue;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::none, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_symlink(ec)) {
                if (it->is_directory(ec)) it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file(ec)) continue;
            const std::string rel = FromU8(it->path().lexically_relative(root));
            if (rel.empty() || rel.compare(0, 2, "..") == 0) continue;
            if (rel.find(".packing.") != std::string::npos) continue;
            files.emplace_back(prefix + "/" + rel, FromU8(it->path()));
        }
        if (ec) {
            error = "폴더 읽기 실패 (" + disk + "): " + ec.message();
            return false;
        }
    }
    std::sort(files.begin(), files.end());
    {
        std::set<std::string> keysSeen; // 대소문자만 다른 경로는 Windows 에서 같은 파일 → 거부
        for (const auto& f : files)
            if (!keysSeen.insert(pak::LookupKey(f.first)).second) {
                error = "대소문자만 다른 경로가 둘 있음: " + f.first;
                return false;
            }
    }

    SDL_IOStream* io = SDL_IOFromFile(pakFile.c_str(), "wb");
    if (!io) {
        error = "묶음 파일 만들기 실패: " + pakFile;
        return false;
    }
    ZSTD_CCtx* cctx = ZSTD_createCCtx();
    auto fail = [&](const std::string& e) {
        error = e;
        ZSTD_freeCCtx(cctx);
        SDL_CloseIO(io);
        SDL_RemovePath(pakFile.c_str());
        return false;
    };
    if (!cctx) return fail("압축 문맥 생성 실패");
    pak::Header h{};
    std::memcpy(h.magic, pak::kMagic, 8);
    h.version = pak::kVersion;
    h.flags = pak::kFlagCompressed | (encrypt ? pak::kFlagDataEncrypted : 0u);
    if (SDL_WriteIO(io, &h, sizeof(h)) != sizeof(h)) return fail("헤더 쓰기 실패");

    uint8_t dataKey[32], nonceKey[32], indexKey[32];
    pak::DeriveKey(keys.master, "ce.pak.data.v2", dataKey);
    pak::DeriveKey(keys.master, "ce.pak.nonce.v2", nonceKey);
    pak::DeriveKey(keys.master, "ce.pak.index.v2", indexKey);
    struct Wipe
    {
        uint8_t* a; uint8_t* b; uint8_t* c;
        ~Wipe() { crypto_wipe(a, 32); crypto_wipe(b, 32); crypto_wipe(c, 32); }
    } wipe{ dataKey, nonceKey, indexKey };

    nlohmann::json list = nlohmann::json::array();
    uint64_t offset = sizeof(h);
    std::vector<uint8_t> raw, packed;
    try {
        for (const auto& [rel, disk] : files) {
            if (!ReadAll(disk, raw)) return fail("파일 읽기 실패: " + rel);
            if (raw.size() > pak::kMaxFileSize) return fail("파일이 너무 큼 (4GB 상한): " + rel);
            // 압축 (작아질 때만, 이미 압축된 형식은 건너뜀)
            bool compressed = false;
            if (!AlreadyCompressed(rel) && !raw.empty()) {
                packed.resize(ZSTD_compressBound(raw.size()));
                const size_t n = ZSTD_compressCCtx(cctx, packed.data(), packed.size(), raw.data(), raw.size(), zstdLevel);
                compressed = !ZSTD_isError(n) && n < raw.size();
                if (compressed) packed.resize(n);
            }
            const uint64_t rawSize = raw.size();
            if (!compressed) packed.swap(raw);
            nlohmann::json e = { { "p", rel }, { "o", offset }, { "s", packed.size() }, { "r", rawSize }, { "z", compressed ? 1 : 0 } };
            if (encrypt) {
                // 논스는 실제로 암호화할 바이트(압축 후)에서: 압축 결과가 달라지면 논스도 달라진다
                uint8_t plainHash[32], nonce[24], mac[16];
                crypto_blake2b(plainHash, 32, packed.data(), packed.size());
                pak::FileNonce(nonceKey, rel, plainHash, nonce);
                const auto ad = pak::FileAd(rel, rawSize);
                crypto_aead_lock(packed.data(), mac, dataKey, nonce, ad.data(), ad.size(), packed.data(), packed.size());
                e["n"] = pak::ToHex(nonce, 24);
                e["m"] = pak::ToHex(mac, 16);
            }
            uint8_t hash[32];
            crypto_blake2b(hash, 32, packed.data(), packed.size());
            e["h"] = pak::ToHex(hash, 32);
            if (!packed.empty() && SDL_WriteIO(io, packed.data(), packed.size()) != packed.size()) return fail("데이터 쓰기 실패: " + rel);
            offset += packed.size();
            stats.rawBytes += rawSize;
            stats.storedBytes += packed.size();
            ++stats.files;
            list.push_back(std::move(e));
        }
    } catch (const std::bad_alloc&) {
        return fail("메모리 부족");
    }
    ZSTD_freeCCtx(cctx);
    cctx = nullptr;

    // 2) 목차 (항상 암호화). 목차 논스는 빌드마다 무작위
    std::string index = nlohmann::json{ { "files", list } }.dump();
    if (index.size() > pak::kMaxIndexSize) return fail("목차가 너무 큼");
    std::vector<uint8_t> cipher(index.size());
    if (!RandomBytes(h.indexNonce, sizeof(h.indexNonce))) return fail("난수 생성 실패");
    h.indexOffset = offset;
    h.indexSize = cipher.size();
    crypto_aead_lock(cipher.data(), h.indexMac, indexKey, h.indexNonce, reinterpret_cast<const uint8_t*>(&h), 16,
                     reinterpret_cast<const uint8_t*>(index.data()), index.size());
    crypto_wipe(index.data(), index.size());
    // 3) 서명 (헤더 + 목차 암호문). 서명 대상 해시 앞 32바이트 = 묶음 식별값
    uint8_t digest[64], sig[64];
    pak::SignedDigest(h, cipher.data(), cipher.size(), digest);
    crypto_ed25519_sign(sig, keys.signSecret, digest, sizeof(digest));
    std::memcpy(stats.packId, digest, 32);
    if (SDL_WriteIO(io, cipher.data(), cipher.size()) != cipher.size() || SDL_WriteIO(io, sig, 64) != 64 ||
        SDL_SeekIO(io, 0, SDL_IO_SEEK_SET) != 0 || SDL_WriteIO(io, &h, sizeof(h)) != sizeof(h))
        return fail("목차·서명 쓰기 실패");
    if (!SDL_CloseIO(io)) {
        SDL_RemovePath(pakFile.c_str());
        error = "묶음 파일 닫기 실패";
        return false;
    }
    stats.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

namespace {
std::vector<size_t> FindMarkers(const std::vector<uint8_t>& exe)
{
    uint8_t marker[16];
    pak::MarkerBytes(marker);
    std::vector<size_t> at;
    for (auto it = exe.begin(); (it = std::search(it, exe.end(), marker, marker + 16)) != exe.end(); ++it)
        at.push_back(static_cast<size_t>(it - exe.begin()));
    return at;
}
} // namespace

int CountPakMarkers(const std::string& exeFile)
{
    std::vector<uint8_t> exe;
    return ReadAll(exeFile, exe) ? static_cast<int>(FindMarkers(exe).size()) : -1;
}

bool InjectPakKeys(const std::string& exeFile, const PakKeys& keys, const uint8_t packId[32], std::string& error)
{
    std::vector<uint8_t> exe;
    if (!ReadAll(exeFile, exe)) {
        error = "실행 파일 읽기 실패: " + exeFile;
        return false;
    }
    const auto at = FindMarkers(exe);
    if (at.size() != 1 || at[0] + pak::kSlotSize > exe.size()) {
        error = "실행 파일의 키 자리를 찾지 못함 (표식 " + std::to_string(at.size()) + "곳)";
        return false;
    }
    uint8_t mask[32], slot[pak::kSlotSize];
    if (!RandomBytes(mask, sizeof(mask))) {
        error = "난수 생성 실패";
        return false;
    }
    pak::MakeSlot(keys.master, keys.signPublic, packId, mask, slot);
    std::memcpy(exe.data() + at[0], slot, sizeof(slot));
    crypto_wipe(slot, sizeof(slot));
    crypto_wipe(mask, sizeof(mask));
    if (!WriteAtomic(exeFile, exe.data(), exe.size())) {
        error = "실행 파일 쓰기 실패: " + exeFile;
        return false;
    }
    return true;
}

} // namespace ce::editor
