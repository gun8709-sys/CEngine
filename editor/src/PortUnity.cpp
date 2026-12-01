// Unity 프로젝트 폴더 → CustomEngine 애셋·씬 (docs/PORTING.md)
#include "Porting.h"
#include "PortingCommon.h"
#include "UnityYaml.h"

#include "FbxImporter.h"
#include "TextureImporter.h"

#include "ce/Components.h"
#include "ce/CrashReporter.h"
#include "ce/GameObject.h"
#include "ce/Log.h"
#include "ce/MediaComponents.h"
#include "ce/Physics2D.h"
#include "ce/Sprite2D.h"
#include "ce/UI.h"
#include "ce/World.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>

namespace ce::editor {

using namespace port;
using unity::YDoc;
using unity::YNode;

namespace {

namespace fs = std::filesystem;

constexpr const char* kBuiltinExtra = "0000000000000000e000000000000000";   // 기본 도형 메시
constexpr const char* kBuiltinDefault = "0000000000000000f000000000000000"; // 기본 셰이더·머티리얼
constexpr int64_t kFileIdMask = 0x7FFFFFFFFFFFFFFFll;

// Unity 클래스 ID (https://docs.unity3d.com/Manual/ClassIDReference.html)
enum UClass : int
{
    kGameObject = 1, kTransform = 4, kCamera = 20, kMeshRenderer = 23, kMeshFilter = 33, kRigidbody = 54, kMeshCollider = 64,
    kBoxCollider = 65, kAudioSource = 82, kAnimator = 95, kLight = 108, kAnimation = 111, kMonoBehaviour = 114,
    kSphereCollider = 135, kCapsuleCollider = 136, kSkinnedMeshRenderer = 137, kSpriteRenderer = 212, kRectTransform = 224,
    kRigidbody2D = 50, kCircleCollider2D = 58, kPolygonCollider2D = 60, kBoxCollider2D = 61, kCapsuleCollider2D = 70,
    kPrefabInstance = 1001, kSceneRoots = 1660057539,
};

const char* ClassName(int id)
{
    switch (id) {
    case kRigidbody: return "Rigidbody";
    case kMeshCollider: return "MeshCollider";
    case kSphereCollider: return "SphereCollider";
    case kCapsuleCollider: return "CapsuleCollider";
    case kPolygonCollider2D: return "PolygonCollider2D";
    case kAnimation: return "Animation(레거시)";
    case 92: return "GUILayer";
    case 81: return "AudioListener";
    case 102: return "TextMesh";
    case 119: return "Projector";
    case 120: return "LineRenderer";
    case 96: return "TrailRenderer";
    case 198: return "ParticleSystem";
    case 199: return "ParticleSystemRenderer";
    case 205: return "LODGroup";
    case 223: return "Canvas";
    case 222: return "CanvasRenderer";
    case 225: return "CanvasGroup";
    case 1839735485: return "Tilemap";
    case 483693784: return "TilemapRenderer";
    case 156049354: return "Grid";
    case 195: return "NavMeshAgent";
    case 143: return "CharacterController";
    case 154: return "TerrainCollider";
    case 218: return "Terrain";
    case 226: return "BillboardRenderer";
    case 1773428102: return "ParentConstraint";
    case 330: return "SpriteMask";
    case 210: return "SortingGroup";
    default: return nullptr;
    }
}

struct UComp
{
    int     classId = 0;
    int64_t id = 0;
    YNode   body;
};

struct PNode
{
    std::string name = "GameObject";
    std::string tag;
    bool        active = true;
    YNode       tr;                // Transform 본문 (m_LocalPosition 등)
    int         trClass = 4;       // 4 Transform, 224 RectTransform (UI)
    std::vector<int64_t> trIds, goIds;
    std::vector<UComp> comps;
    std::vector<std::unique_ptr<PNode>> children;
    std::string modelGuid;         // FBX 모델 인스턴스 루트면 그 GUID (안쪽은 펼치지 않는다)

