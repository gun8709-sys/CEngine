// 콘텐츠 묶음 파일(.cepak) 쓰기 · 프로젝트 키 · 실행 파일 키 주입 (docs/PACKAGE_PROTECTION.md)
#include "PakWriter.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <map>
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
// 문자열 값만 (없거나 다른 형식이면 빈 문자열 — json::value 는 형식이 다르면 예외를 던진다)
std::string JStr(const nlohmann::json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}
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
            if (j.is_discarded() || !j.is_object() || JStr(j, "format") != "CustomEngine.PakKeys" ||
                !pak::FromHex(JStr(j, "master"), keys.master, 32) || !pak::FromHex(JStr(j, "signSeed"), seed, 32)) {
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

namespace {
constexpr uint64_t AlignUp(uint64_t v) { return (v + kPakAlign - 1) / kPakAlign * kPakAlign; }
constexpr uint64_t kDataStart = AlignUp(sizeof(pak::Header)); // 첫 파일 위치
// 새로 놓는 파일의 자리: 크기 + 여유(1/32, 최대 64KB)를 정렬. 조금 커지는 수정은 같은 자리에 들어간다
uint64_t NewSlot(uint64_t size) { return AlignUp(size + std::min<uint64_t>(size / 32, 64 * 1024)); }

// 빈자리 목록 (위치 → 크기). 이웃 빈자리는 합친다. 앞에서부터 맞는 자리를 준다 (결정적)
class FreeList
{
public:
    void Add(uint64_t off, uint64_t size)
    {
        if (!size) return;
        auto next = m_gaps.lower_bound(off);
        if (next != m_gaps.begin()) {
            auto prev = std::prev(next);
            if (prev->first + prev->second == off) {
                off = prev->first;
                size += prev->second;
                m_gaps.erase(prev);
            }
        }
        if (next != m_gaps.end() && off + size == next->first) {
            size += next->second;
            m_gaps.erase(next);
        }
        m_gaps[off] = size;
    }
    bool Take(uint64_t size, uint64_t& off)
    {
        for (auto it = m_gaps.begin(); it != m_gaps.end(); ++it) {
            if (it->second < size) continue;
            off = it->first;
            const uint64_t rest = it->second - size;
            m_gaps.erase(it);
            if (rest) m_gaps[off + size] = rest;
            return true;
        }
        return false;
    }
    // 끝(end)에 붙은 빈자리가 있으면 지우고 그 시작을, 없으면 end 를 (새 파일을 끝에 붙일 위치)
    uint64_t TrimEnd(uint64_t end)
    {
        if (m_gaps.empty()) return end;
        auto last = std::prev(m_gaps.end());
        if (last->first + last->second != end) return end;
        const uint64_t start = last->first;
        m_gaps.erase(last);
        return start;
    }

private:
    std::map<uint64_t, uint64_t> m_gaps;
};

// 하위 키 (소멸 시 지운다)
struct DerivedKeys
{
    uint8_t data[32], nonce[32], index[32];
    explicit DerivedKeys(const uint8_t master[32])
    {
        pak::DeriveKey(master, "ce.pak.data.v3", data);
        pak::DeriveKey(master, "ce.pak.nonce.v3", nonce);
        pak::DeriveKey(master, "ce.pak.index.v3", index);
    }
    ~DerivedKeys()
    {
        crypto_wipe(data, 32);
        crypto_wipe(nonce, 32);
        crypto_wipe(index, 32);
    }
    DerivedKeys(const DerivedKeys&) = delete;
    DerivedKeys& operator=(const DerivedKeys&) = delete;
};

bool WriteAt(SDL_IOStream* io, uint64_t offset, const void* data, size_t size)
{
    return SDL_SeekIO(io, static_cast<Sint64>(offset), SDL_IO_SEEK_SET) >= 0 && (size == 0 || SDL_WriteIO(io, data, size) == size);
}

// 파일 데이터를 자리에 쓴다 (previous 가 있으면 그 배치를 이어 쓴다). 목차 항목·배치·통계를 채운다
bool WriteData(const std::vector<std::pair<std::string, std::string>>& files, SDL_IOStream* io, bool encrypt, const DerivedKeys& dk,
               int zstdLevel, const PakLayout* previous, nlohmann::json& list, PakLayout& layout, PakStats& stats, std::string& error)
{
    // 이전 배치: 지금도 있는 파일의 자리만 붙잡고, 나머지는 빈자리
    std::map<std::string, PakLayoutEntry> prev; // LookupKey → 이전 자리
    uint64_t tail = kDataStart;
    FreeList freeList;
    if (previous) {
        std::set<std::string> now;
        for (const auto& f : files) now.insert(pak::LookupKey(f.first));
        std::vector<PakLayoutEntry> held;
        for (const PakLayoutEntry& e : previous->entries)
            if (now.count(pak::LookupKey(e.path))) {
                prev[pak::LookupKey(e.path)] = e;
                if (e.slot) held.push_back(e);
            }
        std::sort(held.begin(), held.end(), [](const PakLayoutEntry& a, const PakLayoutEntry& b) { return a.offset < b.offset; });
        tail = std::max(kDataStart, previous->dataEnd);
        uint64_t at = kDataStart;
        for (const PakLayoutEntry& e : held) {
            freeList.Add(at, e.offset - at);
            at = e.offset + e.slot;
        }
        freeList.Add(at, tail - at);
    }
    ZSTD_CCtx* cctx = ZSTD_createCCtx();
    if (!cctx) {
        error = "압축 문맥 생성 실패";
        return false;
    }
    struct FreeCtx
    {
        ZSTD_CCtx* c;
        ~FreeCtx() { ZSTD_freeCCtx(c); }
    } freeCtx{ cctx };

    uint64_t dataEnd = kDataStart;
    std::vector<uint8_t> raw, packed, table;
    try {
        for (const auto& [rel, disk] : files) {
            if (!ReadAll(disk, raw)) {
                error = "파일 읽기 실패: " + rel;
                return false;
            }
            if (raw.size() > pak::kMaxFileSize) {
                error = "파일이 너무 큼 (4GB 상한): " + rel;
                return false;
            }
            // 압축 (작아질 때만, 이미 압축된 형식은 건너뜀)
            bool compressed = false;
            if (!AlreadyCompressed(rel) && !raw.empty()) {
                packed.resize(ZSTD_compressBound(raw.size()));
                const size_t n = ZSTD_compressCCtx(cctx, packed.data(), packed.size(), raw.data(), raw.size(), zstdLevel);
                compressed = !ZSTD_isError(n) && n < raw.size();
                if (compressed) packed.resize(n);
            }
            const uint64_t rawSize = raw.size();
            if (!compressed) {
                packed.swap(raw);
                raw.clear();
                raw.shrink_to_fit(); // 큰 파일: 압축 시도 버퍼를 바로 놓는다
            }
            nlohmann::json e = { { "p", rel }, { "r", rawSize }, { "z", compressed ? 1 : 0 } };
            uint8_t hash[32];
            table.clear();
            if (!compressed && rawSize > pak::kChunkThreshold) {
                // 조각 저장: [조각표][조각들]. 조각마다 제자리 암호화(Full)·해시 → 필요한 조각만 읽어 검증할 수 있다
                const uint64_t n = pak::ChunkCount(rawSize, pak::kChunkSize);
                table.assign(static_cast<size_t>(n * pak::kChunkTableEntry), 0);
                uint8_t fileNonce[24] = {};
                if (encrypt) {
                    uint8_t plainHash[32];
                    crypto_blake2b(plainHash, 32, packed.data(), packed.size());
                    pak::FileNonce(dk.nonce, rel, plainHash, fileNonce);
                    e["n"] = pak::ToHex(fileNonce, 24);
                }
                for (uint64_t i = 0; i < n; ++i) {
                    uint8_t* chunk = packed.data() + i * pak::kChunkSize;
                    const size_t len = static_cast<size_t>(std::min<uint64_t>(pak::kChunkSize, rawSize - i * pak::kChunkSize));
                    uint8_t* entry = table.data() + i * pak::kChunkTableEntry;
                    if (encrypt) {
                        uint8_t nonce[24];
                        pak::ChunkNonce(fileNonce, i, nonce);
                        const auto ad = pak::ChunkAd(rel, rawSize, i);
                        crypto_aead_lock(chunk, entry + 32, dk.data, nonce, ad.data(), ad.size(), chunk, len);
                    }
                    crypto_blake2b(entry, 32, chunk, len);
                }
                crypto_blake2b(hash, 32, table.data(), table.size());
                e["c"] = pak::kChunkSize;
                ++stats.chunked;
            } else {
                if (encrypt) {
                    // 논스는 실제로 암호화할 바이트(압축 후)에서: 압축 결과가 달라지면 논스도 달라진다
                    uint8_t plainHash[32], nonce[24], mac[16];
                    crypto_blake2b(plainHash, 32, packed.data(), packed.size());
                    pak::FileNonce(dk.nonce, rel, plainHash, nonce);
                    const auto ad = pak::FileAd(rel, rawSize);
                    crypto_aead_lock(packed.data(), mac, dk.data, nonce, ad.data(), ad.size(), packed.data(), packed.size());
                    e["n"] = pak::ToHex(nonce, 24);
                    e["m"] = pak::ToHex(mac, 16);
                }
                crypto_blake2b(hash, 32, packed.data(), packed.size());
            }
            e["h"] = pak::ToHex(hash, 32);
            // 자리 정하기: 이전 자리에 들어가면 그대로, 아니면 빈자리(앞에서부터) 또는 끝
            const uint64_t size = table.size() + packed.size();
            const auto old = prev.find(pak::LookupKey(rel));
            uint64_t offset = kDataStart, slot = 0;
            if (size == 0) {
                // 0바이트 파일은 자리를 차지하지 않는다 (예전 자리는 빈자리로)
                if (old != prev.end()) freeList.Add(old->second.offset, old->second.slot);
            } else if (old != prev.end() && size <= old->second.slot) {
                offset = old->second.offset;
                slot = old->second.slot;
                ++stats.kept;
            } else {
                if (old != prev.end()) {
                    freeList.Add(old->second.offset, old->second.slot); // 커진 파일: 예전 자리는 빈자리로
                    ++stats.relocated;
                } else {
                    ++stats.added;
                }
                slot = NewSlot(size);
                if (!freeList.Take(slot, offset)) {
                    offset = freeList.TrimEnd(tail);
                    tail = offset + slot;
                }
            }
            if (size) {
                if (!WriteAt(io, offset, table.data(), table.size()) || !WriteAt(io, offset + table.size(), packed.data(), packed.size())) {
                    error = "데이터 쓰기 실패: " + rel;
                    return false;
                }
                dataEnd = std::max(dataEnd, offset + slot);
            }
            e["o"] = offset;
            e["s"] = size;
            layout.entries.push_back({ rel, offset, slot });
            stats.rawBytes += rawSize;
            stats.storedBytes += size;
            stats.slotBytes += slot;
            ++stats.files;
            list.push_back(std::move(e));
        }
    } catch (const std::bad_alloc&) {
        error = "메모리 부족";
        return false;
    }
    layout.dataEnd = dataEnd;
    stats.pakBytes = dataEnd;
    stats.gapBytes = dataEnd - kDataStart - stats.storedBytes;
    stats.freeBytes = dataEnd - kDataStart - stats.slotBytes;
    return true;
}

// 빈자리를 없애 경로순으로 다시 채운다: 이미 쓴 저장 바이트(압축·암호화 결과는 위치와 무관)를 복사만 한다
bool Compact(SDL_IOStream* src, SDL_IOStream* dst, nlohmann::json& list, PakLayout& layout, PakStats& stats, std::string& error)
{
    std::vector<uint8_t> buf(4u << 20);
    uint64_t tail = kDataStart;
    layout.entries.clear();
    stats.slotBytes = 0;
    for (auto& e : list) {
        const uint64_t from = e["o"].get<uint64_t>(), size = e["s"].get<uint64_t>();
        const uint64_t slot = size ? NewSlot(size) : 0;
        const uint64_t to = size ? tail : kDataStart;
        for (uint64_t done = 0; done < size;) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(buf.size(), size - done));
            if (SDL_SeekIO(src, static_cast<Sint64>(from + done), SDL_IO_SEEK_SET) < 0 || SDL_ReadIO(src, buf.data(), n) != n ||
                !WriteAt(dst, to + done, buf.data(), n)) {
                error = "다시 채우기 복사 실패: " + e["p"].get<std::string>();
                return false;
            }
            done += n;
        }
        e["o"] = to;
        layout.entries.push_back({ e["p"].get<std::string>(), to, slot });
        stats.slotBytes += slot;
        tail += slot;
    }
    layout.dataEnd = tail;
    stats.pakBytes = tail;
    stats.gapBytes = tail - kDataStart - stats.storedBytes;
    stats.freeBytes = 0;
    stats.kept = stats.relocated = 0;
    stats.added = stats.files;
    stats.compacted = true;
    return true;
}

