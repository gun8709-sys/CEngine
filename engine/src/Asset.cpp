#include "ce/Asset.h"
#include "ce/CrashReporter.h"
#include "ce/GC.h"
#include "ce/Log.h"
#include "ce/Pak.h"
#include "JsonUtil.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <random>
#include <unordered_map>

namespace ce {

using detail::json;

// ─── 리플렉션 등록 ───────────────────────────────────────────────────────────

CE_IMPLEMENT_CLASS(Asset, "애셋") { type.hiddenInEditor = true; }
CE_IMPLEMENT_CLASS(MeshAsset, "메시") { type.hiddenInEditor = true; }
CE_IMPLEMENT_CLASS(SkeletonAsset, "스켈레톤") { type.hiddenInEditor = true; }
CE_IMPLEMENT_CLASS(AnimClipAsset, "애니메이션") { type.hiddenInEditor = true; }

void MeshAsset::AddReferencedObjects(GcCollector& c) const
{
    c.AddAsset(skeleton.guid);
    for (const SubMesh& sm : submeshes) c.AddAsset(sm.material);
    for (const Lod& lod : lods)
        for (const SubMesh& sm : lod.submeshes) c.AddAsset(sm.material);
}

CE_IMPLEMENT_CLASS(SoundAsset, "사운드")
{
    type.hiddenInEditor = true;
    type.Property(&SoundAsset::source, "source", "원본 파일").Tooltip("사운드 애셋과 같은 폴더의 .wav 파일 이름");
    type.Property(&SoundAsset::volume, "volume", "볼륨").Range(0.0f, 4.0f).Speed(0.01f);
    type.Property(&SoundAsset::pitch, "pitch", "피치(재생 속도)").Range(0.1f, 4.0f).Speed(0.01f);
    type.Property(&SoundAsset::loop, "loop", "반복");
}

CE_IMPLEMENT_CLASS(EffectAsset, "이펙트")
{
    type.hiddenInEditor = true;
    type.Property(&EffectAsset::duration, "duration", "방출 시간(초)").Range(0.01f, 600.0f).Speed(0.01f).Category("방출");
    type.Property(&EffectAsset::loop, "loop", "반복").Category("방출");
    type.Property(&EffectAsset::emitRate, "emitRate", "초당 방출 수").Range(0.0f, 5000.0f).Speed(0.5f).Category("방출");
    type.Property(&EffectAsset::burstCount, "burstCount", "시작 시 한꺼번에").Range(0.0f, 5000.0f).Category("방출");
    type.Property(&EffectAsset::maxParticles, "maxParticles", "최대 입자 수").Range(1.0f, 20000.0f).Category("방출");
    type.EnumProperty(&EffectAsset::shape, "shape", "방출 모양",
                      { { 0, "Point", "점" }, { 1, "Sphere", "구" }, { 2, "Box", "상자" }, { 3, "Cone", "원뿔" } })
        .Category("방출");
    type.Property(&EffectAsset::shapeSize, "shapeSize", "모양 크기").Speed(0.01f).Category("방출");
    type.Property(&EffectAsset::coneAngle, "coneAngle", "원뿔 각도(도)").Range(0.0f, 180.0f).Speed(0.5f).Category("방출");
    type.Property(&EffectAsset::lifetimeMin, "lifetimeMin", "수명 최소(초)").Range(0.01f, 60.0f).Speed(0.01f).Category("입자");
    type.Property(&EffectAsset::lifetimeMax, "lifetimeMax", "수명 최대(초)").Range(0.01f, 60.0f).Speed(0.01f).Category("입자");
    type.Property(&EffectAsset::speedMin, "speedMin", "속도 최소").Range(0.0f, 200.0f).Speed(0.02f).Category("입자");
    type.Property(&EffectAsset::speedMax, "speedMax", "속도 최대").Range(0.0f, 200.0f).Speed(0.02f).Category("입자");
    type.Property(&EffectAsset::direction, "direction", "방향").Speed(0.01f).Category("입자");
    type.Property(&EffectAsset::gravity, "gravity", "중력").Speed(0.05f).Category("입자");
    type.Property(&EffectAsset::drag, "drag", "공기 저항").Range(0.0f, 20.0f).Speed(0.01f).Category("입자");
    type.Property(&EffectAsset::sizeStart, "sizeStart", "시작 크기").Range(0.0f, 100.0f).Speed(0.005f).Category("모양");
    type.Property(&EffectAsset::sizeEnd, "sizeEnd", "끝 크기").Range(0.0f, 100.0f).Speed(0.005f).Category("모양");
    type.Property(&EffectAsset::colorStart, "colorStart", "시작 색").Category("모양");
    type.Property(&EffectAsset::colorEnd, "colorEnd", "끝 색").Category("모양");
    type.EnumProperty(&EffectAsset::blend, "blend", "합성", { { 0, "Alpha", "반투명" }, { 1, "Additive", "더하기(발광)" } }).Category("모양");
    type.Property(&EffectAsset::worldSpace, "worldSpace", "월드 공간").Tooltip("끄면 입자가 오브젝트를 따라 움직인다").Category("모양");
}

// ─── 애셋 종류 ──────────────────────────────────────────────────────────────

namespace {
struct TypeDesc { AssetType type; const char* name; const char* ext; };
const TypeDesc kTypes[] = {
    { AssetType::Mesh, "메시", ".mesh" },           { AssetType::Skeleton, "스켈레톤", ".skeleton" },
    { AssetType::AnimClip, "애니메이션", ".anim" }, { AssetType::Sound, "사운드", ".sound" },
    { AssetType::Effect, "이펙트", ".effect" },     { AssetType::Ensemble, "앙상블", ".ensemble" },
    { AssetType::Texture, "텍스처", ".texture" },   { AssetType::Material, "머티리얼", ".material" },
    { AssetType::Video, "동영상", ".video" },
};
} // namespace

const char* AssetTypeName(AssetType t)
{
    for (const auto& d : kTypes)
        if (d.type == t) return d.name;
    return "알 수 없음";
}

const char* AssetTypeExtension(AssetType t)
{
    for (const auto& d : kTypes)
        if (d.type == t) return d.ext;
    return "";
}

AssetType AssetTypeFromExtension(const char* ext)
{
    if (!ext) return AssetType::Unknown;
    for (const auto& d : kTypes)
        if (SDL_strcasecmp(d.ext, ext) == 0) return d.type;
    return AssetType::Unknown;
}

// ─── 기본 데이터 읽기/쓰기 (리플렉션 속성) ─────────────────────────────────────

void Asset::WriteData(std::string& jsonData, std::vector<uint8_t>&) const
{
    json j = json::object();
    detail::WriteProperties(*this, j);
    jsonData = j.dump(-1, ' ', false, json::error_handler_t::replace);
}

bool Asset::ReadData(const std::string& jsonData, const uint8_t*, size_t)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    detail::ReadProperties(*this, j);
    return true;
}