    std::unique_ptr<PNode> Clone() const
    {
        auto n = std::make_unique<PNode>();
        n->name = name; n->tag = tag; n->active = active; n->tr = tr; n->trClass = trClass; n->trIds = trIds; n->goIds = goIds; n->comps = comps; n->modelGuid = modelGuid;
        for (const auto& c : children) n->children.push_back(c->Clone());
        return n;
    }
    template <class F> void Each(F&& f)
    {
        f(*this);
        for (auto& c : children) c->Each(f);
    }
};

using Roots = std::vector<std::unique_ptr<PNode>>;

struct TexInfo
{
    std::string guid; // 엔진 텍스처
    float ppu = 100.0f;
    bool  point = false;
    Vec2  pivot{ 0.5f, 0.5f };
    std::map<int64_t, std::string> spriteById; // 스프라이트 fileID → 슬라이스 이름
    std::map<std::string, Vec2>    slicePivot;
};

struct ModelInfo
{
    std::string meshGuid;
    std::string relDir, stem;
    std::vector<std::pair<std::string, std::string>> anims; // (클립 이름, 엔진 GUID)
    std::map<int64_t, std::string> idToName;                // internalID → 이름 (머티리얼·클립)
};

Vec3 V3(const YNode& n, Vec3 def = {})
{
    if (n.kind != YNode::Kind::Map) return def;
    return { static_cast<float>(n["x"].Num(def.x)), static_cast<float>(n["y"].Num(def.y)), static_cast<float>(n["z"].Num(def.z)) };
}
Vec2 V2(const YNode& n, Vec2 def = {})
{
    if (n.kind != YNode::Kind::Map) return def;
    return { static_cast<float>(n["x"].Num(def.x)), static_cast<float>(n["y"].Num(def.y)) };
}
Color Col(const YNode& n, Color def)
{
    if (n.kind != YNode::Kind::Map) return def;
    return { static_cast<float>(n["r"].Num(def.r)), static_cast<float>(n["g"].Num(def.g)), static_cast<float>(n["b"].Num(def.b)), static_cast<float>(n["a"].Num(def.a)) };
}
bool B(const YNode& n, bool def = false) { return n.kind == YNode::Kind::Scalar ? n.Int(def ? 1 : 0) != 0 : def; }

// Unity(왼손, Y 위, +Z 앞) → 엔진(오른손, Y 위, -Z 앞): Z 반전. 쿼터니언 (x, y, z, w) → (-x, -y, z, w)
Mat4 UnityLocal(const YNode& tr)
{
    const Vec3 p = V3(tr["m_LocalPosition"]);
    const YNode& r = tr["m_LocalRotation"];
    Quat q;
    q.x = -static_cast<float>(r["x"].Num(0));
    q.y = -static_cast<float>(r["y"].Num(0));
    q.z = static_cast<float>(r["z"].Num(0));
    q.w = static_cast<float>(r["w"].Num(1));
    return MakeTRS({ p.x, p.y, -p.z }, q, V3(tr["m_LocalScale"], { 1, 1, 1 }));
}

// "m_Materials.Array.data[0]" 같은 수정 경로에 값을 쓴다
void SetPath(YNode& root, const std::string& path, const std::string& value, const YNode& objRef)
{
    std::vector<std::string> segs;
    size_t a = 0;
    while (a <= path.size()) {
        const size_t b = path.find('.', a);
        segs.push_back(path.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    YNode* cur = &root;
    for (size_t i = 0; i < segs.size(); ++i) {
        const std::string& s = segs[i];
        if (s == "Array" && i + 1 < segs.size()) {
            const std::string& n = segs[i + 1];
            if (cur->kind != YNode::Kind::Seq) { *cur = YNode{}; cur->kind = YNode::Kind::Seq; }
            if (n == "size") {
                const long long sz = std::clamp(std::strtoll(value.c_str(), nullptr, 10), 0ll, 100000ll);
                cur->seq.resize(static_cast<size_t>(sz));
                return;
            }
            if (n.rfind("data[", 0) == 0) {
                const long long k = std::clamp(std::strtoll(n.c_str() + 5, nullptr, 10), 0ll, 100000ll);
                if (cur->seq.size() <= static_cast<size_t>(k)) cur->seq.resize(static_cast<size_t>(k) + 1);
                cur = &cur->seq[static_cast<size_t>(k)];
                ++i;
                continue;
            }
            return;
        }
        if (cur->kind != YNode::Kind::Map) { *cur = YNode{}; cur->kind = YNode::Kind::Map; }
        YNode* next = nullptr;
        for (auto& [k, v] : cur->map)
            if (k == s) { next = &v; break; }
        if (!next) {
            cur->map.emplace_back(s, YNode{});
            next = &cur->map.back().second;
        }
        cur = next;
    }
    if (objRef.FileId() != 0 || !objRef.Guid().empty()) *cur = objRef;
    else {
        *cur = YNode{};
        cur->kind = YNode::Kind::Scalar;
        cur->scalar = value;
    }
}

class UnityPorter
{
public:
    UnityPorter(const std::string& root, const PortOptions& o, PortResult& r) : m_root(root), m_opt(o), m_res(r) {}

    bool Run(const std::string& scope);

private:
    std::string m_root; // 프로젝트 폴더 (Assets 의 부모)
    PortOptions m_opt;
    PortResult& m_res;
    std::string m_target;
    std::map<std::string, std::string> m_pathOf;     // GUID → 절대 경로
    std::map<std::string, std::string> m_scriptName; // 스크립트 GUID → 이름 (경고용)
    std::map<std::string, std::string> m_guidOfPath; // 절대 경로(소문자) → GUID
    std::map<std::string, TexInfo>   m_tex;
    std::map<std::string, ModelInfo> m_model;
    std::map<std::string, std::string> m_mat;        // "guid:fileID" → 엔진 GUID
    std::map<std::string, std::string> m_sound;
    std::map<std::string, std::string> m_anim;       // .controller GUID → 기본 상태 클립 (엔진 GUID)
    std::map<std::string, Roots>     m_built;        // 프리팹 GUID → 루트 (원본 문맥 ID)
    std::set<std::string>            m_building;     // 순환 방지
    std::set<std::string>            m_failed;
    std::map<std::string, int>       m_unsupported;
    std::set<std::string>            m_missingWarned;

    void Warn(const std::string& w)
    {
        CE_LOGW(Import, "Unity 포팅: %s", w.c_str());
        m_res.warnings.push_back(w);
    }
    void Missing(const std::string& guid, const std::string& what)
    {
        if (guid.empty() || guid == kBuiltinExtra || guid == kBuiltinDefault) return;
        if (m_missingWarned.insert(guid).second) Warn(what + " 참조를 찾지 못함 (GUID " + guid + ", 패키지·삭제된 애셋일 수 있음)");
    }
    void Unsupported(const std::string& what) { ++m_unsupported[what]; }

    void Index();
    std::string RelDir(const std::string& absPath) const; // 대상 폴더 기준 상대 폴더 (Assets 아래 구조 유지)
    bool MetaOf(const std::string& absPath, YNode& out) const;

    const TexInfo* EnsureTexture(const std::string& guid);
    const ModelInfo* EnsureModel(const std::string& guid);
    std::string EnsureMaterial(const YNode& ref);
    std::string EnsureMaterialFile(const std::string& guid);
    std::string EnsureSound(const std::string& guid);
    std::string ControllerClip(const std::string& guid);
    std::string ComposeOrm(const std::string& metalGlossGuid, const std::string& occlusionGuid, bool hdrpMask, const std::string& relDir, const std::string& name);

    Roots BuildFile(const std::string& path, int depth);
    std::unique_ptr<PNode> Instantiate(const std::string& guid, int depth);
    void CreateObjects(PNode& n, World& world, GameObject* parent, std::set<std::string>& modelsAbove);
    void ConvertComponent(PNode& n, const UComp& c, GameObject& obj, World& world, std::set<std::string>& modelsAbove);
    void ConvertScript(PNode& n, const UComp& c, GameObject& obj);
    std::string ScriptName(const std::string& guid) const;
    bool PortSceneFile(const std::string& path, bool prefab);
};

void UnityPorter::Index()
{
    std::error_code ec;
    for (const char* top : { "Assets", "Packages" }) {
        const fs::path base = U8Path(m_root) / top;
        if (!fs::is_directory(base, ec)) continue;
        for (fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) break;
            const fs::path& p = it->path();
            if (p.extension() != ".meta" || !it->is_regular_file(ec)) continue;
            // guid: 줄만 빠르게 읽는다
            const std::string metaPath = PathStr(p);
            size_t size = 0;
            char* data = static_cast<char*>(SDL_LoadFile(metaPath.c_str(), &size));
            if (!data) continue;
            const std::string text(data, std::min<size_t>(size, 512));
            SDL_free(data);
            const size_t g = text.find("\nguid: ");
            if (g == std::string::npos) continue;
            const std::string guid = text.substr(g + 7, 32);
            std::string asset = metaPath.substr(0, metaPath.size() - 5);
            if (fs::is_directory(U8Path(asset), ec)) continue;
            m_pathOf[guid] = asset;
            m_guidOfPath[ToLower(asset)] = guid;
            if (LowerExt(asset) == ".cs") m_scriptName[guid] = Stem(asset);
        }
    }
    // 패키지 캐시 스크립트 이름 (UI·TextMeshPro 등 경고에 이름을 보여 주려고)
    const fs::path cache = U8Path(m_root) / "Library" / "PackageCache";
    if (fs::is_directory(cache, ec)) {
        for (fs::recursive_directory_iterator it(cache, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) break;
            const std::string s = PathStr(it->path());
            if (s.size() < 8 || s.compare(s.size() - 8, 8, ".cs.meta") != 0) continue;
            size_t size = 0;
            char* data = static_cast<char*>(SDL_LoadFile(s.c_str(), &size));
            if (!data) continue;
            const std::string text(data, std::min<size_t>(size, 256));
            SDL_free(data);
            const size_t g = text.find("\nguid: ");
            if (g != std::string::npos) m_scriptName.emplace(text.substr(g + 7, 32), Stem(s.substr(0, s.size() - 5)));
        }
    }
    CE_LOGI(Import, "Unity 포팅: 애셋 %zu개 색인", m_pathOf.size());
}

std::string UnityPorter::RelDir(const std::string& absPath) const
{
    const std::string assets = m_root + "/Assets/";
    std::string rel;
    if (absPath.compare(0, assets.size(), assets) == 0) rel = absPath.substr(assets.size());
    else if (absPath.compare(0, m_root.size() + 10, m_root + "/Packages/") == 0) rel = "Packages/" + absPath.substr(m_root.size() + 10);
    else rel = Stem(absPath);
    const size_t s = rel.find_last_of('/');
    std::string dir = s == std::string::npos ? std::string() : rel.substr(0, s);
    for (char& ch : dir)
        if (ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') ch = '_';
    return m_target + (dir.empty() ? "" : "/" + dir);
}

bool UnityPorter::MetaOf(const std::string& absPath, YNode& out) const
{
    std::vector<YDoc> docs;
    if (!unity::ParseFile(absPath + ".meta", docs) || docs.empty()) return false;
    out = std::move(docs[0].body);
    return true;
}

const TexInfo* UnityPorter::EnsureTexture(const std::string& guid)
{
    if (auto it = m_tex.find(guid); it != m_tex.end()) return &it->second;
    const auto p = m_pathOf.find(guid);
    if (p == m_pathOf.end() || !IsImageFile(p->second)) {
        Missing(guid, "텍스처");
        return nullptr;
    }
    const std::string& abs = p->second;
    YNode meta;
    MetaOf(abs, meta);
    const YNode& ti = meta["TextureImporter"];
    TexInfo info;
    const int type = static_cast<int>(ti["textureType"].Int(0));
    int srgb = type == 1 ? 0 : 1; // 1 = NormalMap
    if (type != 1 && ti["mipmaps"]["sRGBTexture"].kind == YNode::Kind::Scalar) srgb = ti["mipmaps"]["sRGBTexture"].Int(1) ? 1 : 0;
    info.ppu = static_cast<float>(ti["spritePixelsToUnits"].Num(100.0));
    info.point = ti["textureSettings"]["filterMode"].Int(1) == 0;
    info.pivot = V2(ti["spritePivot"], { 0.5f, 0.5f });
    ++m_res.textures;
    if (m_opt.dryRun) {
        info.guid = "dry";
        return &(m_tex[guid] = info);
    }
    auto tex = ImportTexture(abs, RelDir(abs), srgb, SafeName(Stem(abs)));
    if (!tex) {
        Warn("텍스처 가져오기 실패: " + abs);
        return nullptr;
    }
    info.guid = tex->guid;
    // 스프라이트 슬라이스 (Unity rect 는 왼쪽 아래 원점 → 엔진은 왼쪽 위 원점)
    const int spriteMode = static_cast<int>(ti["spriteMode"].Int(0));
    std::map<int64_t, std::string> names; // fileID → 이름 (옛 형식 fileIDToRecycleName / 새 형식 internalIDToNameTable)
    for (const auto& [k, v] : ti["fileIDToRecycleName"].map) names[std::strtoll(k.c_str(), nullptr, 10)] = v.Str();
    for (const YNode& e : ti["internalIDToNameTable"].seq)
        for (const auto& [cls, id] : e["first"].map)
            if (cls == "213") names[id.Int()] = e["second"].Str();
    if (type == 8 && spriteMode == 2) {
        tex->slices.clear();
        int idx = 0;
        for (const YNode& s : ti["spriteSheet"]["sprites"].seq) {
            SpriteSlice sl;
            sl.name = s["name"].Str();
            const YNode& r = s["rect"];
            sl.w = static_cast<int>(std::lround(r["width"].Num()));
            sl.h = static_cast<int>(std::lround(r["height"].Num()));
            sl.x = static_cast<int>(std::lround(r["x"].Num()));
            sl.y = static_cast<int>(tex->height) - static_cast<int>(std::lround(r["y"].Num())) - sl.h;
            sl.pivot = V2(s["pivot"], { 0.5f, 0.5f });
            const YNode& bd = s["border"];
            sl.borderL = static_cast<int>(bd["x"].Num()); sl.borderB = static_cast<int>(bd["y"].Num());
            sl.borderR = static_cast<int>(bd["z"].Num()); sl.borderT = static_cast<int>(bd["w"].Num());
            if (sl.w <= 0 || sl.h <= 0) continue;
            int64_t id = s["internalID"].Int(0);
            if (id == 0) {
                // 옛 형식: 213 << 5 ... 순서 번호 → 이름표에서 찾는다
                for (const auto& [fid, nm] : names)
                    if (nm == sl.name) { id = fid; break; }
                if (id == 0) id = 21300000 + 2 * idx;
            }
            info.spriteById[id] = sl.name;
            info.slicePivot[sl.name] = sl.pivot;
            tex->slices.push_back(sl);
            ++idx;
        }
    } else if (type == 8) {
        const YNode& bd = ti["spriteBorder"];
        if (bd["x"].Num() + bd["y"].Num() + bd["z"].Num() + bd["w"].Num() > 0) {
            tex->SliceSingle();
            if (!tex->slices.empty()) {
                SpriteSlice& sl = tex->slices[0];
                sl.borderL = static_cast<int>(bd["x"].Num()); sl.borderB = static_cast<int>(bd["y"].Num());
                sl.borderR = static_cast<int>(bd["z"].Num()); sl.borderT = static_cast<int>(bd["w"].Num());
                sl.pivot = info.pivot;
                info.spriteById[21300000] = sl.name;
                info.slicePivot[sl.name] = sl.pivot;
            }
        }
    }
    if (!tex->slices.empty()) AssetManager::Save(*tex);
    return &(m_tex[guid] = info);
}

std::string UnityPorter::ComposeOrm(const std::string& mgGuid, const std::string& occGuid, bool hdrpMask, const std::string& relDir, const std::string& name)
{
    // Unity: 메탈릭 맵 R = 금속성, A = 매끈함 / HDRP 마스크 R = 금속성, G = AO, A = 매끈함 / 차폐 맵 G = AO
    // 엔진 ORM: R = AO, G = 거칠기(1 - 매끈함), B = 금속성
    int mw = 0, mh = 0, ow = 0, oh = 0;
    std::vector<uint8_t> mg, oc;
    if (!mgGuid.empty())
        if (auto p = m_pathOf.find(mgGuid); p == m_pathOf.end() || !LoadRgba(p->second, mw, mh, mg)) mg.clear();
    if (!occGuid.empty())
        if (auto p = m_pathOf.find(occGuid); p == m_pathOf.end() || !LoadRgba(p->second, ow, oh, oc)) oc.clear();
    if (mg.empty() && oc.empty()) return "";
    const int w = mg.empty() ? ow : mw, h = mg.empty() ? oh : mh;
    TextureAsset t;
    t.srgb = false;
    t.width = static_cast<uint32_t>(w);
    t.height = static_cast<uint32_t>(h);
    t.pixels.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t o = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4;
            uint8_t ao = 255, rough = 255, metal = 0;
            if (!mg.empty()) {
                metal = mg[o + 0];
                rough = static_cast<uint8_t>(255 - mg[o + 3]);
                if (hdrpMask) ao = mg[o + 1];
            }
            if (!oc.empty()) {
                const int sx = x * ow / std::max(w, 1), sy = y * oh / std::max(h, 1);
                ao = oc[(static_cast<size_t>(sy) * static_cast<size_t>(ow) + static_cast<size_t>(sx)) * 4 + 1];
            }
            t.pixels[o + 0] = ao;
            t.pixels[o + 1] = rough;
            t.pixels[o + 2] = metal;
            t.pixels[o + 3] = 255;
        }
    ++t.revision;
    if (!SaveAssetAt(t, relDir, SafeName(name))) return "";
    ++m_res.textures;
    return t.guid;
}

std::string UnityPorter::EnsureMaterialFile(const std::string& guid)
{
    const std::string key = guid + ":2100000";
    if (auto it = m_mat.find(key); it != m_mat.end()) return it->second;
    const auto p = m_pathOf.find(guid);
    if (p == m_pathOf.end()) {
        Missing(guid, "머티리얼");
        return m_mat[key] = "";
    }
    std::vector<YDoc> docs;
    if (!unity::ParseFile(p->second, docs)) {
        Warn("머티리얼을 읽지 못함 (바이너리 직렬화?): " + p->second);
        return m_mat[key] = "";
    }
    const YNode* body = nullptr;
    for (const YDoc& d : docs)
        if (d.classId == 21) body = &d.body;
    if (!body) return m_mat[key] = "";
    const YNode& props = (*body)["m_SavedProperties"];
    // m_TexEnvs / m_Floats / m_Colors 는 "- 이름: 값" 목록
    auto texEnv = [&](std::initializer_list<const char*> names) -> const YNode* {
        for (const char* n : names)
            for (const YNode& e : props["m_TexEnvs"].seq)
                if (const YNode& v = e[n]; !v.IsNull() && !v["m_Texture"].Guid().empty()) return &v;
        return nullptr;
    };
    auto fl = [&](std::initializer_list<const char*> names, double def, bool* found = nullptr) {
        for (const char* n : names)
            for (const YNode& e : props["m_Floats"].seq)
                if (const YNode& v = e[n]; v.kind == YNode::Kind::Scalar) {
                    if (found) *found = true;
                    return v.Num(def);
                }
        return def;
    };
    auto col = [&](std::initializer_list<const char*> names, Color def, bool* found = nullptr) {
        for (const char* n : names)
            for (const YNode& e : props["m_Colors"].seq)
                if (const YNode& v = e[n]; v.kind == YNode::Kind::Map) {
                    if (found) *found = true;
                    return Col(v, def);
                }
        return def;
    };
    // 셰이더 판별
    const YNode& sh = (*body)["m_Shader"];
    std::string shaderName;
    if (auto sp = m_pathOf.find(sh.Guid()); sp != m_pathOf.end()) {
        size_t size = 0;
        char* data = static_cast<char*>(SDL_LoadFile(sp->second.c_str(), &size));
        if (data) {
            const std::string text(data, std::min<size_t>(size, 2048));
            SDL_free(data);
            const size_t s = text.find("Shader \"");
            if (s != std::string::npos) shaderName = text.substr(s + 8, text.find('"', s + 8) - (s + 8));
        }
    }
    const int64_t shId = sh.FileId();
    const std::string shGuid = sh.Guid();
    const bool unlit = ToLower(shaderName).find("unlit") != std::string::npos || (shGuid == kBuiltinDefault && shId >= 10750 && shId <= 10755) ||
                       shGuid == "650dd9526735d5b46b79224bc6e94025" /* URP Unlit */;
    std::string keywords = (*body)["m_ShaderKeywords"].Str();
    for (const YNode& k : (*body)["m_ValidKeywords"].seq) keywords += " " + k.Str();

    MaterialAsset m;
    const std::string relDir = RelDir(p->second);
    const std::string name = SafeName(Stem(p->second));
    m.baseColor = col({ "_BaseColor", "_Color" }, { 1, 1, 1, 1 });
    m.unlit = unlit;
    if (const YNode* t = texEnv({ "_BaseMap", "_MainTex", "_BaseColorMap", "_UnlitColorMap" })) {
        if (const TexInfo* ti = EnsureTexture((*t)["m_Texture"].Guid())) m.baseColorMap.guid = ti->guid;
        const Vec2 sc = V2((*t)["m_Scale"], { 1, 1 });
        m.tiling = { sc.x, sc.y, 0 };
        const Vec2 off = V2((*t)["m_Offset"]);
        if (off.x != 0.0f || off.y != 0.0f) Warn("머티리얼 " + name + ": UV 오프셋은 옮기지 않음");
    }
    if (const YNode* t = texEnv({ "_BumpMap", "_NormalMap" })) {
        if (const TexInfo* ti = EnsureTexture((*t)["m_Texture"].Guid())) m.normalMap.guid = ti->guid;
        m.normalStrength = static_cast<float>(fl({ "_BumpScale", "_NormalScale" }, 1.0));
    }
    m.metallic = static_cast<float>(fl({ "_Metallic" }, 0.0));
    bool hasSmooth = false;
    const double smooth = fl({ "_Smoothness", "_Glossiness" }, 0.5, &hasSmooth);
    m.roughness = std::clamp(1.0f - static_cast<float>(smooth), 0.02f, 1.0f);
    const YNode* mgTex = texEnv({ "_MetallicGlossMap" });
    const YNode* maskTex = texEnv({ "_MaskMap" });
    const YNode* occTex = texEnv({ "_OcclusionMap" });
    if (mgTex || maskTex || occTex) {
        const std::string orm = m_opt.dryRun ? std::string() :
            ComposeOrm(mgTex ? (*mgTex)["m_Texture"].Guid() : maskTex ? (*maskTex)["m_Texture"].Guid() : "", occTex ? (*occTex)["m_Texture"].Guid() : "",
                       maskTex != nullptr && !mgTex, relDir, name + "_ORM");
        if (!orm.empty()) {
            m.ormMap.guid = orm;
            if (mgTex || maskTex) {
                // 맵이 있으면 Unity 는 금속성 = 맵, 매끈함 = 맵 × _GlossMapScale(또는 _Smoothness)
                m.metallic = 1.0f;
                const double scale = fl({ "_GlossMapScale" }, hasSmooth ? smooth : 1.0);
                m.roughness = 1.0f;
                if (scale < 0.999) Warn("머티리얼 " + name + ": 매끈함 배율 " + std::to_string(scale) + " 은 근사 (거칠기 맵 그대로 사용)");
            }
        }
    }
    const bool emissionOn = keywords.find("_EMISSION") != std::string::npos || keywords.find("_EMISSIVE") != std::string::npos ||
                            fl({ "_EmissiveIntensity" }, 0.0) > 0.0;
    if (emissionOn) {
        Color e = col({ "_EmissionColor", "_EmissiveColor" }, { 0, 0, 0, 1 });
        const float mx = std::max({ e.r, e.g, e.b });
        if (mx > 1.0f) { e.r /= mx; e.g /= mx; e.b /= mx; }
        m.emissive = { e.r, e.g, e.b, 1 };
        m.emissiveIntensity = mx > 0.0f ? std::max(1.0f, mx) : 0.0f;
        if (const YNode* t = texEnv({ "_EmissionMap", "_EmissiveColorMap" }))
            if (const TexInfo* ti = EnsureTexture((*t)["m_Texture"].Guid())) {
                m.emissiveMap.guid = ti->guid;
                if (m.emissiveIntensity <= 0.0f) m.emissiveIntensity = 1.0f;
            }
    }
    const double surface = fl({ "_Surface", "_Mode" }, 0.0);
    if (surface > 0.5) Warn("머티리얼 " + name + ": 반투명·잘라내기 모드는 불투명으로 옮김");
    ++m_res.materials;
    if (m_opt.dryRun) return m_mat[key] = "dry";
    if (!SaveAssetAt(m, relDir, name)) return m_mat[key] = "";
    return m_mat[key] = m.guid;
}

std::string UnityPorter::EnsureMaterial(const YNode& ref)
{
    const std::string& guid = ref.Guid();
    if (guid.empty() || guid == kBuiltinDefault || guid == kBuiltinExtra) return "";
    const auto p = m_pathOf.find(guid);
    if (p == m_pathOf.end()) {
        Missing(guid, "머티리얼");
        return "";
    }
    if (LowerExt(p->second) == ".mat") return EnsureMaterialFile(guid);
    // FBX 안의 머티리얼 → FBX 가져오기가 만든 "<모델>_<재질>" 머티리얼
    if (const ModelInfo* mi = EnsureModel(guid)) {
        const auto n = mi->idToName.find(ref.FileId());
        if (n != mi->idToName.end()) {
            const std::string path = AssetManager::ContentDir() + "/" + mi->relDir + "/Materials/" + SafeName(mi->stem + "_" + n->second) + ".material";
            if (const AssetManager::Entry* e = AssetManager::FindByPath(path)) return e->guid;
        }
    }
    return "";
}

std::string UnityPorter::EnsureSound(const std::string& guid)
{
    if (auto it = m_sound.find(guid); it != m_sound.end()) return it->second;
    const auto p = m_pathOf.find(guid);
    if (p == m_pathOf.end()) {
        Missing(guid, "사운드");
        return m_sound[guid] = "";
    }
    if (LowerExt(p->second) != ".wav") {
        Unsupported("오디오 " + LowerExt(p->second) + " (WAV 만 지원)");
        return m_sound[guid] = "";
    }
    ++m_res.sounds;
    if (m_opt.dryRun) return m_sound[guid] = "";
    return m_sound[guid] = ImportSound(p->second, RelDir(p->second), 1.0f, false);
}

const ModelInfo* UnityPorter::EnsureModel(const std::string& guid)
{
    if (auto it = m_model.find(guid); it != m_model.end()) return it->second.meshGuid.empty() && !m_opt.dryRun ? nullptr : &it->second;
    const auto p = m_pathOf.find(guid);
    const std::string ext = p == m_pathOf.end() ? "" : LowerExt(p->second);
    if (ext != ".fbx" && ext != ".obj") {
        if (p != m_pathOf.end()) Unsupported("모델 형식 " + ext);
        else Missing(guid, "모델");
        m_model[guid] = {};
        return nullptr;
    }
    const std::string& abs = p->second;
    YNode meta;
    MetaOf(abs, meta);
    const YNode& mi = meta["ModelImporter"];
    ModelInfo info;
    info.relDir = RelDir(abs);
    info.stem = SafeName(Stem(abs));
    for (const auto& [k, v] : mi["fileIDToRecycleName"].map) info.idToName[std::strtoll(k.c_str(), nullptr, 10)] = v.Str();
    for (const YNode& e : mi["internalIDToNameTable"].seq)
        for (const auto& [cls, id] : e["first"].map) info.idToName[id.Int()] = e["second"].Str();
    ++m_res.meshes;
    if (m_opt.dryRun) {
        info.meshGuid = "dry";
        return &(m_model[guid] = info);
    }
    FbxImportOptions o;
    o.targetDir = info.relDir;
    o.importMesh = true;
    o.importAnimations = m_opt.importAnimations;
    o.importMaterials = true;  // 리맵이 없는 재질은 FBX 재질로
    o.autoShareSkeleton = false; // 다른 축으로 가져온 기존 스켈레톤과 섞이지 않게 (클립은 뼈 이름으로 재생)
    o.yawDegrees = 180;
    const double gs = mi["meshes"]["globalScale"].Num(1.0);
    o.scale = static_cast<float>(gs > 0.0 ? gs : 1.0);
    if (mi["meshes"]["useFileScale"].kind == YNode::Kind::Scalar && mi["meshes"]["useFileScale"].Int(1) == 0)
        Warn(info.stem + ": useFileScale 끔 설정은 반영하지 않음 (파일 단위 사용)");
    FbxImportResult r = ImportFbx(abs, o);
    if (!r.ok) {
        Warn("모델 가져오기 실패: " + abs + " (" + r.error + ")");
        m_model[guid] = {};
        return nullptr;
    }
    info.meshGuid = r.meshGuid;
    for (const std::string& ag : r.animGuids)
        if (const AssetManager::Entry* e = AssetManager::Find(ag)) info.anims.emplace_back(e->name, ag);
    // 머티리얼 리맵 (meta m_ExternalObjects) + 옛 방식 "Materials/<이름>.mat" 검색
    if (auto mesh = std::dynamic_pointer_cast<MeshAsset>(AssetManager::Load(r.meshGuid))) {
        std::map<std::string, std::string> remap;
        for (const YNode& e : mi["externalObjects"].seq) {
            const YNode& f = e["first"];
            if (f["type"].Str().find("Material") == std::string::npos) continue;
            const std::string g = EnsureMaterial(e["second"]);
            if (!g.empty()) remap[f["name"].Str()] = g;
        }
        const std::string dir = abs.substr(0, abs.find_last_of('/'));
        bool changed = false;
        for (SubMesh& sm : mesh->submeshes) {
            std::string g;
            if (auto it = remap.find(sm.name); it != remap.end()) g = it->second;
            else if (auto gp = m_guidOfPath.find(ToLower(dir + "/Materials/" + sm.name + ".mat")); gp != m_guidOfPath.end()) g = EnsureMaterialFile(gp->second);
            if (!g.empty() && g != sm.material) {
                sm.material = g;
                changed = true;
            }
        }
        for (MeshAsset::Lod& lod : mesh->lods)
            for (size_t i = 0; i < lod.submeshes.size() && i < mesh->submeshes.size(); ++i) lod.submeshes[i].material = mesh->submeshes[i].material;
        if (changed) {
            AssetManager::Save(*mesh);
            AssetManager::Unload(mesh->guid);
        }
    }
    return &(m_model[guid] = info);
}

// Animator 컨트롤러의 기본 상태 클립 (FBX 안 클립이면 그 모델에서 가져온 애니메이션)
std::string UnityPorter::ControllerClip(const std::string& guid)
{
    if (auto it = m_anim.find(guid); it != m_anim.end()) return it->second;
    m_anim[guid] = "";
    const auto p = m_pathOf.find(guid);
    if (p == m_pathOf.end()) return "";
    std::vector<YDoc> docs;
    if (!unity::ParseFile(p->second, docs)) return "";
    std::map<int64_t, const YDoc*> byId;
    for (const YDoc& d : docs) byId[d.fileId] = &d;
    for (const YDoc& d : docs) {
        if (d.classId != 1107) continue; // AnimatorStateMachine
        const auto st = byId.find(d.body["m_DefaultState"].FileId());
        if (st == byId.end()) continue;
        const YNode& motion = st->second->body["m_Motion"];
        const std::string mg = motion.Guid();
        const auto mp = m_pathOf.find(mg);
        if (mp == m_pathOf.end()) continue;
        if (LowerExt(mp->second) == ".anim") {
            Unsupported("Unity .anim 클립 (FBX 안 클립만 지원)");
            continue;
        }
        if (const ModelInfo* mi = EnsureModel(mg)) {
            const auto nm = mi->idToName.find(motion.FileId());
            for (const auto& [an, ag] : mi->anims)
                if (nm != mi->idToName.end() && an.size() >= nm->second.size() && an.compare(an.size() - SafeName(nm->second).size(), std::string::npos, SafeName(nm->second)) == 0)
                    return m_anim[guid] = ag;
            if (!mi->anims.empty()) return m_anim[guid] = mi->anims.front().second;
        }
    }
    return "";
}

std::unique_ptr<PNode> UnityPorter::Instantiate(const std::string& guid, int depth)
{
    const auto p = m_pathOf.find(guid);
    if (p == m_pathOf.end()) {
        Missing(guid, "프리팹");
        return nullptr;
    }
    const std::string ext = LowerExt(p->second);
    if (ext == ".fbx" || ext == ".obj") {
        auto n = std::make_unique<PNode>();
        n->name = Stem(p->second);
        n->modelGuid = guid;
        // 모델 루트의 알려진 fileID (2019.3+ 이름 해시 / 옛 번호)
        n->goIds = { 919132149155446097ll, 100000, 100100000 };
        n->trIds = { -8679921383154817045ll, 400000 };
        YNode tr;
        tr.kind = YNode::Kind::Map;
        n->tr = tr;
        return n;
    }
    if (ext != ".prefab" || depth > 16) return nullptr;
    if (m_building.count(guid)) {
        Warn("프리팹 순환 참조: " + p->second);
        return nullptr;
    }
    auto it = m_built.find(guid);
    if (it == m_built.end()) {
        m_building.insert(guid);
        Roots r = BuildFile(p->second, depth + 1);
        m_building.erase(guid);
        it = m_built.emplace(guid, std::move(r)).first;
    }
    if (it->second.empty()) return nullptr;
    return it->second.front()->Clone();
}

Roots UnityPorter::BuildFile(const std::string& path, int depth)
{
    Roots roots;
    std::vector<YDoc> docs;
    if (!unity::ParseFile(path, docs)) {
        Warn("읽지 못함 (바이너리 직렬화?): " + path);
        return roots;
    }
    std::map<int64_t, const YDoc*> byId;
    for (const YDoc& d : docs) byId[d.fileId] = &d;

    struct Owned { std::unique_ptr<PNode> node; int64_t parentTr = 0; int64_t ownTr = 0; size_t order = 0; };
    std::vector<Owned> owned;
    std::map<int64_t, PNode*> trOwner;   // 이 파일 문맥 Transform ID → 노드 (stripped 포함)
    std::map<int64_t, PNode*> goOwner;   // 이 파일 문맥 GameObject ID → 노드 (stripped 포함)

    // 1) 프리팹 인스턴스: 원본을 복제하고 수정 사항 적용
    for (const YDoc& d : docs) {
        if (d.classId != kPrefabInstance) continue;
        const YNode& mod = d.body["m_Modification"];
        const std::string src = d.body["m_SourcePrefab"].Guid();
        std::unique_ptr<PNode> inst = Instantiate(src, depth);
        if (!inst) continue;
        // 원본 문맥 ID 로 대상 찾기
        auto findNode = [&](int64_t id, int& kind, size_t& compIdx) -> PNode* {
            PNode* hit = nullptr;
            inst->Each([&](PNode& n) {
                if (hit) return;
                if (std::find(n.goIds.begin(), n.goIds.end(), id) != n.goIds.end()) { hit = &n; kind = 0; return; }
                if (std::find(n.trIds.begin(), n.trIds.end(), id) != n.trIds.end()) { hit = &n; kind = 1; return; }
                for (size_t k = 0; k < n.comps.size(); ++k)
                    if (n.comps[k].id == id) { hit = &n; kind = 2; compIdx = k; return; }
            });
            return hit;
        };
        int ignored = 0;
        for (const YNode& m : mod["m_Modifications"].seq) {
            int kind = -1;
            size_t ci = 0;
            PNode* n = findNode(m["target"].FileId(), kind, ci);
            if (!n) { ++ignored; continue; }
            const std::string prop = m["propertyPath"].Str();
            const std::string value = m["value"].Str();
            if (kind == 0) {
                if (prop == "m_Name") n->name = value;
                else if (prop == "m_IsActive") n->active = value != "0";
                else if (prop == "m_TagString") n->tag = value;
            } else if (kind == 1) {
                if (n->tr.kind != YNode::Kind::Map) { n->tr = YNode{}; n->tr.kind = YNode::Kind::Map; }
                SetPath(n->tr, prop, value, m["objectReference"]);
            } else {
                SetPath(n->comps[ci].body, prop, value, m["objectReference"]);
            }
        }
        if (ignored > 0) CE_LOGD(Import, "%s: 펼치지 않은 모델 안쪽 수정 %d개 무시", path.c_str(), ignored);
        for (const YNode& rc : mod["m_RemovedComponents"].seq) {
            int kind = -1;
            size_t ci = 0;
            if (PNode* n = findNode(rc.FileId(), kind, ci); n && kind == 2) n->comps.erase(n->comps.begin() + static_cast<std::ptrdiff_t>(ci));
        }
        std::set<PNode*> removedGo;
        for (const YNode& rg : mod["m_RemovedGameObjects"].seq) {
            int kind = -1;
            size_t ci = 0;
            if (PNode* n = findNode(rg.FileId(), kind, ci); n && kind == 0) removedGo.insert(n);
        }
        // stripped 문서 → 노드
        int64_t rootStripped = 0;
        for (const YDoc& s : docs) {
            if (!s.stripped || s.body["m_PrefabInstance"].FileId() != d.fileId) continue;
            int kind = -1;
            size_t ci = 0;
            PNode* n = findNode(s.body["m_CorrespondingSourceObject"].FileId(), kind, ci);
            if (!n) continue;
            if (kind == 1) {
                trOwner[s.fileId] = n;
                if (n == inst.get()) rootStripped = s.fileId;
            } else if (kind == 0) {
                goOwner[s.fileId] = n;
            }
        }
        // 이 파일 문맥 ID 로 바꾼다 (중첩 프리팹 수정이 이 ID 를 가리킨다)
        inst->Each([&](PNode& n) {
            for (int64_t& id : n.goIds) id = (id ^ d.fileId) & kFileIdMask;
            for (int64_t& id : n.trIds) id = (id ^ d.fileId) & kFileIdMask;
            for (UComp& c : n.comps) c.id = (c.id ^ d.fileId) & kFileIdMask;
        });
        // 지운 오브젝트 제거
        if (!removedGo.empty()) {
            std::function<void(PNode&)> prune = [&](PNode& n) {
                n.children.erase(std::remove_if(n.children.begin(), n.children.end(), [&](const auto& c) { return removedGo.count(c.get()) > 0; }), n.children.end());
                for (auto& c : n.children) prune(*c);
            };
            prune(*inst);
        }
        Owned o;
        o.parentTr = mod["m_TransformParent"].FileId();
        o.ownTr = rootStripped;
        o.order = owned.size();
        o.node = std::move(inst);
        owned.push_back(std::move(o));
    }

    // 2) 이 파일의 GameObject
    for (const YDoc& d : docs) {
        if (d.classId != kGameObject || d.stripped) continue;
        auto n = std::make_unique<PNode>();
        n->name = d.body["m_Name"].Str();
        n->active = d.body["m_IsActive"].Int(1) != 0;
        n->tag = d.body["m_TagString"].Str();
        n->goIds = { d.fileId };
        int64_t ownTr = 0;
        for (const YNode& ce : d.body["m_Component"].seq) {
            const int64_t cid = ce["component"].FileId();
            const auto cd = byId.find(cid);
            if (cd == byId.end()) continue;
            const YDoc& c = *cd->second;
            if (c.classId == kTransform || c.classId == kRectTransform) {
                n->tr = c.body;
                n->trClass = c.classId;
                n->trIds = { c.fileId };
                ownTr = c.fileId;
            } else {
                n->comps.push_back({ c.classId, c.fileId, c.body });
            }
        }
        goOwner[d.fileId] = n.get();
        if (ownTr) trOwner[ownTr] = n.get();
        Owned o;
        o.parentTr = n->tr["m_Father"].FileId();
        o.ownTr = ownTr;
        o.order = owned.size();
        o.node = std::move(n);
        owned.push_back(std::move(o));
    }
    // 3) 프리팹 인스턴스에 덧붙인 컴포넌트 (m_GameObject 가 stripped GameObject)
    for (const YDoc& d : docs) {
        if (d.stripped || d.classId == kGameObject || d.classId == kTransform || d.classId == kRectTransform || d.classId == kPrefabInstance) continue;
        const int64_t go = d.body["m_GameObject"].FileId();
        if (!go) continue;
        const auto bd = byId.find(go);
        if (bd == byId.end() || !bd->second->stripped) continue;
        if (auto it = goOwner.find(go); it != goOwner.end()) it->second->comps.push_back({ d.classId, d.fileId, d.body });
    }
    // 4) 부모 연결 + 순서 (부모 m_Children / SceneRoots 순서)
    std::map<int64_t, size_t> rootOrder;
    for (const YDoc& d : docs)
        if (d.classId == kSceneRoots) {
            size_t k = 0;
            for (const YNode& r : d.body["m_Roots"].seq) rootOrder[r.FileId()] = k++;
        }
    struct Link { PNode* parent; size_t key; Owned* o; };
    std::vector<Link> links;
    for (Owned& o : owned) {
        PNode* parent = nullptr;
        size_t key = 1000000 + o.order;
        if (o.parentTr) {
            if (auto it = trOwner.find(o.parentTr); it != trOwner.end() && it->second != o.node.get()) parent = it->second;
            if (parent) {
                size_t k = 0;
                for (const YNode& ch : parent->tr["m_Children"].seq) {
                    if (ch.FileId() == o.ownTr) { key = k; break; }
                    ++k;
                }
            }
        } else if (auto it = rootOrder.find(o.ownTr); it != rootOrder.end()) {
            key = it->second;
        }
        links.push_back({ parent, key, &o });
    }
    // 부모가 자기 자손이면 (깨진 파일) 루트로
    std::stable_sort(links.begin(), links.end(), [](const Link& a, const Link& b) { return a.key < b.key; });
    std::vector<std::unique_ptr<PNode>*> rootSlots;
    for (Link& l : links) {
        if (l.parent) {
            bool cyc = false;
            l.o->node->Each([&](PNode& n) { if (&n == l.parent) cyc = true; });
            if (!cyc) {
                l.parent->children.push_back(std::move(l.o->node));
                continue;
            }
        }
        roots.push_back(std::move(l.o->node));
    }
    (void)rootSlots;
    return roots;
}

void UnityPorter::ConvertComponent(PNode& n, const UComp& c, GameObject& obj, World& world, std::set<std::string>& modelsAbove)
{
    const YNode& b = c.body;
    const bool enabled = b["m_Enabled"].Int(1) != 0;
    auto setEnabled = [&](Component* comp) { if (comp) comp->enabled = enabled; };
    switch (c.classId) {
    case kMeshFilter: {
        const YNode& mesh = b["m_Mesh"];
        const YNode* renderer = nullptr;
        for (const UComp& o : n.comps)
            if (o.classId == kMeshRenderer) renderer = &o.body;
        const std::string mat = renderer ? EnsureMaterial((*renderer)["m_Materials"][0]) : std::string();
        if (mesh.Guid() == kBuiltinExtra) {
            MeshShape shape = MeshShape::Cube;
            Vec3 adjScale{ 1, 1, 1 };
            Vec3 adjRot{ 0, 0, 0 };
            switch (mesh.FileId()) {
            case 10202: shape = MeshShape::Cube; break;
            case 10207: shape = MeshShape::Sphere; break;
            case 10206: shape = MeshShape::Cylinder; adjScale = { 1, 2, 1 }; break;
            case 10208: shape = MeshShape::Cylinder; adjScale = { 1, 2, 1 }; Unsupported("캡슐 메시 (원기둥으로 대체)"); break;
            case 10209: shape = MeshShape::Plane; adjScale = { 10, 1, 10 }; break;
            case 10210: shape = MeshShape::Plane; adjRot = { 90, 0, 0 }; break; // 쿼드: XY 평면
            default: Unsupported("기본 메시 fileID " + std::to_string(mesh.FileId())); return;
            }
            GameObject* host = &obj;
            if (adjScale.x != 1 || adjScale.y != 1 || adjScale.z != 1 || adjRot.x != 0) {
                host = world.CreateGameObject(obj.name + "_Shape", &obj);
                host->scale = adjScale;
                host->rotation = adjRot;
                ++m_res.objects;
            }
            auto* mr = host->AddComponent<MeshRenderer>();
            mr->shape = shape;
            if (!mat.empty() && mat != "dry") mr->material.guid = mat;
            if (renderer) mr->enabled = (*renderer)["m_Enabled"].Int(1) != 0;
            return;
        }
        if (const ModelInfo* mi = EnsureModel(mesh.Guid())) {
            if (modelsAbove.count(mesh.Guid())) return; // 같은 모델을 위에서 이미 통째로 그림
            Unsupported("FBX 안 개별 메시 참조 (모델 전체로 그림)");
            auto* mr = obj.AddComponent<ModelRenderer>();
            mr->mesh.guid = mi->meshGuid;
            modelsAbove.insert(mesh.Guid());
            if (!mat.empty() && mat != "dry") mr->materialOverride.guid = mat;
        }
        return;
    }
    case kSkinnedMeshRenderer: {
        const YNode& mesh = b["m_Mesh"];
        if (modelsAbove.count(mesh.Guid())) return;
        if (const ModelInfo* mi = EnsureModel(mesh.Guid())) {
            auto* mr = obj.AddComponent<ModelRenderer>();
            mr->mesh.guid = mi->meshGuid;
            modelsAbove.insert(mesh.Guid());
            setEnabled(mr);
        }
        return;
    }
    case kMeshRenderer: return; // MeshFilter 에서 함께 처리
    case kLight: {
        const int type = static_cast<int>(b["m_Type"].Int(2));
        const Color color = Col(b["m_Color"], { 1, 1, 1, 1 });
        const float intensity = static_cast<float>(b["m_Intensity"].Num(1.0));
        if (type == 1) {
            auto* l = obj.AddComponent<DirectionalLight>();
            l->color = color;
            l->intensity = intensity;
            setEnabled(l);
        } else if (type == 0 || type == 2) {
            auto* l = obj.AddComponent<PointLight>();
            l->color = color;
            l->intensity = intensity * 4.0f; // Unity 기본 1 ↔ 엔진 4
            l->range = static_cast<float>(b["m_Range"].Num(10.0));
            setEnabled(l);
            if (type == 0) Unsupported("스포트라이트 (점광원으로 대체)");
        } else {
            Unsupported("면 광원(Area)");
        }
        return;
    }
    case kCamera: {
        auto* cam = obj.AddComponent<CameraComponent>();
        cam->fovDeg = static_cast<float>(b["field of view"].Num(60.0));
        cam->nearClip = std::max(0.001f, static_cast<float>(b["near clip plane"].Num(0.3)));
        cam->farClip = static_cast<float>(b["far clip plane"].Num(1000.0));
        if (b["orthographic"].Int(0)) {
            cam->projection = CameraProjection::Orthographic;
            cam->orthoSize = static_cast<float>(b["orthographic size"].Num(5.0));
        }
        cam->primary = n.tag == "MainCamera";
        setEnabled(cam);
        return;
    }
    case kBoxCollider: {
        auto* bc = obj.AddComponent<BoxCollider>();
        const Vec3 ct = V3(b["m_Center"]);
        bc->center = { ct.x, ct.y, -ct.z };
        bc->size = V3(b["m_Size"], { 1, 1, 1 });
        setEnabled(bc);
        return;
    }
    case kSpriteRenderer: {
        const YNode& sp = b["m_Sprite"];
        const TexInfo* ti = EnsureTexture(sp.Guid());
        auto* sr = obj.AddComponent<SpriteRenderer>();
        if (ti) {
            if (ti->guid != "dry") sr->texture.guid = ti->guid;
            sr->pixelsPerUnit = ti->ppu;
            sr->filter = ti->point ? SpriteFilter::Point : SpriteFilter::Linear;
            sr->pivot = ti->pivot;
            if (auto it = ti->spriteById.find(sp.FileId()); it != ti->spriteById.end()) {
                sr->sprite = it->second;
                if (auto pv = ti->slicePivot.find(it->second); pv != ti->slicePivot.end()) sr->pivot = pv->second;
            }
        }
        sr->color = Col(b["m_Color"], { 1, 1, 1, 1 });
        sr->flipX = B(b["m_FlipX"]);
        sr->flipY = B(b["m_FlipY"]);
        sr->sortingOrder = static_cast<int>(b["m_SortingOrder"].Int(0));
        const int drawMode = static_cast<int>(b["m_DrawMode"].Int(0));
        if (drawMode != 0) {
            sr->size = V2(b["m_Size"]);
            if (drawMode == 1) sr->drawMode = SpriteDrawMode::Sliced;
            else sr->tiled = true;
        }
        setEnabled(sr);
        return;
    }
    case kRigidbody2D: {
        auto* rb = obj.AddComponent<Rigidbody2D>();
        const int bt = static_cast<int>(b["m_BodyType"].Int(0));
        rb->bodyType = bt == 1 ? BodyType2D::Kinematic : bt == 2 ? BodyType2D::Static : BodyType2D::Dynamic;
        rb->gravityScale = static_cast<float>(b["m_GravityScale"].Num(1.0));
        rb->linearDamping = static_cast<float>(b["m_LinearDamping"].Num(b["m_LinearDrag"].Num(0.0)));
        rb->angularDamping = static_cast<float>(b["m_AngularDamping"].Num(b["m_AngularDrag"].Num(0.05)));
        rb->fixedRotation = (b["m_Constraints"].Int(0) & 4) != 0;
        rb->bullet = b["m_CollisionDetection"].Int(0) == 1;
        return;
    }
    case kBoxCollider2D:
    case kCircleCollider2D:
    case kCapsuleCollider2D: {
        Collider2D* col = nullptr;
        if (c.classId == kBoxCollider2D) {
            auto* bc = obj.AddComponent<BoxCollider2D>();
            bc->size = V2(b["m_Size"], { 1, 1 });
            bc->edgeRadius = static_cast<float>(b["m_EdgeRadius"].Num(0.0));
            col = bc;
        } else if (c.classId == kCircleCollider2D) {
            auto* cc = obj.AddComponent<CircleCollider2D>();
            cc->radius = static_cast<float>(b["m_Radius"].Num(0.5));
            col = cc;
        } else {
            auto* cc = obj.AddComponent<CapsuleCollider2D>();
            cc->size = V2(b["m_Size"], { 0.5f, 1.0f });
            if (b["m_Direction"].Int(0) == 1) Unsupported("가로 캡슐 2D 충돌체 (세로로 대체)");
            col = cc;
        }
        col->offset = V2(b["m_Offset"]);
        col->isTrigger = B(b["m_IsTrigger"]);
        setEnabled(col);
        return;
    }
    case kAudioSource: {
        const std::string g = EnsureSound(b["m_audioClip"].Guid());
        if (g.empty()) return;
        auto* a = obj.AddComponent<AudioSource>();
        a->sound.guid = g;
        a->playOnStart = B(b["m_PlayOnAwake"], true);
        a->loop = B(b["Loop"]);
        a->volume = static_cast<float>(b["m_Volume"].Num(1.0));
        setEnabled(a);
        return;
    }
    case kAnimator: {
        const std::string clip = ControllerClip(b["m_Controller"].Guid());
        if (clip.empty() || clip == "dry") return;
        if (!obj.GetComponent<ModelRenderer>()) {
            Unsupported("모델이 없는 오브젝트의 Animator");
            return;
        }
        auto* an = obj.AddComponent<Animator>();
        an->clip.guid = clip;
        setEnabled(an);
        return;
    }
    case kMonoBehaviour: ConvertScript(n, c, obj); return;
    case 223: { // Canvas
        auto* cv = obj.AddComponent<UICanvas>();
        cv->sortOrder = static_cast<int>(b["m_SortingOrder"].Int(0));
        if (b["m_RenderMode"].Int(0) == 2) Unsupported("월드 공간 Canvas (화면 UI 로 옮김)");
        // CanvasScaler 는 같은 오브젝트의 스크립트
        for (const UComp& o : n.comps)
            if (o.classId == kMonoBehaviour && ScriptName(o.body["m_Script"].Guid()) == "CanvasScaler") {
                const Vec2 ref = V2(o.body["m_ReferenceResolution"], { 1920, 1080 });
                if (ref.x > 0 && ref.y > 0) cv->referenceSize = ref;
                cv->matchWidthOrHeight = static_cast<float>(o.body["m_MatchWidthOrHeight"].Num(0.5));
            }
        setEnabled(cv);
        return;
    }
    case 222: // CanvasRenderer — 그리기는 UI 시스템이 한다
    case 81:  // AudioListener — 엔진은 활성 카메라가 듣는다
        return;
    default: {
        const char* nm = ClassName(c.classId);
        Unsupported(nm ? std::string(nm) : "클래스 " + std::to_string(c.classId));
        return;
    }
    }
}

std::string UnityPorter::ScriptName(const std::string& guid) const
{
    if (auto it = m_scriptName.find(guid); it != m_scriptName.end()) return it->second;
    // Library 가 없어도 알아보도록 uGUI·TextMeshPro 기본 스크립트 GUID (패키지마다 고정)
    static const std::map<std::string, std::string> kKnown = {
        { "fe87c0e1cc204ed48ad3b37840f39efc", "Image" },         { "1344c3c82d62a2a41a3576d8abb8e3ea", "RawImage" },
        { "5f7201a12d95ffc409449d95f23cf332", "Text" },          { "4e29b1a8efbd4b44bb3f3716e73f07ff", "Button" },
        { "f4688fdb7df04437aeb418b961361dc5", "TextMeshProUGUI" }, { "0cd44c1031e13a943bb63640046fad76", "CanvasScaler" },
        { "dc42784cf147c0c48a680349fa168899", "GraphicRaycaster" }, { "59f8146938fff824cb5fd77236b75775", "VerticalLayoutGroup" },
        { "30649d3a9faa99c48a7b1166b86bf2a0", "HorizontalLayoutGroup" }, { "76c392e42b5098c458856cdf6ecaaaa1", "EventSystem" },
        { "4f231c4fb786f3946a6b90b886c48677", "StandaloneInputModule" },
    };
    if (auto it = kKnown.find(guid); it != kKnown.end()) return it->second;
    return guid.empty() ? std::string("(없음)") : guid;
}

void UnityPorter::ConvertScript(PNode& n, const UComp& c, GameObject& obj)
{
    const YNode& b = c.body;
    const std::string name = ScriptName(b["m_Script"].Guid());
    const bool enabled = b["m_Enabled"].Int(1) != 0;
    // 엔진에 기능이 따로 없어도 되는 것 (조용히 건너뜀)
    static const std::set<std::string> kSilent = { "CanvasScaler", "GraphicRaycaster", "EventSystem", "StandaloneInputModule", "InputSystemUIInputModule",
                                                   "UniversalAdditionalCameraData", "UniversalAdditionalLightData", "HDAdditionalCameraData",
                                                   "HDAdditionalLightData", "PhysicsRaycaster", "Physics2DRaycaster" };
    if (kSilent.count(name)) return;
    auto hasScript = [&](const char* s) {
        return std::any_of(n.comps.begin(), n.comps.end(), [&](const UComp& o) { return o.classId == kMonoBehaviour && ScriptName(o.body["m_Script"].Guid()) == s; });
    };
    if (name == "Image" || name == "RawImage") {
        const Color color = Col(b["m_Color"], { 1, 1, 1, 1 });
        const TexInfo* ti = name == "Image" ? EnsureTexture(b["m_Sprite"].Guid()) : EnsureTexture(b["m_Texture"].Guid());
        // 스프라이트 없는 Image + Button → 버튼이 배경을 상태 색으로 그린다
        if (!ti && hasScript("Button")) return;
        auto* img = obj.AddComponent<UIImage>();
        img->color = color;
        img->raycastTarget = B(b["m_RaycastTarget"], true);
        if (ti && ti->guid != "dry") {
            img->texture.guid = ti->guid;
            if (auto it = ti->spriteById.find(b["m_Sprite"].FileId()); it != ti->spriteById.end()) img->sprite = it->second;
            img->sliced = b["m_Type"].Int(0) == 1;
            img->borderScale = static_cast<float>(100.0 / std::max(1.0, static_cast<double>(ti->ppu)) * b["m_PixelsPerUnitMultiplier"].Num(1.0));
        }
        if (b["m_Type"].Int(0) >= 2) Unsupported("Image 타일·채우기 형식 (단순으로)");
        img->enabled = enabled;
        return;
    }
    if (name == "TextMeshProUGUI" || name == "Text" || name == "TextMeshPro") {
        auto* t = obj.AddComponent<UIText>();
        int h = 1, v = 0; // 0 왼 1 가운데 2 오른 / 0 위 1 가운데 2 아래
        if (name == "Text") {
            t->text = b["m_Text"].Str();
            const YNode& fd = b["m_FontData"];
            t->fontSize = static_cast<float>(fd["m_FontSize"].Num(14.0));
            const int al = static_cast<int>(fd["m_Alignment"].Int(0));
            h = al % 3;
            v = al / 3;
            t->wrap = fd["m_HorizontalOverflow"].Int(0) == 0;
            t->lineSpacing = static_cast<float>(fd["m_LineSpacing"].Num(1.0)) * 1.2f;
            t->color = Col(b["m_Color"], t->color);
        } else {
            if (name == "TextMeshPro") Unsupported("월드 공간 TextMeshPro (화면 UI 글자로)");
            t->text = b["m_text"].Str();
            t->fontSize = static_cast<float>(b["m_fontSize"].Num(36.0));
            t->color = Col(b["m_fontColor"], t->color);
            int ha = static_cast<int>(b["m_HorizontalAlignment"].Int(0)), va = static_cast<int>(b["m_VerticalAlignment"].Int(0));
            if (ha == 0 && va == 0) { // 옛 TMP: m_textAlignment = 가로 | 세로
                const int ta = static_cast<int>(b["m_textAlignment"].Int(257));
                ha = ta & 0xFF;
                va = ta & 0xFF00;
            }
            h = ha == 2 ? 1 : ha == 4 ? 2 : (ha == 8 || ha == 16 || ha == 32) ? 1 : 0;
            v = va == 512 || va == 4096 ? 1 : va == 1024 ? 2 : 0;
            const YNode& wm = b["m_TextWrappingMode"];
            t->wrap = wm.kind == YNode::Kind::Scalar ? wm.Int(1) != 0 : B(b["m_enableWordWrapping"], true);
        }
        t->alignH = h == 0 ? UIAlignH::Left : h == 2 ? UIAlignH::Right : UIAlignH::Center;
        t->alignV = v == 0 ? UIAlignV::Top : v == 2 ? UIAlignV::Bottom : UIAlignV::Middle;
        t->enabled = enabled;
        return;
    }
    if (name == "Button") {
        auto* bt = obj.AddComponent<UIButton>();
        bt->interactable = B(b["m_Interactable"], true);
        bt->eventName = n.name;
        const YNode& cs = b["m_Colors"];
        // Unity 버튼 색 = 대상 Image 색 × 상태 색조
        Color base{ 1, 1, 1, 1 };
        bool imageHasSprite = false;
        for (const UComp& o : n.comps)
            if (o.classId == kMonoBehaviour && ScriptName(o.body["m_Script"].Guid()) == "Image") {
                base = Col(o.body["m_Color"], base);
                imageHasSprite = !o.body["m_Sprite"].Guid().empty();
            }
        auto tint = [&](const char* key, Color def) {
            const Color k = Col(cs[key], def);
            Color r{ base.r * k.r, base.g * k.g, base.b * k.b, base.a * k.a };
            if (imageHasSprite) r.a *= 0.0f; // 스프라이트 Image 가 배경을 그린다 (버튼은 클릭만)
            return r;
        };
        bt->normalColor = tint("m_NormalColor", { 1, 1, 1, 1 });
        bt->hoverColor = tint("m_HighlightedColor", { 0.96f, 0.96f, 0.96f, 1 });
        bt->pressedColor = tint("m_PressedColor", { 0.78f, 0.78f, 0.78f, 1 });
        bt->disabledColor = tint("m_DisabledColor", { 0.78f, 0.78f, 0.78f, 0.5f });
        bt->cornerRadius = 0.0f;
        bt->enabled = enabled;
        return;
    }
    if (name == "VerticalLayoutGroup" || name == "HorizontalLayoutGroup") {
        auto* l = obj.AddComponent<UILayout>();
        const bool vert = name == "VerticalLayoutGroup";
        l->direction = vert ? UILayoutDirection::Vertical : UILayoutDirection::Horizontal;
        l->spacing = static_cast<float>(b["m_Spacing"].Num(0.0));
        const YNode& pd = b["m_Padding"];
        l->padding = static_cast<float>((pd["m_Left"].Num() + pd["m_Right"].Num() + pd["m_Top"].Num() + pd["m_Bottom"].Num()) / 4.0);
        const int ca = static_cast<int>(b["m_ChildAlignment"].Int(0));
        l->alignH = ca % 3 == 0 ? UIAlignH::Left : ca % 3 == 2 ? UIAlignH::Right : UIAlignH::Center;
        l->alignV = ca / 3 == 0 ? UIAlignV::Top : ca / 3 == 2 ? UIAlignV::Bottom : UIAlignV::Middle;
        l->stretchCross = vert ? B(b["m_ChildControlWidth"]) && B(b["m_ChildForceExpandWidth"], true)
                               : B(b["m_ChildControlHeight"]) && B(b["m_ChildForceExpandHeight"], true);
        l->enabled = enabled;
        return;
    }
    Unsupported("스크립트 " + name);
}

void UnityPorter::CreateObjects(PNode& n, World& world, GameObject* parent, std::set<std::string>& modelsAbove)
{
    GameObject* obj = world.CreateGameObject(n.name.empty() ? std::string("GameObject") : n.name, parent);
    ++m_res.objects;
    obj->active = n.active;
    const bool isCanvas = std::any_of(n.comps.begin(), n.comps.end(), [](const UComp& c) { return c.classId == 223; });
    if (n.trClass == kRectTransform) {
        // UI: 엔진 UI 는 오브젝트 변환 대신 UIRect 로 배치한다 (왼쪽 위 원점, 아래로 +y ← Unity 는 왼쪽 아래, 위로 +y)
        if (!isCanvas) {
            auto* r = obj->AddComponent<UIRect>();
            const Vec2 amin = V2(n.tr["m_AnchorMin"], { 0.5f, 0.5f }), amax = V2(n.tr["m_AnchorMax"], { 0.5f, 0.5f });
            const Vec2 pv = V2(n.tr["m_Pivot"], { 0.5f, 0.5f }), ap = V2(n.tr["m_AnchoredPosition"]);
            r->anchorMin = { amin.x, 1.0f - amax.y };
            r->anchorMax = { amax.x, 1.0f - amin.y };
            r->pivot = { pv.x, 1.0f - pv.y };
            r->position = { ap.x, -ap.y };
            r->size = V2(n.tr["m_SizeDelta"], { 100, 100 });
        }
    } else {
        ApplyLocal(*obj, UnityLocal(n.tr));
    }
    std::set<std::string> models = modelsAbove;
    if (!n.modelGuid.empty())
        if (const ModelInfo* mi = EnsureModel(n.modelGuid)) {
            auto* mr = obj->AddComponent<ModelRenderer>();
            if (mi->meshGuid != "dry") mr->mesh.guid = mi->meshGuid;
            models.insert(n.modelGuid);
        }
    for (const UComp& c : n.comps) ConvertComponent(n, c, *obj, world, models);
    for (auto& ch : n.children) CreateObjects(*ch, world, obj, models);
}

bool UnityPorter::PortSceneFile(const std::string& path, bool prefab)
{
    Crash::Breadcrumb("Import", "Unity " + std::string(prefab ? "프리팹 " : "씬 ") + path);
    Roots roots;
    if (prefab) {
        const auto g = m_guidOfPath.find(ToLower(path));
        if (g == m_guidOfPath.end()) return false;
        if (std::unique_ptr<PNode> r = Instantiate(g->second, 0)) roots.push_back(std::move(r));
    } else {
        roots = BuildFile(path, 0);
    }
    if (roots.empty()) return false;
    World world;
    for (auto& r : roots) {
        std::set<std::string> models;
        CreateObjects(*r, world, nullptr, models);
    }
    // 버튼이 있는 캔버스는 커서를 보인다 (Unity 는 늘 커서가 보인다 — 게임 HUD 는 시점 조작을 위해 끈 채로)
    world.ForEach([](GameObject& o) {
        if (auto* cv = o.GetComponent<UICanvas>()) cv->showCursor = o.GetComponentInChildren<UIButton>() != nullptr;
        return true;
    });
    if (prefab) ++m_res.prefabs;
    else ++m_res.scenes;
    if (m_opt.dryRun) return true;
    const std::string out = SaveScene(world, RelDir(path), Stem(path));
    if (out.empty()) return false;
    m_res.scenePaths.push_back(out);
    return true;
}

bool UnityPorter::Run(const std::string& scope)
{
    std::string name = m_root.substr(m_root.find_last_of('/') + 1);
    m_target = m_opt.targetDir.empty() ? "Ported/" + SafeName(name) : m_opt.targetDir;
    m_res.targetDir = m_target;
    Index();
    // 범위 안 파일 목록 (Assets 아래 경로 순)
    std::vector<std::string> files;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(U8Path(scope), fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) continue;
        const std::string s = PathStr(it->path());
        if (LowerExt(s) == ".meta") continue;
        files.push_back(s);
    }
    std::sort(files.begin(), files.end());
    auto guidOf = [&](const std::string& f) {
        const auto g = m_guidOfPath.find(ToLower(f));
        return g == m_guidOfPath.end() ? std::string() : g->second;
    };
    // 애셋 → 프리팹 → 씬 순서
    for (const std::string& f : files) {
        const std::string ext = LowerExt(f), g = guidOf(f);
        if (g.empty()) continue;
        if (IsImageFile(f)) EnsureTexture(g);
        else if (ext == ".fbx" || ext == ".obj") EnsureModel(g);
        else if (ext == ".mat") EnsureMaterialFile(g);
        else if (ext == ".wav") EnsureSound(g);
        else if (ext == ".ogg" || ext == ".mp3" || ext == ".aif" || ext == ".aiff") Unsupported("오디오 " + ext + " (WAV 만 지원)");
        else if (ext == ".anim") Unsupported("Unity .anim 클립 (FBX 안 클립만 지원)");
        else if (ext == ".shader" || ext == ".shadergraph") Unsupported("셰이더 " + ext + " (머티리얼 값만 옮김)");
    }
    if (m_opt.importPrefabs)
        for (const std::string& f : files)
            if (LowerExt(f) == ".prefab" && !PortSceneFile(f, true)) Warn("프리팹 변환 실패: " + f);
    if (m_opt.importScenes)
        for (const std::string& f : files)
            if (LowerExt(f) == ".unity" && !PortSceneFile(f, false)) Warn("씬 변환 실패: " + f);
    for (const auto& [what, n] : m_unsupported) Warn(what + " ×" + std::to_string(n) + " — 옮기지 않음/근사");
    return true;
}

} // namespace

PortResult PortUnityProject(const std::string& unityPathIn, const PortOptions& options)
{
    PortResult res;
    std::string p = unityPathIn;
    std::replace(p.begin(), p.end(), '\\', '/');
    while (!p.empty() && p.back() == '/') p.pop_back();
    std::error_code ec;
    // 프로젝트 폴더 찾기 (Assets 하위 폴더를 줘도 된다)
    std::string root = p, scope;
    if (fs::is_directory(U8Path(p + "/Assets"), ec)) {
        scope = p + "/Assets";
    } else {
        const size_t a = p.rfind("/Assets");
        if (a == std::string::npos || (a + 7 != p.size() && p[a + 7] != '/')) {
            res.error = "Unity 프로젝트 폴더(Assets 가 있는 폴더)나 그 아래 폴더를 고르세요: " + p;
            return res;
        }
        root = p.substr(0, a);
        scope = p;
    }
    if (!options.subFolder.empty()) scope = root + "/Assets/" + options.subFolder;
    if (!fs::is_directory(U8Path(scope), ec)) {
        res.error = "폴더가 없습니다: " + scope;
        return res;
    }
    CE_LOGI(Import, "Unity 포팅 시작: %s (범위 %s)", root.c_str(), scope.c_str());
    try {
        UnityPorter porter(root, options, res);
        res.ok = porter.Run(scope);
    } catch (const std::exception& e) {
        res.error = std::string("예외: ") + e.what();
        CE_LOGE(Import, "Unity 포팅 예외: %s", e.what());
    }
    AssetManager::Rescan();
    CE_LOGI(Import, "%s", res.Summary().c_str());
    return res;
}

} // namespace ce::editor