// 목차(데이터 영역 끝) + 서명 + 헤더를 쓰고 닫는다
bool FinishPak(SDL_IOStream* io, const nlohmann::json& list, uint64_t dataEnd, bool encrypt, const DerivedKeys& dk, const PakKeys& keys,
               PakStats& stats, std::string& error)
{
    pak::Header h{};
    std::memcpy(h.magic, pak::kMagic, 8);
    h.version = pak::kVersion;
    h.flags = pak::kFlagCompressed | (encrypt ? pak::kFlagDataEncrypted : 0u);
    std::string index = nlohmann::json{ { "files", list } }.dump();
    if (index.size() > pak::kMaxIndexSize) {
        error = "목차가 너무 큼";
        return false;
    }
    // 목차 논스 = BLAKE2b(nonceKey, "index" ‖ 목차 평문) (SIV): 입력이 같으면 묶음 파일 전체가 같은 바이트, 목차가 다르면 논스도 다르다
    {
        crypto_blake2b_ctx ctx;
        crypto_blake2b_keyed_init(&ctx, sizeof(h.indexNonce), dk.nonce, 32);
        crypto_blake2b_update(&ctx, reinterpret_cast<const uint8_t*>("index"), 6);
        crypto_blake2b_update(&ctx, reinterpret_cast<const uint8_t*>(index.data()), index.size());
        crypto_blake2b_final(&ctx, h.indexNonce);
    }
    std::vector<uint8_t> cipher(index.size());
    h.indexOffset = dataEnd;
    h.indexSize = cipher.size();
    crypto_aead_lock(cipher.data(), h.indexMac, dk.index, h.indexNonce, reinterpret_cast<const uint8_t*>(&h), 16,
                     reinterpret_cast<const uint8_t*>(index.data()), index.size());
    crypto_wipe(index.data(), index.size());
    // 서명 (헤더 + 목차 암호문). 서명 대상 해시 앞 32바이트 = 묶음 식별값
    uint8_t digest[64], sig[64];
    pak::SignedDigest(h, cipher.data(), cipher.size(), digest);
    crypto_ed25519_sign(sig, keys.signSecret, digest, sizeof(digest));
    std::memcpy(stats.packId, digest, 32);
    // 빈자리는 쓰지 않은 채로 둔다 (새 파일이라 0 으로 채워진다)
    if (!WriteAt(io, dataEnd, cipher.data(), cipher.size()) || SDL_WriteIO(io, sig, 64) != 64 || !WriteAt(io, 0, &h, sizeof(h))) {
        error = "목차·서명 쓰기 실패";
        return false;
    }
    return true;
}
} // namespace