std::string Asset::UndoState() const
{
    json j = json::object();
    detail::WriteProperties(*this, j);
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

bool Asset::RestoreUndoState(const std::string& state)
{
    json j = json::parse(state, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    detail::ReadProperties(*this, j);
    return true;
}

bool SoundAsset::RestoreUndoState(const std::string& state)
{
    if (!Asset::RestoreUndoState(state)) return false;
    decoded = false;
    return true;
}

namespace {
json TransformToJson(const Transform& t)
{
    return { { "t", { t.t.x, t.t.y, t.t.z } }, { "r", { t.r.x, t.r.y, t.r.z, t.r.w } }, { "s", { t.s.x, t.s.y, t.s.z } } };
}
Transform TransformFromJson(const json& j)
{
    Transform t;
    if (j.contains("t")) detail::JsonToVec(j["t"], t.t);
    if (j.contains("r")) detail::JsonToVec(j["r"], t.r);
    if (j.contains("s")) detail::JsonToVec(j["s"], t.s);
    return t;
}
template <class T> void AppendBlob(std::vector<uint8_t>& blob, const std::vector<T>& v)
{
    const size_t off = blob.size();
    blob.resize(off + v.size() * sizeof(T));
    if (!v.empty()) std::memcpy(blob.data() + off, v.data(), v.size() * sizeof(T));
}
template <class T> bool ReadBlob(const uint8_t*& p, const uint8_t* end, std::vector<T>& v, size_t count)
{
    // count * sizeof(T) 가 넘쳐 크기 검사를 통과하지 않도록 나눗셈으로 비교
    if (count > static_cast<size_t>(end - p) / sizeof(T)) return false;
    const size_t bytes = count * sizeof(T);
    v.resize(count);
    if (bytes) std::memcpy(v.data(), p, bytes);
    p += bytes;
    return true;
}
// 인덱스 범위 [start, start+count) 가 n 개 안에 들어가는가 (32비트 덧셈 넘침 방지)
bool RangeInside(uint32_t start, uint32_t count, size_t n) { return static_cast<uint64_t>(start) + count <= n; }
} // namespace

// ─── 메시 ───────────────────────────────────────────────────────────────────

void MeshAsset::WriteData(std::string& jsonData, std::vector<uint8_t>& blob) const
{
    json j;
    j["skeleton"] = skeleton.guid;
    j["vertexCount"] = vertices.size();
    j["indexCount"] = indices.size();
    j["boundsMin"] = detail::Vec3ToJson(boundsMin);
    j["boundsMax"] = detail::Vec3ToJson(boundsMax);
    json subs = json::array();
    for (const SubMesh& s : submeshes)
        subs.push_back({ { "name", s.name }, { "start", s.indexStart }, { "count", s.indexCount }, { "color", detail::ColorToJson(s.color) }, { "material", s.material } });
    j["submeshes"] = subs;
    j["inverseBindCount"] = inverseBind.size();
    json lodArr = json::array();
    for (const Lod& l : lods) {
        json ranges = json::array();
        for (const SubMesh& s : l.submeshes) ranges.push_back({ s.indexStart, s.indexCount });
        lodArr.push_back({ { "screen", l.screenSize }, { "ranges", ranges } });
    }
    j["lods"] = lodArr;
    jsonData = j.dump(1, ' ', false, json::error_handler_t::replace);
    AppendBlob(blob, vertices);
    AppendBlob(blob, indices);
    AppendBlob(blob, inverseBind);
}

bool MeshAsset::ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    skeleton.guid = detail::JsonValue(j, "skeleton", "");
    detail::JsonToVec(detail::JsonMember(j, "boundsMin"), boundsMin);
    detail::JsonToVec(detail::JsonMember(j, "boundsMax"), boundsMax);
    submeshes.clear();
    for (const json& s : detail::JsonArray(j, "submeshes")) {
        if (!s.is_object()) return false;
        SubMesh sm;
        sm.name = detail::JsonValue(s, "name", "");
        sm.indexStart = detail::JsonValue(s, "start", 0u);
        sm.indexCount = detail::JsonValue(s, "count", 0u);
        sm.material = detail::JsonValue(s, "material", "");
        detail::JsonToVec(detail::JsonMember(s, "color"), sm.color);
        submeshes.push_back(sm);
    }
    lods.clear();
    for (const json& lj : detail::JsonArray(j, "lods")) {
        if (!lj.is_object()) return false;
        Lod l;
        l.screenSize = detail::JsonValue(lj, "screen", 0.0f);
        size_t si = 0;
        for (const json& r : detail::JsonArray(lj, "ranges")) {
            if (!r.is_array() || r.size() < 2 || !r[0].is_number_unsigned() || !r[1].is_number_unsigned()) return false;
            SubMesh s = si < submeshes.size() ? submeshes[si] : SubMesh{};
            s.indexStart = r[0].get<uint32_t>();
            s.indexCount = r[1].get<uint32_t>();
            l.submeshes.push_back(s);
            ++si;
        }
        lods.push_back(std::move(l));
    }
    const uint8_t* p = blob;
    const uint8_t* end = blob + blobSize;
    if (!ReadBlob(p, end, vertices, detail::JsonValue(j, "vertexCount", size_t(0))) ||
        !ReadBlob(p, end, indices, detail::JsonValue(j, "indexCount", size_t(0))) ||
        !ReadBlob(p, end, inverseBind, detail::JsonValue(j, "inverseBindCount", size_t(0))))
        return false;

    // 범위 검증: 렌더러·스키닝이 그대로 인덱싱하므로 하나라도 벗어나면 애셋을 거부한다
    for (const uint32_t idx : indices)
        if (idx >= vertices.size()) {
            CE_LOGW(Asset, "메시 '%s': 인덱스 %u 가 정점 수 %zu 를 넘음", name.c_str(), idx, vertices.size());
            return false;
        }
    auto rangesOk = [&](const std::vector<SubMesh>& subs) {
        for (const SubMesh& s : subs)
            if (!RangeInside(s.indexStart, s.indexCount, indices.size())) return false;
        return true;
    };
    if (!rangesOk(submeshes)) {
        CE_LOGW(Asset, "메시 '%s': 서브메시 인덱스 범위가 인덱스 수 %zu 를 넘음", name.c_str(), indices.size());
        return false;
    }
    for (const Lod& l : lods)
        if (!rangesOk(l.submeshes)) {
            CE_LOGW(Asset, "메시 '%s': LOD 인덱스 범위가 인덱스 수 %zu 를 넘음", name.c_str(), indices.size());
            return false;
        }
    if (!inverseBind.empty())
        for (const SkinnedVertex& v : vertices)
            for (int k = 0; k < 4; ++k)
                if (v.weights[k] > 0.0f && v.bones[k] >= inverseBind.size()) {
                    CE_LOGW(Asset, "메시 '%s': 정점 뼈 인덱스 %u 가 역바인드 행렬 수 %zu 를 넘음", name.c_str(), static_cast<unsigned>(v.bones[k]),
                                inverseBind.size());
                    return false;
                }
    return true;
}

// ─── 스켈레톤 ───────────────────────────────────────────────────────────────

int SkeletonAsset::FindBone(const std::string& boneName) const
{
    for (size_t i = 0; i < bones.size(); ++i)
        if (bones[i].name == boneName) return static_cast<int>(i);
    return -1;
}

void SkeletonAsset::BindPose(std::vector<Transform>& local) const
{
    local.resize(bones.size());
    for (size_t i = 0; i < bones.size(); ++i) local[i] = bones[i].bindLocal;
}

void SkeletonAsset::LocalToModel(const std::vector<Transform>& local, std::vector<Mat4>& model) const
{
    model.resize(bones.size());
    for (size_t i = 0; i < bones.size(); ++i) {
        const Mat4 m = local[i].ToMatrix();
        model[i] = bones[i].parent >= 0 ? model[bones[i].parent] * m : m;
    }
}

void SkeletonAsset::WriteData(std::string& jsonData, std::vector<uint8_t>&) const
{
    json arr = json::array();
    for (const Bone& b : bones) {
        json bj = TransformToJson(b.bindLocal);
        bj["name"] = b.name;
        bj["parent"] = b.parent;
        arr.push_back(std::move(bj));
    }
    jsonData = json{ { "bones", arr } }.dump(1, ' ', false, json::error_handler_t::replace);
}

bool SkeletonAsset::ReadData(const std::string& jsonData, const uint8_t*, size_t)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    bones.clear();
    for (const json& bj : detail::JsonArray(j, "bones")) {
        if (!bj.is_object()) return false;
        Bone b;
        b.name = detail::JsonValue(bj, "name", "");
        b.parent = detail::JsonValue(bj, "parent", -1);
        b.bindLocal = TransformFromJson(bj);
        bones.push_back(b);
    }
    // 부모 인덱스 검증 (LocalToModel·뼈 보조선이 그대로 인덱싱한다). LocalToModel 은 부모가 먼저 계산돼 있다고
    // 가정하므로 부모는 자식보다 앞 인덱스여야 한다 — 앞쪽 참조·순환을 함께 막는다 (임포터는 깊이 순으로 저장)
    for (size_t i = 0; i < bones.size(); ++i) {
        const int p = bones[i].parent;
        if (p < -1 || p >= static_cast<int>(i)) {
            CE_LOGW(Asset, "스켈레톤 '%s': 뼈 %zu 의 부모 인덱스 %d 가 잘못됨", name.c_str(), i, p);
            return false;
        }
    }
    return true;
}

