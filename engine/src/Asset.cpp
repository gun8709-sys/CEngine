#include "ce/Asset.h"
#include "ce/Log.h"
#include "JsonUtil.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>
#include <random>
#include <unordered_map>

namespace ce {

using detail::json;

// ─── 리플렉션 등록 ───────────────────────────────────────────────────────────

CE_IMPLEMENT_CLASS(Asset, "애셋") { type.hiddenInEditor = true; }
CE_IMPLEMENT_CLASS(MeshAsset, "메시") { type.hiddenInEditor = true; }
CE_IMPLEMENT_CLASS(SkeletonAsset, "스켈레톤") { type.hiddenInEditor = true; }
CE_IMPLEMENT_CLASS(AnimClipAsset, "애니메이션") { type.hiddenInEditor = true; }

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
    jsonData = j.dump();
}

bool Asset::ReadData(const std::string& jsonData, const uint8_t*, size_t)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded()) return false;
    detail::ReadProperties(*this, j);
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
    if (j.contains("t")) detail::JsonToFloats(j["t"], t.t.Data(), 3);
    if (j.contains("r")) detail::JsonToFloats(j["r"], &t.r.x, 4);
    if (j.contains("s")) detail::JsonToFloats(j["s"], t.s.Data(), 3);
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
    const size_t bytes = count * sizeof(T);
    if (static_cast<size_t>(end - p) < bytes) return false;
    v.resize(count);
    if (bytes) std::memcpy(v.data(), p, bytes);
    p += bytes;
    return true;
}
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
    jsonData = j.dump(1);
    AppendBlob(blob, vertices);
    AppendBlob(blob, indices);
    AppendBlob(blob, inverseBind);
}

bool MeshAsset::ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded()) return false;
    skeleton.guid = j.value("skeleton", std::string());
    detail::JsonToFloats(j["boundsMin"], boundsMin.Data(), 3);
    detail::JsonToFloats(j["boundsMax"], boundsMax.Data(), 3);
    submeshes.clear();
    for (const json& s : j["submeshes"]) {
        SubMesh sm;
        sm.name = s.value("name", std::string());
        sm.indexStart = s.value("start", 0u);
        sm.indexCount = s.value("count", 0u);
        sm.material = s.value("material", std::string());
        detail::JsonToFloats(s["color"], sm.color.Data(), 4);
        submeshes.push_back(sm);
    }
    lods.clear();
    if (j.contains("lods"))
        for (const json& lj : j["lods"]) {
            Lod l;
            l.screenSize = lj.value("screen", 0.0f);
            size_t si = 0;
            for (const json& r : lj["ranges"]) {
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
    return ReadBlob(p, end, vertices, j.value("vertexCount", size_t(0))) && ReadBlob(p, end, indices, j.value("indexCount", size_t(0))) &&
           ReadBlob(p, end, inverseBind, j.value("inverseBindCount", size_t(0)));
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
    jsonData = json{ { "bones", arr } }.dump(1);
}

bool SkeletonAsset::ReadData(const std::string& jsonData, const uint8_t*, size_t)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded()) return false;
    bones.clear();
    for (const json& bj : j["bones"]) {
        Bone b;
        b.name = bj.value("name", std::string());
        b.parent = bj.value("parent", -1);
        b.bindLocal = TransformFromJson(bj);
        bones.push_back(b);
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
    jsonData = j.dump(1);
    AppendBlob(blob, keys);
}

bool AnimClipAsset::ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded()) return false;
    skeleton.guid = j.value("skeleton", std::string());
    duration = j.value("duration", 0.0f);
    frameRate = j.value("frameRate", 30.0f);
    frameCount = j.value("frameCount", 0u);
    trackBones = j.value("tracks", std::vector<std::string>());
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
    const uint32_t f0 = static_cast<uint32_t>(f);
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
bool (*g_soundDecoder)(SoundAsset&) = nullptr;

std::string Normalize(std::string p)
{
    std::replace(p.begin(), p.end(), '\\', '/');
    return p;
}

// 파일 → (헤더 JSON, 블롭)
bool ReadAssetFile(const std::string& path, json& header, std::vector<uint8_t>& blob)
{
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) return false;
    const auto* bytes = static_cast<const uint8_t*>(data);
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
    SDL_free(data);
    return ok;
}

// 헤더만 (목록 작성용) — 바이너리 컨테이너는 앞부분만 읽는다
bool ReadAssetHeader(const std::string& path, json& header)
{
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
            CE_LOG_WARN("애셋 헤더를 읽지 못함: %s", full.c_str());
            continue;
        }
        AssetManager::Entry e;
        e.guid = h.value("guid", std::string());
        e.path = full;
        e.name = f.substr(0, dot);
        e.relDir = rel;
        e.type = t;
        if (h.contains("data") && h["data"].is_object()) e.skeleton = h["data"].value("skeleton", std::string());
        if (e.guid.empty()) continue;
        g_entries.push_back(std::move(e));
    }
    for (const std::string& d : ctx.dirs) ScanDir(dir + "/" + d, rel.empty() ? d : rel + "/" + d);
}
} // namespace