std::string PakLayoutFile(const std::string& defaultDir, const std::string& name)
{
    const char* dir = SDL_getenv("CE_PAK_LAYOUT_DIR");
    std::string d = dir && *dir ? dir : defaultDir;
    if (!d.empty() && d.back() != '/' && d.back() != '\\') d += '/';
    return d + name + ".json";
}

bool LoadPakLayout(const std::string& file, PakLayout& out, std::string& error)
{
    out = {};
    std::error_code ec;
    if (!fs::exists(U8(file), ec)) return true;
    std::vector<uint8_t> bytes;
    if (!ReadAll(file, bytes)) {
        error = "배치 파일 읽기 실패: " + file;
        return false;
    }
    auto bad = [&](const char* why) {
        out = {};
        error = std::string("배치 파일 형식 오류 (") + why + "): " + file;
        return false;
    };
    try {
        const nlohmann::json j = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, false);
        if (!j.is_object() || JStr(j, "format") != "CustomEngine.PakLayout" || !j.contains("dataEnd") || !j["dataEnd"].is_number_unsigned() ||
            !j.contains("files") || !j["files"].is_array())
            return bad("머리");
        out.dataEnd = j["dataEnd"].get<uint64_t>();
        if (out.dataEnd > (1ull << 40)) return bad("크기");
        std::set<std::string> seen;
        uint64_t slots = 0;
        for (const auto& f : j["files"]) {
            if (!f.is_object() || !f.contains("p") || !f["p"].is_string() || !f.contains("o") || !f["o"].is_number_unsigned() || !f.contains("s") ||
                !f["s"].is_number_unsigned())
                return bad("항목");
            PakLayoutEntry e{ f["p"].get<std::string>(), f["o"].get<uint64_t>(), f["s"].get<uint64_t>() };
            if (!seen.insert(pak::LookupKey(e.path)).second) return bad("같은 경로");
            if (e.slot && (e.offset < kDataStart || e.offset % kPakAlign || e.slot % kPakAlign || e.slot > out.dataEnd || e.offset > out.dataEnd - e.slot))
                return bad("범위");
            slots += e.slot;
            out.entries.push_back(std::move(e));
        }
        // 빈자리가 터무니없이 큰 배치(손상·손으로 고침)는 받지 않는다 (먼 위치에 쓰면 디스크를 0 으로 채운다)
        if (out.dataEnd > kDataStart + 2 * slots + (64ull << 20)) return bad("빈자리가 너무 큼");
        std::vector<PakLayoutEntry> sorted = out.entries;
        std::sort(sorted.begin(), sorted.end(), [](const PakLayoutEntry& a, const PakLayoutEntry& b) { return a.offset < b.offset; });
        uint64_t end = 0;
        for (const PakLayoutEntry& e : sorted) {
            if (!e.slot) continue;
            if (e.offset < end) return bad("겹침");
            end = e.offset + e.slot;
        }
    } catch (const nlohmann::json::exception&) {
        return bad("JSON");
    }
    return true;
}