// ─── 애니메이션 ─────────────────────────────────────────────────────────────

void AnimClipAsset::WriteData(std::string& jsonData, std::vector<uint8_t>& blob) const
{
    json j;
    j["skeleton"] = skeleton.guid;
    j["duration"] = duration;
    j["frameRate"] = frameRate;
    j["frameCount"] = frameCount;
    j["tracks"] = trackBones;
    jsonData = j.dump(1, ' ', false, json::error_handler_t::replace);
    AppendBlob(blob, keys);
}

bool AnimClipAsset::ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    skeleton.guid = detail::JsonValue(j, "skeleton", "");
    duration = detail::JsonValue(j, "duration", 0.0f);
    frameRate = detail::JsonValue(j, "frameRate", 30.0f);
    if (!(frameRate > 0.0f) || !std::isfinite(frameRate)) frameRate = 30.0f; // Sample 의 프레임 인덱스 계산 보호
    frameCount = detail::JsonValue(j, "frameCount", 0u);
    trackBones = detail::JsonValue(j, "tracks", std::vector<std::string>());
    const uint8_t* p = blob;
    return ReadBlob(p, blob + blobSize, keys, trackBones.size() * frameCount);
}

std::vector<int> AnimClipAsset::BuildBoneMap(const SkeletonAsset& skel) const
{
    std::vector<int> map(skel.bones.size(), -1);
    for (size_t t = 0; t < trackBones.size(); ++t) {
        const int b = skel.FindBone(trackBones[t]);
        if (b >= 0) map[b] = static_cast<int>(t);
    }
    return map;
}