void AssetManager::Initialize(const std::string& contentDir)
{
    g_contentDir = Normalize(contentDir);
    // 패키지된 게임은 매니페스트로 (모바일 애셋 폴더는 탐색이 안 될 수 있다)
    if (LoadManifest(g_contentDir + "/manifest.json")) return;
    SDL_CreateDirectory(g_contentDir.c_str());
    Rescan();
}

void AssetManager::Rescan()
{
    g_entries.clear();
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

void AssetManager::Cache(const std::shared_ptr<Asset>& a) { g_cache[a->guid] = a; }

std::shared_ptr<Asset> AssetManager::Load(const std::string& guid)
{
    if (guid.empty()) return nullptr;
    if (auto it = g_cache.find(guid); it != g_cache.end()) return it->second;
    const Entry* e = Find(guid);
    if (!e) return nullptr;
    json header;
    std::vector<uint8_t> blob;
    if (!ReadAssetFile(e->path, header, blob)) {
        CE_LOG_ERROR("애셋 읽기 실패: %s", e->path.c_str());
        return nullptr;
    }
    const TypeInfo* type = TypeRegistry::Find(header.value("class", std::string()));
    if (!type || !type->factory || !type->IsA(Asset::StaticType())) {
        CE_LOG_ERROR("애셋 클래스를 알 수 없음: %s", e->path.c_str());
        return nullptr;
    }
    std::shared_ptr<Asset> a(static_cast<Asset*>(type->factory()));
    a->guid = guid;
    a->name = e->name;
    a->path = e->path;
    const std::string data = header.contains("data") ? header["data"].dump() : "{}";
    if (!a->ReadData(data, blob.data(), blob.size())) {
        CE_LOG_ERROR("애셋 데이터 해석 실패: %s", e->path.c_str());
        return nullptr;
    }
    if (auto* s = a->Cast<SoundAsset>(); s && g_soundDecoder) g_soundDecoder(*s);
    g_cache[guid] = a;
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
        ok = detail::WriteTextFile(a.path, header.dump(2));
    } else {
        const std::string h = header.dump();
        detail::EnsureWritable(a.path);
        SDL_IOStream* io = SDL_IOFromFile(a.path.c_str(), "wb");
        ok = io != nullptr;
        if (io) {
            const uint32_t len = static_cast<uint32_t>(h.size());
            ok = SDL_WriteIO(io, kMagic, 8) == 8 && SDL_WriteIO(io, &len, 4) == 4 && SDL_WriteIO(io, h.data(), h.size()) == h.size() &&
                 SDL_WriteIO(io, blob.data(), blob.size()) == blob.size();
            SDL_CloseIO(io);
        }
    }
    if (!ok) {
        CE_LOG_ERROR("애셋 저장 실패: %s", a.path.c_str());
        return false;
    }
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

void AssetManager::Unload(const std::string& guid) { g_cache.erase(guid); }
void AssetManager::ClearCache() { g_cache.clear(); }

bool AssetManager::Delete(const std::string& guid)
{
    const Entry* e = Find(guid);
    if (!e) return false;
    const std::string path = e->path;
    g_cache.erase(guid);
    const bool ok = SDL_RemovePath(path.c_str());
    Rescan();
    if (ok) CE_LOG_INFO("애셋 삭제: %s", path.c_str());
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

void TextureAsset::WriteData(std::string& jsonData, std::vector<uint8_t>& blob) const
{
    json j;
    detail::WriteProperties(*this, j);
    j["width"] = width;
    j["height"] = height;
    jsonData = j.dump();
    blob = pixels;
}

bool TextureAsset::ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize)
{
    json j = json::parse(jsonData, nullptr, false);
    if (j.is_discarded()) return false;
    detail::ReadProperties(*this, j);
    width = j.value("width", 0u);
    height = j.value("height", 0u);
    const size_t need = static_cast<size_t>(width) * height * 4;
    if (blobSize < need) return false;
    pixels.assign(blob, blob + need);
    ++revision;
    return true;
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
    return detail::WriteTextFile(path, json{ { "format", "CustomEngine.Manifest" }, { "assets", arr } }.dump(1));
}

bool AssetManager::LoadManifest(const std::string& path)
{
    std::string text;
    if (!detail::ReadTextFile(path, text)) return false;
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || j.value("format", std::string()) != "CustomEngine.Manifest") return false;
    g_entries.clear();
    for (const json& a : j["assets"]) {
        Entry e;
        e.guid = a.value("guid", std::string());
        e.path = g_contentDir + "/" + a.value("path", std::string());
        e.name = a.value("name", std::string());
        e.relDir = a.value("dir", std::string());
        e.type = static_cast<AssetType>(a.value("type", 0));
        e.skeleton = a.value("skeleton", std::string());
        g_entries.push_back(std::move(e));
    }
    CE_LOG_INFO("애셋 매니페스트: %zu개", g_entries.size());
    return true;
}

} // namespace ce