bool SavePakLayout(const std::string& file, const PakLayout& layout)
{
    nlohmann::json files = nlohmann::json::array();
    for (const PakLayoutEntry& e : layout.entries) files.push_back({ { "p", e.path }, { "o", e.offset }, { "s", e.slot } });
    const std::string text = nlohmann::json{ { "format", "CustomEngine.PakLayout" },
                                             { "note", "콘텐츠 묶음 파일 배치 (패치 차분 최소). 출시한 빌드의 배치를 저장소에 둔다 (docs/PACKAGE_PROTECTION.md)" },
                                             { "dataEnd", layout.dataEnd },
                                             { "files", files } }
                                 .dump(1);
    std::error_code ec;
    fs::create_directories(U8(file).parent_path(), ec);
    return WriteAtomic(file, text.data(), text.size());
}

bool WritePak(const std::vector<PakSource>& sources, const std::string& pakFile, ContentProtection protection, const PakKeys& keys,
              int zstdLevel, const PakLayout* previous, PakLayout& layout, PakStats& stats, std::string& error)
{
    const auto t0 = std::chrono::steady_clock::now();
    stats = {};
    layout = {};
    if (protection == ContentProtection::Off) {
        error = "보호 수준이 Off";
        return false;
    }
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
    const bool encrypt = protection == ContentProtection::Full;
    const DerivedKeys dk(keys.master);
    // 2) 데이터 (헤더 자리는 마지막에 채운다)
    SDL_IOStream* io = SDL_IOFromFile(pakFile.c_str(), "wb");
    if (!io) {
        error = "묶음 파일 만들기 실패: " + pakFile;
        return false;
    }
    std::string finalTemp; // 다시 채운 경우의 임시 파일 (끝나면 pakFile 로 교체)
    auto fail = [&](const std::string& e) {
        error = e;
        if (io) SDL_CloseIO(io);
        SDL_RemovePath(pakFile.c_str());
        if (!finalTemp.empty()) SDL_RemovePath(finalTemp.c_str());
        return false;
    };
    nlohmann::json list = nlohmann::json::array();
    const pak::Header blank{};
    if (!WriteAt(io, 0, &blank, sizeof(blank))) return fail("헤더 쓰기 실패");
    if (!WriteData(files, io, encrypt, dk, zstdLevel, previous, list, layout, stats, error)) return fail(error);
    // 3) 이전 배치를 이어 쓰다 되찾을 수 있는 빈자리가 너무 많아졌으면 경로순으로 다시 채운다 (드물게: 데이터의 절반 + 64MB 초과).
    //    다음 패치는 크지만 묶음 파일이 끝없이 커지지 않게. 배치 파일을 지워도 새로 채운다
    if (previous && stats.freeBytes > std::max<uint64_t>(stats.slotBytes / 2, 64ull << 20)) {
        if (!SDL_CloseIO(io)) {
            io = nullptr;
            return fail("묶음 파일 닫기 실패");
        }
        io = nullptr;
        SDL_IOStream* src = SDL_IOFromFile(pakFile.c_str(), "rb");
        finalTemp = pakFile + ".compact";
        io = SDL_IOFromFile(finalTemp.c_str(), "wb");
        if (!src || !io) {
            if (src) SDL_CloseIO(src);
            return fail("다시 채우기 파일 열기 실패");
        }
        const bool ok = WriteAt(io, 0, &blank, sizeof(blank)) && Compact(src, io, list, layout, stats, error);
        SDL_CloseIO(src);
        if (!ok) return fail(error.empty() ? "다시 채우기 실패" : error);
    }
    // 4) 목차·서명
    if (!FinishPak(io, list, layout.dataEnd, encrypt, dk, keys, stats, error)) return fail(error);
    const bool closed = SDL_CloseIO(io);
    io = nullptr;
    if (!closed) return fail("묶음 파일 닫기 실패");
    if (!finalTemp.empty()) {
        fs::rename(U8(finalTemp), U8(pakFile), ec);
        if (ec) return fail("다시 채운 묶음 파일 교체 실패: " + ec.message());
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