void AnimClipAsset::Sample(float time, const std::vector<int>& boneMap, std::vector<Transform>& out) const
{
    if (frameCount == 0) return;
    const float f = std::clamp(time * frameRate, 0.0f, static_cast<float>(frameCount - 1));
    // float 로 바꾼 frameCount-1 은 2^24 를 넘으면 반올림돼 커질 수 있으므로 정수로 한 번 더 자른다
    const uint32_t f0 = std::min(static_cast<uint32_t>(f), frameCount - 1);
    const uint32_t f1 = std::min(f0 + 1, frameCount - 1);
    const float a = f - static_cast<float>(f0);
    for (size_t b = 0; b < boneMap.size() && b < out.size(); ++b) {
        const int t = boneMap[b];
        if (t < 0) continue;
        const Transform* track = &keys[static_cast<size_t>(t) * frameCount];
        out[b] = Lerp(track[f0], track[f1], a);
    }
}

// ─── 애셋 관리자 ────────────────────────────────────────────────────────────

namespace {
constexpr char kMagic[8] = { 'C', 'E', 'A', 'S', 'S', 'E', 'T', '1' };

std::string g_contentDir;
std::vector<AssetManager::Entry> g_entries;
std::unordered_map<std::string, std::shared_ptr<Asset>> g_cache;
// 읽기에 실패한 애셋 (GUID → 실패 당시 파일 수정 시각). 매 프레임 디스크를 다시 읽고 오류를 찍지 않도록
// Rescan·Unload·ClearCache·저장 때 또는 파일이 바뀌면 다시 시도한다
std::unordered_map<std::string, SDL_Time> g_failed;
bool (*g_soundDecoder)(SoundAsset&) = nullptr;

// ─── GC 연결: 캐시된 애셋은 Cache 소유. 루트에서 닿지 않고 캐시 밖에서 잡은 곳도 없으면 캐시에서 내린다 ───
Object* GcResolveAsset(const std::string& guid)
{
    auto it = g_cache.find(guid);
    return it != g_cache.end() ? it->second.get() : nullptr;
}

bool GcEvictAsset(Object* obj)
{
    auto* a = static_cast<Asset*>(obj); // Cache 소유는 애셋만 된다
    auto it = g_cache.find(a->guid);
    // 다시 확인: 같은 GUID 로 새로 읽은 다른 객체이거나, 그사이 밖에서 shared_ptr 로 잡았으면 내리지 않는다
    if (it == g_cache.end() || it->second.get() != a || it->second.use_count() > 1) return false;
    CE_LOGD(GC, "애셋 캐시에서 내림: %s (%s)", a->name.c_str(), a->guid.c_str());
    g_cache.erase(it); // 마지막 shared_ptr → 애셋 소멸 (렌더러 GPU 캐시는 weak_ptr 만료로 정리됨)
    return true;
}

void GcAssetRoots(GcCollector& c)
{
    // 캐시 밖(오디오 음성·이펙트 인스턴스·편집기 등)에서 shared_ptr 로 잡고 있는 애셋은 루트
    for (const auto& [guid, a] : g_cache)
        if (a.use_count() > 1) c.Add(a.get());
}

// 캐시에 든 애셋 추정 크기 합 (GC 메모리 예산 확인 — 1초에 한 번)
size_t GcCacheBytes()
{
    size_t total = 0;
    for (const auto& [guid, a] : g_cache) total += GC::EstimateBytes(*a);
    return total;
}

void InstallGcHooks()
{
    static bool s_installed = false;
    if (s_installed) return;
    s_installed = true;
    GC::SetAssetResolver(&GcResolveAsset);
    GC::SetCacheEvictor(&GcEvictAsset);
    GC::SetCacheBytesProvider(&GcCacheBytes);
    GC::AddRootProvider(&GcAssetRoots);
}

void PutInCache(const std::shared_ptr<Asset>& a)
{
    g_cache[a->guid] = a;
    GC::detail::SetOwnership(a->GcIndex(), GcOwnership::Cache);
}

SDL_Time FileModifyTime(const std::string& path)
{
    SDL_PathInfo info{};
    return SDL_GetPathInfo(path.c_str(), &info) ? info.modify_time : 0;
}

std::string Normalize(std::string p)
{
    std::replace(p.begin(), p.end(), '\\', '/');
    return p;
}

// 파일 → (헤더 JSON, 블롭)
bool ReadAssetFile(const std::string& path, json& header, std::vector<uint8_t>& blob)
{
    std::vector<uint8_t> file; // 묶음 파일이 올라가 있으면 거기서 (docs/PACKAGE_PROTECTION.md)
    if (!Vfs::ReadFile(path, file)) return false;
    const size_t size = file.size();
    const uint8_t* bytes = file.data();
    bool ok = false;
    if (size >= 12 && std::memcmp(bytes, kMagic, 8) == 0) {
        uint32_t jsonLen = 0;
        std::memcpy(&jsonLen, bytes + 8, 4);
        if (12ull + jsonLen <= size) {
            header = json::parse(reinterpret_cast<const char*>(bytes + 12), reinterpret_cast<const char*>(bytes + 12 + jsonLen), nullptr, false);
            blob.assign(bytes + 12 + jsonLen, bytes + size);
            ok = !header.is_discarded();
        }
    } else {
        header = json::parse(reinterpret_cast<const char*>(bytes), reinterpret_cast<const char*>(bytes + size), nullptr, false);
        blob.clear();
        ok = !header.is_discarded();
    }
    return ok;
}

// 헤더만 (목록 작성용) — 바이너리 컨테이너는 앞부분만 읽는다
bool ReadAssetHeader(const std::string& path, json& header)
{
    if (Vfs::IsProtectedPath(path)) { // 묶음 파일은 파일 단위로 복호하므로 통째로 읽는다
        std::vector<uint8_t> blob;
        return ReadAssetFile(path, header, blob);
    }
    SDL_IOStream* io = SDL_IOFromFile(path.c_str(), "rb");
    if (!io) return false;
    char magic[8] = {};
    bool ok = false;
    if (SDL_ReadIO(io, magic, 8) == 8 && std::memcmp(magic, kMagic, 8) == 0) {
        uint32_t len = 0;
        if (SDL_ReadIO(io, &len, 4) == 4 && len < 64u * 1024 * 1024) {
            std::string s(len, '\0');
            if (SDL_ReadIO(io, s.data(), len) == len) {
                header = json::parse(s, nullptr, false);
                ok = !header.is_discarded();
            }
        }
        SDL_CloseIO(io);
        return ok;
    }
    SDL_CloseIO(io);
    std::vector<uint8_t> blob;
    return ReadAssetFile(path, header, blob);
}

void ScanDir(const std::string& dir, const std::string& rel)
{
    struct Ctx { std::string dir, rel; std::vector<std::string> files, dirs; } ctx{ dir, rel, {}, {} };
    SDL_EnumerateDirectory(
        dir.c_str(),
        [](void* ud, const char*, const char* fname) -> SDL_EnumerationResult {
            auto* c = static_cast<Ctx*>(ud);
            const std::string full = c->dir + "/" + fname;
            SDL_PathInfo info{};
            if (SDL_GetPathInfo(full.c_str(), &info)) {
                if (info.type == SDL_PATHTYPE_DIRECTORY) c->dirs.push_back(fname);
                else c->files.push_back(fname);
            }
            return SDL_ENUM_CONTINUE;
        },
        &ctx);
    for (const std::string& f : ctx.files) {
        const size_t dot = f.find_last_of('.');
        if (dot == std::string::npos) continue;
        const AssetType t = AssetTypeFromExtension(f.c_str() + dot);
        if (t == AssetType::Unknown) continue;
        const std::string full = dir + "/" + f;
        json h;
        if (!ReadAssetHeader(full, h)) {
            CE_LOGW(Asset, "애셋 헤더를 읽지 못함: %s", full.c_str());
            continue;
        }
        AssetManager::Entry e;
        e.guid = detail::JsonValue(h, "guid", "");
        e.path = full;
        e.name = f.substr(0, dot);
        e.relDir = rel;
        e.type = t;
        e.skeleton = detail::JsonValue(detail::JsonMember(h, "data"), "skeleton", "");
        if (e.guid.empty()) continue;
        g_entries.push_back(std::move(e));
    }
    for (const std::string& d : ctx.dirs) ScanDir(dir + "/" + d, rel.empty() ? d : rel + "/" + d);
}
} // namespace

void AssetManager::Initialize(const std::string& contentDir)
{
    InstallGcHooks();
    g_contentDir = Normalize(contentDir);
    // 패키지된 게임은 매니페스트로 (모바일 애셋 폴더는 탐색이 안 될 수 있다)
    if (LoadManifest(g_contentDir + "/manifest.json")) return;
    if (Vfs::IsMounted()) { // 묶음 파일을 쓰는데 매니페스트가 없으면 디스크를 훑지 않는다
        CE_LOGE(Asset, "묶음 파일에 애셋 매니페스트가 없음 — 애셋 목록 비어 있음");
        g_entries.clear();
        return;
    }
    SDL_CreateDirectory(g_contentDir.c_str());
    Rescan();
}

void AssetManager::Rescan()
{
    g_entries.clear();
    g_failed.clear();
    if (!g_contentDir.empty()) ScanDir(g_contentDir, "");
    std::sort(g_entries.begin(), g_entries.end(), [](const Entry& a, const Entry& b) {
        return a.relDir != b.relDir ? a.relDir < b.relDir : (a.type != b.type ? a.type < b.type : a.name < b.name);
    });
}

const std::string& AssetManager::ContentDir() { return g_contentDir; }
const std::vector<AssetManager::Entry>& AssetManager::Entries() { return g_entries; }

const AssetManager::Entry* AssetManager::Find(const std::string& guid)
{
    for (const Entry& e : g_entries)
        if (e.guid == guid) return &e;
    return nullptr;
}

const AssetManager::Entry* AssetManager::FindByPath(const std::string& path)
{
    const std::string p = Normalize(path);
    for (const Entry& e : g_entries)
        if (e.path == p) return &e;
    return nullptr;
}

std::string AssetManager::NewGuid()
{
    static std::mt19937_64 rng(SDL_GetPerformanceCounter() ^ 0xA5A5F00DCAFEull);
    char buf[40];
    SDL_snprintf(buf, sizeof(buf), "%016llx%016llx", static_cast<unsigned long long>(rng()), static_cast<unsigned long long>(rng()));
    return buf;
}

void AssetManager::SetSoundDecoder(bool (*decoder)(SoundAsset&)) { g_soundDecoder = decoder; }

void AssetManager::Cache(const std::shared_ptr<Asset>& a) { PutInCache(a); }

std::shared_ptr<Asset> AssetManager::Load(const std::string& guid)
{
    if (guid.empty()) return nullptr;
    if (auto it = g_cache.find(guid); it != g_cache.end()) {
        GC::MarkAlive(it->second.get()); // 읽기 장벽: 증분 GC 도중 실제로 쓰인 애셋은 이번 주기에 살린다
        return it->second;
    }
    const Entry* e = Find(guid);
    if (!e) return nullptr;
    // 이전에 실패한 애셋은 파일이 바뀌지 않았으면 다시 읽지 않는다
    const SDL_Time mtime = FileModifyTime(e->path);
    if (auto it = g_failed.find(guid); it != g_failed.end()) {
        if (it->second == mtime) return nullptr;
        g_failed.erase(it);
    }
    auto fail = [&](const char* what) -> std::shared_ptr<Asset> {
        CE_LOGE(Asset, "%s: %s", what, e->path.c_str());
        g_failed[guid] = mtime;
        return nullptr;
    };
    const Uint64 loadStart = SDL_GetTicksNS();
    CE_LOGD(Asset, "로드 시작: %s (%s)", e->name.c_str(), guid.c_str());
    Crash::Breadcrumb("Asset", "load " + e->name);
    json header;
    std::vector<uint8_t> blob;
    if (!ReadAssetFile(e->path, header, blob)) return fail("애셋 읽기 실패");
    const TypeInfo* type = TypeRegistry::Find(detail::JsonValue(header, "class", ""));
    if (!type || !type->factory || !type->IsA(Asset::StaticType())) return fail("애셋 클래스를 알 수 없음");
    std::shared_ptr<Asset> a(static_cast<Asset*>(type->factory()));
    // 확장자(목록의 type)와 헤더 class 가 다르면 거부: 호출부가 목록 type 을 믿고 캐스팅하므로 타입 혼동이 된다
    if (e->type != AssetType::Unknown && a->Type() != e->type) return fail("애셋 확장자와 클래스가 다름");
    a->guid = guid;
    a->name = e->name;
    a->path = e->path;
    // 손상된 파일의 형식 오류(예외)로 에디터·게임이 죽지 않게 한다
    try {
        const json& dataJson = detail::JsonMember(header, "data");
        const std::string data = dataJson.is_null() ? "{}" : dataJson.dump(-1, ' ', false, json::error_handler_t::replace);
        if (!a->ReadData(data, blob.data(), blob.size())) return fail("애셋 데이터 해석 실패");
    } catch (const std::exception& ex) {
        CE_LOGE(Asset, "애셋 데이터 예외 (%s)", ex.what());
        return fail("애셋 데이터 해석 실패");
    }
    if (auto* s = a->Cast<SoundAsset>(); s && g_soundDecoder) g_soundDecoder(*s);
    PutInCache(a);
    CE_LOGD(Asset, "로드 완료: %s [%s] %.1fms", e->name.c_str(), a->GetType().name, static_cast<double>(SDL_GetTicksNS() - loadStart) * 1e-6);
    return a;
}

bool AssetManager::Save(Asset& a)
{
    if (a.path.empty() || a.guid.empty()) return false;
    std::string data;
    std::vector<uint8_t> blob;
    a.WriteData(data, blob);
    json header;
    header["format"] = "CustomEngine.Asset";
    header["class"] = a.GetType().name;
    header["guid"] = a.guid;
    header["data"] = json::parse(data, nullptr, false);
    bool ok;
    if (blob.empty()) {
        ok = detail::WriteTextFile(a.path, header.dump(2, ' ', false, json::error_handler_t::replace));
    } else {
        // 바이너리 컨테이너: 매직 + JSON 길이 + JSON + 블롭. 임시 파일에 다 쓴 뒤 교체 (쓰다 실패해도 기존 파일 보존)
        const std::string h = header.dump(-1, ' ', false, json::error_handler_t::replace);
        const uint32_t len = static_cast<uint32_t>(h.size());
        ok = detail::WriteFileAtomic(a.path, { { kMagic, 8 }, { &len, 4 }, { h.data(), h.size() }, { blob.data(), blob.size() } });
    }
    if (!ok) {
        CE_LOGE(Asset, "애셋 저장 실패: %s", a.path.c_str());
        return false;
    }
    g_failed.erase(a.guid);
    if (!FindByPath(a.path) || !Find(a.guid)) Rescan();
    return true;
}

bool AssetManager::CreateImpl(Asset& a, const std::string& relDir, const std::string& name)
{
    std::string dir = g_contentDir + (relDir.empty() ? "" : "/" + relDir);
    SDL_CreateDirectory(dir.c_str());
    // 같은 이름이 있으면 번호를 붙인다
    std::string finalName = name;
    for (int n = 1; SDL_GetPathInfo((dir + "/" + finalName + AssetTypeExtension(a.Type())).c_str(), nullptr); ++n)
        finalName = name + "_" + std::to_string(n);
    a.guid = NewGuid();
    a.name = finalName;
    a.path = dir + "/" + finalName + AssetTypeExtension(a.Type());
    if (!Save(a)) return false;
    return true;
}

void AssetManager::Unload(const std::string& guid)
{
    g_failed.erase(guid); // guid 가 캐시된 애셋의 멤버일 수 있으니 캐시 제거보다 먼저
    g_cache.erase(guid);
}
void AssetManager::ClearCache()
{
    g_cache.clear();
    g_failed.clear();
}

bool AssetManager::Delete(const std::string& guid)
{
    const Entry* e = Find(guid);
    if (!e) return false;
    const std::string path = e->path;
    g_failed.erase(guid);
    g_cache.erase(guid);
    const bool ok = SDL_RemovePath(path.c_str());
    Rescan();
    if (ok) CE_LOGI(Asset, "애셋 삭제: %s", path.c_str());
    return ok;
}

bool AssetManager::Rename(const std::string& guid, const std::string& newName)
{
    const Entry* e = Find(guid);
    if (!e || newName.empty()) return false;
    const std::string dir = e->path.substr(0, e->path.find_last_of('/'));
    const std::string to = dir + "/" + newName + AssetTypeExtension(e->type);
    if (SDL_GetPathInfo(to.c_str(), nullptr)) return false;
    if (!SDL_RenamePath(e->path.c_str(), to.c_str())) return false;
    if (auto it = g_cache.find(guid); it != g_cache.end()) {
        it->second->path = to;
        it->second->name = newName;
    }
    Rescan();
    return true;
}

} // namespace ce

// ─── 텍스처·머티리얼 ────────────────────────────────────────────────────────

namespace ce {

CE_IMPLEMENT_CLASS(TextureAsset, "텍스처")
{
    type.hiddenInEditor = true;
    type.Property(&TextureAsset::srgb, "srgb", "색 데이터(sRGB)").Tooltip("베이스 컬러·발광 맵은 켜고, 노멀·ORM 맵은 끈다");
    type.Property(&TextureAsset::generateMips, "generateMips", "밉맵 생성");
}

CE_IMPLEMENT_CLASS(MaterialAsset, "머티리얼")
{
    type.hiddenInEditor = true;
    type.Property(&MaterialAsset::baseColor, "baseColor", "베이스 컬러").Category("베이스");
    type.Property(&MaterialAsset::baseColorMap, "baseColorMap", "베이스 컬러 맵").Accepts(AssetType::Texture).Category("베이스");
    type.Property(&MaterialAsset::tiling, "tiling", "UV 반복").Speed(0.01f).Category("베이스");
    type.Property(&MaterialAsset::metallic, "metallic", "금속성").Range(0.0f, 1.0f).Speed(0.01f).Category("표면");
    type.Property(&MaterialAsset::roughness, "roughness", "거칠기").Range(0.02f, 1.0f).Speed(0.01f).Category("표면");
    type.Property(&MaterialAsset::ormMap, "ormMap", "ORM 맵 (차폐·거칠기·금속)").Accepts(AssetType::Texture).Category("표면");
    type.Property(&MaterialAsset::normalMap, "normalMap", "노멀 맵").Accepts(AssetType::Texture).Category("표면");
    type.Property(&MaterialAsset::normalStrength, "normalStrength", "노멀 세기").Range(0.0f, 4.0f).Speed(0.01f).Category("표면");
    type.Property(&MaterialAsset::normalGreenDown, "normalGreenDown", "DirectX 노멀맵(초록 아래)").Category("표면");
    type.Property(&MaterialAsset::emissive, "emissive", "발광 색").Category("발광");
    type.Property(&MaterialAsset::emissiveIntensity, "emissiveIntensity", "발광 세기").Range(0.0f, 100.0f).Speed(0.05f).Category("발광");
    type.Property(&MaterialAsset::emissiveMap, "emissiveMap", "발광 맵").Accepts(AssetType::Texture).Category("발광");
    type.Property(&MaterialAsset::unlit, "unlit", "조명 없음(언릿)").Category("발광");
}

namespace {
std::string TextureMetaJson(const TextureAsset& t)
{
    json j;
    detail::WriteProperties(t, j);
    j["width"] = t.width;
    j["height"] = t.height;
    if (!t.slices.empty()) {
        json arr = json::array();
        for (const SpriteSlice& s : t.slices)
            arr.push_back({ { "name", s.name }, { "rect", { s.x, s.y, s.w, s.h } }, { "pivot", { s.pivot.x, s.pivot.y } },
                            { "border", { s.borderL, s.borderB, s.borderR, s.borderT } } });
        j["slices"] = std::move(arr);
    }
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}
} // namespace

void TextureAsset::WriteData(std::string& jsonData, std::vector<uint8_t>& blob) const
{
    jsonData = TextureMetaJson(*this);
    blob = pixels;
}

std::string TextureAsset::UndoState() const
{
    return TextureMetaJson(*this); // WriteData 의 JSON 부분 (픽셀은 편집기에서 바뀌지 않으므로 빼고)
}

namespace {
// 슬라이스 목록 읽기 (텍스처 밖으로 나가는 부분은 잘라 낸다)
std::vector<SpriteSlice> ParseSlices(const json& j, uint32_t width, uint32_t height)
{
    std::vector<SpriteSlice> out;
    auto it = j.find("slices");
    if (it == j.end() || !it->is_array()) return out;
    for (const json& e : *it) {
        if (!e.is_object()) continue;
        SpriteSlice s;
        s.name = e.value("name", std::string());
        if (auto r = e.find("rect"); r != e.end() && r->is_array() && r->size() == 4 && (*r)[0].is_number_integer()) {
            s.x = (*r)[0].get<int>(); s.y = (*r)[1].get<int>(); s.w = (*r)[2].get<int>(); s.h = (*r)[3].get<int>();
        }
        if (auto pv = e.find("pivot"); pv != e.end() && pv->is_array() && pv->size() == 2 && (*pv)[0].is_number())
            s.pivot = { (*pv)[0].get<float>(), (*pv)[1].get<float>() };
        if (auto b = e.find("border"); b != e.end() && b->is_array() && b->size() == 4 && (*b)[0].is_number_integer()) {
            s.borderL = (*b)[0].get<int>(); s.borderB = (*b)[1].get<int>(); s.borderR = (*b)[2].get<int>(); s.borderT = (*b)[3].get<int>();
        }
        s.x = std::clamp(s.x, 0, static_cast<int>(width));
        s.y = std::clamp(s.y, 0, static_cast<int>(height));
        s.w = std::clamp(s.w, 0, static_cast<int>(width) - s.x);
        s.h = std::clamp(s.h, 0, static_cast<int>(height) - s.y);
        if (s.w > 0 && s.h > 0) out.push_back(std::move(s));
    }
    return out;
}
} // namespace

bool TextureAsset::RestoreUndoState(const std::string& state)
{
    // 픽셀·크기는 그대로 두고 속성·슬라이스만 되돌린다 (그 사이 원본을 다시 가져와 크기가 바뀌었어도 픽셀이 깨지지 않게)
    json j = json::parse(state, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    std::vector<SpriteSlice> restored = ParseSlices(j, width, height);
    j.erase("width");
    j.erase("height");
    detail::ReadProperties(*this, j);
    slices = std::move(restored);
    ++revision;
    return true;
}

bool TextureAsset::ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    const uint32_t w = detail::JsonValue(j, "width", 0u);
    const uint32_t h = detail::JsonValue(j, "height", 0u);
    if (w && h > SIZE_MAX / 4 / w) return false; // 크기 곱 넘침
    const size_t need = static_cast<size_t>(w) * h * 4;
    if (blobSize < need) return false; // 실패하면 아무것도 바꾸지 않는다
    detail::ReadProperties(*this, j);
    width = w;
    height = h;
    pixels.assign(blob, blob + need);
    slices = ParseSlices(j, width, height);
    ++revision;
    return true;
}

int TextureAsset::FindSlice(const std::string& sliceName) const
{
    for (size_t i = 0; i < slices.size(); ++i)
        if (slices[i].name == sliceName) return static_cast<int>(i);
    return -1;
}

bool TextureAsset::IsRectEmpty(int x, int y, int w, int h, int alphaThreshold) const
{
    for (int yy = std::max(y, 0); yy < std::min(y + h, static_cast<int>(height)); ++yy)
        for (int xx = std::max(x, 0); xx < std::min(x + w, static_cast<int>(width)); ++xx)
            if (pixels[(static_cast<size_t>(yy) * width + xx) * 4 + 3] > alphaThreshold) return false;
    return true;
}

int TextureAsset::SliceGrid(int cellW, int cellH, int offsetX, int offsetY, int padX, int padY, bool skipEmpty)
{
    slices.clear();
    // 음수 간격·오프셋이나 거대한 값은 무한 루프·범위 밖 접근이 되므로 거르고, 계산은 64비트로 한다
    if (cellW <= 0 || cellH <= 0 || offsetX < 0 || offsetY < 0 || padX < 0 || padY < 0 || !width || !height) {
        ++revision;
        return 0;
    }
    const int64_t W = width, H = height;
    const int64_t stepX = static_cast<int64_t>(cellW) + padX, stepY = static_cast<int64_t>(cellH) + padY; // 항상 1 이상
    int n = 0;
    for (int64_t y = offsetY; y + cellH <= H; y += stepY)
        for (int64_t x = offsetX; x + cellW <= W; x += stepX) {
            if (skipEmpty && IsRectEmpty(static_cast<int>(x), static_cast<int>(y), cellW, cellH)) continue;
            SpriteSlice s;
            s.name = name + "_" + std::to_string(n++);
            s.x = static_cast<int>(x); s.y = static_cast<int>(y); s.w = cellW; s.h = cellH;
            slices.push_back(std::move(s));
        }
    ++revision;
    return n;
}

int TextureAsset::SliceAuto(int minSize, int alphaThreshold)
{
    slices.clear();
    if (!width || !height) return 0;
    const int W = static_cast<int>(width), H = static_cast<int>(height);
    std::vector<uint8_t> seen(static_cast<size_t>(W) * H, 0);
    std::vector<int> stack;
    struct R { int x0, y0, x1, y1; };
    std::vector<R> rects;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const size_t i = static_cast<size_t>(y) * W + x;
            if (seen[i] || pixels[i * 4 + 3] <= alphaThreshold) continue;
            // 8방향으로 이어진 불투명 픽셀 덩어리
            R r{ x, y, x, y };
            stack.assign(1, static_cast<int>(i));
            seen[i] = 1;
            while (!stack.empty()) {
                const int k = stack.back();
                stack.pop_back();
                const int kx = k % W, ky = k / W;
                r = { std::min(r.x0, kx), std::min(r.y0, ky), std::max(r.x1, kx), std::max(r.y1, ky) };
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = kx + dx, ny = ky + dy;
                        if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                        const size_t ni = static_cast<size_t>(ny) * W + nx;
                        if (seen[ni] || pixels[ni * 4 + 3] <= alphaThreshold) continue;
                        seen[ni] = 1;
                        stack.push_back(static_cast<int>(ni));
                    }
            }
            if (r.x1 - r.x0 + 1 >= minSize && r.y1 - r.y0 + 1 >= minSize) rects.push_back(r);
        }
    // 줄 묶기: 위쪽 기준으로 정렬한 뒤 앞 덩어리와 높이가 겹치면 같은 줄 → 줄마다 왼→오른 (애니메이션 칸 순서)
    std::sort(rects.begin(), rects.end(), [](const R& a, const R& b) { return a.y0 != b.y0 ? a.y0 < b.y0 : a.x0 < b.x0; });
    for (size_t start = 0; start < rects.size();) {
        size_t end = start + 1;
        int rowBottom = rects[start].y1;
        while (end < rects.size() && rects[end].y0 <= rowBottom) rowBottom = std::max(rowBottom, rects[end++].y1);
        std::sort(rects.begin() + static_cast<std::ptrdiff_t>(start), rects.begin() + static_cast<std::ptrdiff_t>(end),
                  [](const R& a, const R& b) { return a.x0 < b.x0; });
        start = end;
    }
    int n = 0;
    for (const R& r : rects) {
        SpriteSlice s;
        s.name = name + "_" + std::to_string(n++);
        s.x = r.x0; s.y = r.y0; s.w = r.x1 - r.x0 + 1; s.h = r.y1 - r.y0 + 1;
        slices.push_back(std::move(s));
    }
    ++revision;
    return n;
}

int TextureAsset::SliceSingle()
{
    slices.clear();
    if (!width || !height) return 0;
    SpriteSlice s;
    s.name = name;
    s.w = static_cast<int>(width);
    s.h = static_cast<int>(height);
    slices.push_back(std::move(s));
    ++revision;
    return 1;
}

} // namespace ce

// ─── 매니페스트 (패키지·모바일: 폴더 탐색 없이 목록을 읽는다) ─────────────────

namespace ce {

bool AssetManager::WriteManifest(const std::string& path)
{
    json arr = json::array();
    for (const Entry& e : g_entries) {
        std::string rel = e.path;
        if (rel.compare(0, g_contentDir.size(), g_contentDir) == 0) rel = rel.substr(g_contentDir.size() + 1);
        arr.push_back({ { "guid", e.guid }, { "path", rel }, { "name", e.name }, { "dir", e.relDir }, { "type", static_cast<int>(e.type) }, { "skeleton", e.skeleton } });
    }
    return detail::WriteTextFile(path, json{ { "format", "CustomEngine.Manifest" }, { "assets", arr } }.dump(1, ' ', false, json::error_handler_t::replace));
}

bool AssetManager::LoadManifest(const std::string& path)
{
    std::string text;
    if (!detail::ReadTextFile(path, text)) return false;
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || detail::JsonValue(j, "format", "") != "CustomEngine.Manifest") return false;
    g_entries.clear();
    g_failed.clear();
    try {
        for (const json& a : detail::JsonArray(j, "assets")) {
            if (!a.is_object()) continue;
            Entry e;
            e.guid = detail::JsonValue(a, "guid", "");
            e.path = g_contentDir + "/" + detail::JsonValue(a, "path", "");
            e.name = detail::JsonValue(a, "name", "");
            e.relDir = detail::JsonValue(a, "dir", "");
            e.type = static_cast<AssetType>(detail::JsonValue(a, "type", 0));
            e.skeleton = detail::JsonValue(a, "skeleton", "");
            if (e.guid.empty()) continue;
            g_entries.push_back(std::move(e));
        }
    } catch (const nlohmann::json::exception& ex) {
        CE_LOGE(Asset, "애셋 매니페스트 형식 오류 %s: %s", path.c_str(), ex.what());
        g_entries.clear();
        return false;
    }
    CE_LOGI(Asset, "애셋 매니페스트: %zu개", g_entries.size());
    return true;
}

} // namespace ce
