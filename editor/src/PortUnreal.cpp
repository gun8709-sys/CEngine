// Unreal 내보내기 폴더(tools/porting/unreal/ce_export.py 결과) → CustomEngine 애셋·씬
#include "Porting.h"
#include "PortingCommon.h"

#include "FbxImporter.h"
#include "TextureImporter.h"

#include "ce/Components.h"
#include "ce/CrashReporter.h"
#include "ce/GameObject.h"
#include "ce/Log.h"
#include "ce/MediaComponents.h"
#include "ce/World.h"

#include <nlohmann/json.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <map>

namespace ce::editor {

using nlohmann::json;
using namespace port;

namespace {

// UE(왼손, Z 위, X 앞, Y 오른쪽, cm) → 엔진(오른손, Y 위, -Z 앞, X 오른쪽, m): (x, y, z) → (y, z, -x)·0.01
Vec3 UePos(const json& a)
{
    if (!a.is_array() || a.size() < 3) return {};
    return { a[1].get<float>() * 0.01f, a[2].get<float>() * 0.01f, -a[0].get<float>() * 0.01f };
}
// 쿼터니언 벡터 부분은 det(P)·P v = -(y, z, -x)
Quat UeQuat(const json& a)
{
    if (!a.is_array() || a.size() < 4) return {};
    Quat q;
    q.x = -a[1].get<float>();
    q.y = -a[2].get<float>();
    q.z = a[0].get<float>();
    q.w = a[3].get<float>();
    return q;
}
Vec3 UeScale(const json& a)
{
    if (!a.is_array() || a.size() < 3) return { 1, 1, 1 };
    return { a[1].get<float>(), a[2].get<float>(), a[0].get<float>() };
}
Mat4 UeMatrix(const json& t)
{
    if (!t.is_object()) return Mat4::Identity();
    return MakeTRS(UePos(t.value("t", json::array())), UeQuat(t.value("q", json::array())), UeScale(t.value("s", json::array())));
}
Color JColor(const json& a, Color def)
{
    if (!a.is_array() || a.size() < 3) return def;
    return { a[0].get<float>(), a[1].get<float>(), a[2].get<float>(), a.size() > 3 ? a[3].get<float>() : 1.0f };
}

std::string DirOf(const std::string& rel)
{
    const size_t s = rel.find_last_of('/');
    return s == std::string::npos ? std::string() : rel.substr(0, s);
}

bool Has(const std::string& lower, std::initializer_list<const char*> keys)
{
    for (const char* k : keys)
        if (lower.find(k) != std::string::npos) return true;
    return false;
}

// 텍스처 이름 끝 접미사 (T_Rock_N → "n")
std::string Suffix(const std::string& lower)
{
    const size_t u = lower.find_last_of('_');
    return u == std::string::npos ? std::string() : lower.substr(u + 1);
}

struct Ctx
{
    std::string exportDir, target;
    PortOptions opt;
    PortResult* res = nullptr;
    std::map<std::string, const json*> byPath;      // UE 패키지 경로 → 항목
    std::map<std::string, std::string> guidOf;      // UE 패키지 경로 → 엔진 GUID
    std::map<std::string, std::string> skeletonGuid; // UE 스켈레톤 경로 → 엔진 스켈레톤 GUID
    std::map<std::string, std::vector<std::string>> meshAnims; // UE 메시 경로 → 엔진 애니메이션 GUID
    std::map<std::string, std::vector<std::string>> skeletonAnims;

    void Warn(const std::string& w)
    {
        CE_LOGW(Import, "Unreal 포팅: %s", w.c_str());
        res->warnings.push_back(w);
    }
    std::string RelDirFor(const json& e) const
    {
        const std::string f = e.value("file", std::string());
        const std::string d = DirOf(f);
        return target + (d.empty() ? "" : "/" + d);
    }
    // UE 패키지 경로의 폴더 → content 폴더 (/Game/A/B/X → <대상>/A/B, /Engine/A/X → <대상>/Engine/A)
    std::string PkgDir(const std::string& pkg) const
    {
        std::string p = pkg;
        if (p.rfind("/Game/", 0) == 0) p = p.substr(6);
        else if (p.rfind("/Engine/", 0) == 0) p = "Engine/" + p.substr(8);
        else while (!p.empty() && p[0] == '/') p.erase(0, 1);
        const std::string d = DirOf(p);
        return target + (d.empty() ? "" : "/" + d);
    }
    std::string Abs(const json& e) const { return exportDir + "/" + e.value("file", std::string()); }
};

std::string PortTexture(Ctx& c, const json& e)
{
    const std::string path = e.value("path", std::string());
    if (auto it = c.guidOf.find(path); it != c.guidOf.end()) return it->second;
    if (!FileExists(c.Abs(e))) {
        c.Warn("텍스처 파일 없음: " + path);
        return "";
    }
    if (c.opt.dryRun) { ++c.res->textures; return c.guidOf[path] = "dry"; }
    auto tex = ImportTexture(c.Abs(e), c.RelDirFor(e), e.value("srgb", true) ? 1 : 0, SafeName(e.value("name", Stem(path))));
    if (!tex) {
        c.Warn("텍스처 가져오기 실패: " + path);
        return "";
    }
    ++c.res->textures;
    return c.guidOf[path] = tex->guid;
}

std::string PortMaterial(Ctx& c, const json& e)
{
    const std::string path = e.value("path", std::string());
    if (auto it = c.guidOf.find(path); it != c.guidOf.end()) return it->second;
    MaterialAsset m;
    m.normalGreenDown = true; // UE 노멀맵은 DirectX 식(초록 아래)
    m.roughness = 0.5f;
    bool hasRough = false, hasMetal = false, hasOrm = false, hasTexBase = false;
    // 스칼라·벡터
    if (const auto it = e.find("vectors"); it != e.end() && it->is_object())
        for (const auto& [name, v] : it->items()) {
            const std::string n = ToLower(name);
            if (Has(n, { "emissive", "emission", "glow" })) m.emissive = JColor(v, m.emissive), m.emissiveIntensity = std::max(m.emissiveIntensity, 1.0f);
            else if (Has(n, { "basecolor", "base color", "albedo", "diffuse", "tint", "color" })) m.baseColor = JColor(v, m.baseColor);
            else if (Has(n, { "tiling", "uvscale", "uv scale" }) && v.is_array() && v.size() >= 2) m.tiling = { v[0].get<float>(), v[1].get<float>(), 0 };
        }
    if (const auto it = e.find("scalars"); it != e.end() && it->is_object())
        for (const auto& [name, v] : it->items()) {
            if (!v.is_number()) continue;
            const float f = v.get<float>();
            const std::string n = ToLower(name);
            if (Has(n, { "rough" })) m.roughness = std::clamp(f, 0.02f, 1.0f), hasRough = true;
            else if (Has(n, { "metal" })) m.metallic = std::clamp(f, 0.0f, 1.0f), hasMetal = true;
            else if (Has(n, { "emissive", "emission", "glow" })) m.emissiveIntensity = std::max(0.0f, f);
            else if (Has(n, { "normalstrength", "normal strength", "normalintensity", "flatness" })) m.normalStrength = f;
            else if (Has(n, { "tiling", "uvscale", "uv scale" })) m.tiling = { f, f, 0 };
        }
    // 텍스처: 매개변수 이름·텍스처 이름·노멀 압축 설정으로 분류
    std::vector<std::pair<std::string, std::string>> texs; // (분류용 이름, 경로)
    if (const auto it = e.find("textures"); it != e.end() && it->is_object())
        for (const auto& [name, v] : it->items())
            if (v.is_string() && !v.get<std::string>().empty()) texs.emplace_back(name, v.get<std::string>());
    if (const auto it = e.find("usedTextures"); it != e.end() && it->is_array())
        for (const auto& v : *it) {
            const std::string p = v.get<std::string>();
            if (std::none_of(texs.begin(), texs.end(), [&](const auto& t) { return t.second == p; })) texs.emplace_back("", p);
        }
    for (const auto& [param, tpath] : texs) {
        const auto te = c.byPath.find(tpath);
        if (te == c.byPath.end()) continue;
        const json& t = *te->second;
        const std::string tn = ToLower(t.value("name", std::string()));
        const std::string pn = ToLower(param);
        const std::string suf = Suffix(tn);
        const std::string guid = PortTexture(c, t);
        if (guid.empty()) continue;
        AssetRef ref;
        ref.guid = guid;
        if (t.value("normal", false) || Has(pn, { "normal" }) || suf == "n" || suf == "nrm" || suf == "normal") {
            if (!m.normalMap.IsSet()) m.normalMap = ref;
        } else if (Has(pn, { "orm", "arm", "occlusionroughnessmetal" }) || suf == "orm" || suf == "arm") {
            m.ormMap = ref;
            hasOrm = true;
        } else if (Has(pn, { "emiss", "glow" }) || suf == "e" || Has(tn, { "emiss" })) {
            m.emissiveMap = ref;
            if (m.emissiveIntensity <= 0.0f) m.emissiveIntensity = 1.0f;
            if (m.emissive.r + m.emissive.g + m.emissive.b <= 0.0f) m.emissive = { 1, 1, 1, 1 };
        } else if (Has(pn, { "rough", "metal", "spec", "ao", "occlusion", "mask", "height", "displace" }) || suf == "r" || suf == "m" ||
                   suf == "ao" || suf == "rma" || suf == "mra" || suf == "h") {
            c.Warn("머티리얼 " + e.value("name", path) + ": 채널 배치를 모르는 텍스처는 건너뜀 (" + t.value("name", tpath) + ") — ORM(R=AO,G=거칠기,B=금속성)으로 합쳐 다시 내보내면 쓰인다");
        } else if (Has(pn, { "base", "albedo", "diffuse", "color", "tex" }) || suf == "d" || suf == "bc" || suf == "basecolor" || suf == "albedo" ||
                   (!m.baseColorMap.IsSet() && t.value("srgb", true))) {
            if (!m.baseColorMap.IsSet()) m.baseColorMap = ref, hasTexBase = true;
        }
    }
    if (hasOrm) {
        if (!hasRough) m.roughness = 1.0f; // ORM 값 그대로 (스칼라는 곱해진다)
        if (!hasMetal) m.metallic = 1.0f;
    }
    (void)hasTexBase;
    const std::string shading = e.value("shadingModel", std::string());
    if (shading.find("UNLIT") != std::string::npos) m.unlit = true;
    const std::string blend = e.value("blendMode", std::string());
    if (blend.find("TRANSLUCENT") != std::string::npos || blend.find("ADDITIVE") != std::string::npos)
        c.Warn("머티리얼 " + e.value("name", path) + ": 반투명·가산 블렌드는 불투명으로 옮김");
    ++c.res->materials;
    if (c.opt.dryRun) return c.guidOf[path] = "dry";
    if (!SaveAssetAt(m, c.PkgDir(path), SafeName(e.value("name", Stem(path))))) return "";
    return c.guidOf[path] = m.guid;
}

// 메시 서브메시(FBX 재질 이름) ↔ UE 슬롯 머티리얼
void AssignMeshMaterials(Ctx& c, const json& e, const std::string& meshGuid)
{
    auto mesh = std::dynamic_pointer_cast<MeshAsset>(AssetManager::Load(meshGuid));
    if (!mesh) return;
    const auto slots = e.find("materials");
    if (slots == e.end() || !slots->is_array()) return;
    std::vector<std::pair<std::string, std::string>> slotMat; // (이름 후보, 엔진 머티리얼 GUID)
    for (const auto& s : *slots) {
        const std::string mp = s.value("material", std::string());
        const auto me = c.byPath.find(mp);
        if (me == c.byPath.end()) continue;
        const std::string g = PortMaterial(c, *me->second);
        if (g.empty()) continue;
        slotMat.emplace_back(s.value("slot", std::string()), g);
        slotMat.emplace_back(Stem(mp), g);
    }
    bool changed = false;
    for (size_t i = 0; i < mesh->submeshes.size(); ++i) {
        SubMesh& sm = mesh->submeshes[i];
        std::string g;
        for (const auto& [n, mg] : slotMat)
            if (n == sm.name) { g = mg; break; }
        if (g.empty() && slots->size() == 1 && !slotMat.empty()) g = slotMat[0].second;
        if (g.empty() && mesh->submeshes.size() == slots->size() && i * 2 < slotMat.size()) g = slotMat[i * 2].second; // 이름이 안 맞으면 순서대로
        if (!g.empty() && sm.material != g) {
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

// 축 변환 자가 확인: UE 경계 상자를 변환한 값과 가져온 메시 경계가 맞는지 (안 맞으면 FBX 축 설정이 다른 것)
void CheckBounds(Ctx& c, const json& e, const std::string& meshGuid)
{
    const auto b = e.find("bounds");
    if (b == e.end() || !b->is_array() || b->size() != 2) return;
    auto mesh = std::dynamic_pointer_cast<MeshAsset>(AssetManager::Load(meshGuid));
    if (!mesh) return;
    const json& mn = (*b)[0];
    const json& mx = (*b)[1];
    const Vec3 emn{ mn[1].get<float>() * 0.01f, mn[2].get<float>() * 0.01f, -mx[0].get<float>() * 0.01f };
    const Vec3 emx{ mx[1].get<float>() * 0.01f, mx[2].get<float>() * 0.01f, -mn[0].get<float>() * 0.01f };
    const float tol = 0.01f + 0.02f * std::max({ emx.x - emn.x, emx.y - emn.y, emx.z - emn.z });
    const float err = std::max({ std::fabs(emn.x - mesh->boundsMin.x), std::fabs(emn.y - mesh->boundsMin.y), std::fabs(emn.z - mesh->boundsMin.z),
                                 std::fabs(emx.x - mesh->boundsMax.x), std::fabs(emx.y - mesh->boundsMax.y), std::fabs(emx.z - mesh->boundsMax.z) });
    if (err > tol) {
        char buf[320];
        SDL_snprintf(buf, sizeof(buf), "%s: 축 변환 검사 불일치 (오차 %.3fm, 기대 %.2f,%.2f,%.2f ~ %.2f,%.2f,%.2f / 실제 %.2f,%.2f,%.2f ~ %.2f,%.2f,%.2f)",
                     e.value("path", std::string()).c_str(), static_cast<double>(err), static_cast<double>(emn.x), static_cast<double>(emn.y),
                     static_cast<double>(emn.z), static_cast<double>(emx.x), static_cast<double>(emx.y), static_cast<double>(emx.z),
                     static_cast<double>(mesh->boundsMin.x), static_cast<double>(mesh->boundsMin.y), static_cast<double>(mesh->boundsMin.z),
                     static_cast<double>(mesh->boundsMax.x), static_cast<double>(mesh->boundsMax.y), static_cast<double>(mesh->boundsMax.z));
        c.Warn(buf);
    } else {
        CE_LOGI(Import, "축 변환 확인 통과: %s (오차 %.4fm)", e.value("path", std::string()).c_str(), static_cast<double>(err));
    }
}

void PortMesh(Ctx& c, const json& e, bool skeletal)
{
    const std::string path = e.value("path", std::string());
    if (!FileExists(c.Abs(e))) {
        c.Warn("메시 파일 없음: " + path);
        return;
    }
    if (c.opt.dryRun) { ++c.res->meshes; c.guidOf[path] = "dry"; return; }
    FbxImportOptions o;
    o.targetDir = c.RelDirFor(e);
    o.importMesh = true;
    o.importAnimations = false;
    o.importMaterials = false;
    o.autoShareSkeleton = false;
    o.yawDegrees = 90;
    const std::string skel = e.value("skeleton", std::string());
    if (skeletal && !skel.empty())
        if (auto it = c.skeletonGuid.find(skel); it != c.skeletonGuid.end()) o.useSkeletonGuid = it->second;
    FbxImportResult r = ImportFbx(c.Abs(e), o);
    if (!r.ok || r.meshGuid.empty()) {
        c.Warn("메시 가져오기 실패: " + path + " (" + r.error + ")");
        return;
    }
    ++c.res->meshes;
    c.guidOf[path] = r.meshGuid;
    if (skeletal && !skel.empty() && !r.skeletonGuid.empty()) c.skeletonGuid.emplace(skel, r.skeletonGuid);
    AssignMeshMaterials(c, e, r.meshGuid);
    if (!skeletal) CheckBounds(c, e, r.meshGuid);
}

void PortAnim(Ctx& c, const json& e)
{
    const std::string path = e.value("path", std::string());
    const std::string skel = e.value("skeleton", std::string());
    if (!FileExists(c.Abs(e))) {
        c.Warn("애니메이션 파일 없음: " + path);
        return;
    }
    if (c.opt.dryRun) return;
    FbxImportOptions o;
    o.targetDir = c.RelDirFor(e);
    o.importMesh = false;
    o.importAnimations = true;
    o.importMaterials = false;
    o.autoShareSkeleton = false;
    o.yawDegrees = 90;
    if (auto it = c.skeletonGuid.find(skel); it != c.skeletonGuid.end()) o.useSkeletonGuid = it->second;
    else c.Warn("애니메이션 " + path + ": 스켈레톤 " + skel + " 의 메시를 먼저 내보내지 않아 새 스켈레톤으로 가져옴");
    FbxImportResult r = ImportFbx(c.Abs(e), o);
    if (!r.ok) {
        c.Warn("애니메이션 가져오기 실패: " + path + " (" + r.error + ")");
        return;
    }
    // "<파일>_Unreal Take" → UE 애셋 이름. 다시 포팅할 때는 이전 애셋(GUID)에 덮어쓴다
    if (r.animGuids.size() == 1) {
        const std::string want = SafeName(e.value("name", Stem(path)));
        const std::string wantPath = AssetManager::ContentDir() + "/" + o.targetDir + "/" + want + AssetTypeExtension(AssetType::AnimClip);
        if (const AssetManager::Entry* ex = AssetManager::FindByPath(wantPath); ex && ex->guid != r.animGuids[0]) {
            const std::string existing = ex->guid;
            if (auto clip = AssetManager::Load(r.animGuids[0])) {
                const std::string fresh = clip->guid;
                AssetManager::Unload(fresh);
                clip->guid = existing;
                clip->path = wantPath;
                clip->name = want;
                AssetManager::Unload(existing);
                if (AssetManager::Save(*clip)) {
                    AssetManager::Delete(fresh);
                    r.animGuids[0] = existing;
                }
            }
        } else if (!ex) {
            AssetManager::Rename(r.animGuids[0], want);
        }
    }
    if (!r.animGuids.empty()) {
        c.guidOf[path] = r.animGuids[0];
        c.skeletonAnims[skel].push_back(r.animGuids[0]);
    }
}

void PortSound(Ctx& c, const json& e)
{
    const std::string path = e.value("path", std::string());
    if (!FileExists(c.Abs(e))) {
        c.Warn("사운드 파일 없음: " + path);
        return;
    }
    ++c.res->sounds;
    if (c.opt.dryRun) return;
    const std::string g = ImportSound(c.Abs(e), c.RelDirFor(e), e.value("volume", 1.0f), e.value("loop", false));
    if (!g.empty()) c.guidOf[path] = g;
}

std::string GuidFor(Ctx& c, const std::string& path)
{
    const auto it = c.guidOf.find(path);
    return it == c.guidOf.end() || it->second == "dry" ? std::string() : it->second;
}

void AddComponent(Ctx& c, GameObject& obj, const json& comp)
{
    const std::string type = comp.value("type", std::string());
    if (type == "StaticMesh" || type == "SkeletalMesh") {
        const std::string meshPath = comp.value("mesh", std::string());
        const std::string g = GuidFor(c, meshPath);
        if (g.empty()) {
            c.Warn(obj.name + ": 메시 " + meshPath + " 를 찾지 못함");
            return;
        }
        auto* mr = obj.AddComponent<ModelRenderer>();
        mr->mesh.guid = g;
        // 컴포넌트 머티리얼이 메시 기본값과 다르면 (전부 같은 것일 때만) 덮어쓰기로
        if (const auto ms = comp.find("materials"); ms != comp.end() && ms->is_array() && !ms->empty()) {
            std::string first;
            bool same = true;
            for (const auto& m : *ms) {
                const std::string mp = m.get<std::string>();
                if (first.empty()) first = mp;
                else if (mp != first) same = false;
            }
            const auto me = c.byPath.find(meshPath);
            bool differs = false;
            if (me != c.byPath.end())
                if (const auto slots = me->second->find("materials"); slots != me->second->end() && slots->is_array())
                    for (size_t i = 0; i < slots->size() && i < ms->size(); ++i)
                        if ((*slots)[i].value("material", std::string()) != (*ms)[i].get<std::string>()) differs = true;
            if (differs) {
                if (same) {
                    const auto fe = c.byPath.find(first);
                    if (fe != c.byPath.end()) mr->materialOverride.guid = PortMaterial(c, *fe->second);
                } else {
                    c.Warn(obj.name + ": 슬롯별 머티리얼 덮어쓰기는 메시 기본 머티리얼로 대신함");
                }
            }
        }
        if (type == "SkeletalMesh") {
            std::string anim = GuidFor(c, comp.value("anim", std::string()));
            if (!anim.empty()) {
                auto* an = obj.AddComponent<Animator>();
                an->clip.guid = anim;
            }
        }
    } else if (type == "DirectionalLight") {
        auto* l = obj.AddComponent<DirectionalLight>();
        l->color = JColor(comp.value("color", json()), l->color);
        l->intensity = std::clamp(comp.value("intensity", 10.0f) / 10.0f, 0.0f, 10.0f); // UE 기본 10 lux ↔ 엔진 1
    } else if (type == "PointLight") {
        auto* l = obj.AddComponent<PointLight>();
        l->color = JColor(comp.value("color", json()), l->color);
        float cd = comp.value("intensity", 8.0f);
        const std::string units = comp.value("units", std::string());
        if (units.find("LUMENS") != std::string::npos) cd /= 12.566f;
        else if (units.find("UNITLESS") != std::string::npos) cd /= 625.0f;
        l->intensity = std::clamp(cd * 0.5f, 0.0f, 50.0f); // UE 기본 8 cd ↔ 엔진 4
        l->range = std::max(0.1f, comp.value("radius", 1000.0f) * 0.01f);
        if (comp.value("spot", false)) c.Warn(obj.name + ": 스포트라이트는 점광원으로 옮김");
    } else if (type == "Camera") {
        auto* cam = obj.AddComponent<CameraComponent>();
        const float aspect = std::max(0.1f, comp.value("aspect", 1.7777f));
        const float hfov = comp.value("fov", 90.0f) * 3.14159265f / 180.0f;
        cam->fovDeg = std::clamp(2.0f * std::atan(std::tan(hfov * 0.5f) / aspect) * 180.0f / 3.14159265f, 5.0f, 170.0f);
        if (comp.value("ortho", false)) {
            cam->projection = CameraProjection::Orthographic;
            cam->orthoSize = comp.value("orthoWidth", 512.0f) * 0.01f / aspect * 0.5f;
        }
    } else if (type == "Box") {
        auto* b = obj.AddComponent<BoxCollider>();
        const json& ext = comp.value("extent", json::array());
        if (ext.is_array() && ext.size() >= 3) b->size = { ext[1].get<float>() * 0.02f, ext[2].get<float>() * 0.02f, ext[0].get<float>() * 0.02f };
    } else if (type == "Audio") {
        const std::string g = GuidFor(c, comp.value("sound", std::string()));
        if (g.empty()) return;
        auto* a = obj.AddComponent<AudioSource>();
        a->sound.guid = g;
        a->playOnStart = comp.value("autoActivate", true);
    }
}

bool NearlySame(const Mat4& a, const Mat4& b)
{
    for (int i = 0; i < 16; ++i)
        if (std::fabs(a.m[i] - b.m[i]) > 1e-3f) return false;
    return true;
}

void PortLevel(Ctx& c, const json& lv)
{
    World world;
    std::map<std::string, GameObject*> byId;
    std::vector<std::pair<GameObject*, std::string>> parents;
    const json& actors = lv.value("actors", json::array());
    for (const json& a : actors) {
        GameObject* obj = world.CreateGameObject(a.value("name", std::string("Actor")));
        const Mat4 aw = UeMatrix(a.value("transform", json()));
        ApplyLocal(*obj, aw);
        obj->active = !a.value("hidden", false);
        byId[a.value("id", obj->name)] = obj;
        ++c.res->objects;
        const std::string parent = a.value("parent", std::string());
        if (!parent.empty()) parents.emplace_back(obj, parent);
        const json& comps = a.value("components", json::array());
        for (const json& comp : comps) {
            if (comp.value("type", std::string()) == "InstancedStaticMesh") {
                int n = 0;
                for (const json& inst : comp.value("instances", json::array())) {
                    GameObject* ch = world.CreateGameObject(comp.value("name", std::string("Instance")) + "_" + std::to_string(n++), obj);
                    ch->SetWorldMatrix(UeMatrix(inst));
                    json sm = comp;
                    sm["type"] = "StaticMesh";
                    AddComponent(c, *ch, sm);
                    ++c.res->objects;
                }
                continue;
            }
            const Mat4 cw = UeMatrix(comp.value("transform", json()));
            GameObject* host = obj;
            if (comps.size() > 1 || !NearlySame(cw, aw)) {
                host = world.CreateGameObject(comp.value("name", std::string("Component")), obj);
                host->SetWorldMatrix(cw);
                ++c.res->objects;
            }
            if (!comp.value("visible", true)) host->active = false;
            AddComponent(c, *host, comp);
        }
    }
    for (const auto& [obj, pid] : parents)
        if (auto it = byId.find(pid); it != byId.end()) world.SetParent(obj, it->second, -1, true);
    if (c.opt.dryRun) {
        ++c.res->scenes;
        return;
    }
    const std::string path = SaveScene(world, c.target + "/Maps", lv.value("name", std::string("Level")));
    if (path.empty()) {
        c.Warn("씬 저장 실패: " + lv.value("name", std::string()));
        return;
    }
    ++c.res->scenes;
    c.res->scenePaths.push_back(path);
}

} // namespace

PortResult PortUnrealExport(const std::string& exportDirIn, const PortOptions& options)
{
    PortResult res;
    std::string exportDir = exportDirIn;
    std::replace(exportDir.begin(), exportDir.end(), '\\', '/');
    while (!exportDir.empty() && exportDir.back() == '/') exportDir.pop_back();
    Crash::Breadcrumb("Import", "Unreal 포팅 " + exportDir);
    size_t size = 0;
    void* data = SDL_LoadFile((exportDir + "/ce_export.json").c_str(), &size);
    if (!data) {
        res.error = "ce_export.json 이 없습니다 — UE 에디터에서 tools/porting/unreal/ce_export.py 로 먼저 내보내세요";
        return res;
    }
    json man = json::parse(static_cast<const char*>(data), static_cast<const char*>(data) + size, nullptr, false);
    SDL_free(data);
    if (man.is_discarded() || man.value("format", std::string()) != "CustomEngine.UnrealExport") {
        res.error = "ce_export.json 형식이 아닙니다";
        return res;
    }
    Ctx c;
    c.exportDir = exportDir;
    c.opt = options;
    c.res = &res;
    c.target = options.targetDir.empty() ? "Ported/" + SafeName(man.value("project", std::string("Unreal"))) : options.targetDir;
    res.targetDir = c.target;
    CE_LOGI(Import, "Unreal 포팅 시작: %s → content/%s (UE %s)", exportDir.c_str(), c.target.c_str(), man.value("engine", std::string("?")).c_str());
    const json& assets = man.value("assets", json::array());
    for (const json& e : assets)
        if (e.contains("path")) c.byPath[e["path"].get<std::string>()] = &e;
    if (const auto errs = man.find("errors"); errs != man.end() && errs->is_array())
        for (const auto& er : *errs) c.Warn("UE 내보내기 오류: " + er.get<std::string>());

    // 순서: 텍스처 → 머티리얼 → 스켈레탈 메시(스켈레톤) → 정적 메시 → 애니메이션 → 사운드 → 레벨
    for (const json& e : assets)
        if (e.value("class", std::string()) == "Texture2D") PortTexture(c, e);
    for (const json& e : assets) {
        const std::string cls = e.value("class", std::string());
        if (cls.find("Material") != std::string::npos && !e.contains("file")) PortMaterial(c, e);
    }
    for (const json& e : assets)
        if (e.value("class", std::string()) == "SkeletalMesh") PortMesh(c, e, true);
    for (const json& e : assets)
        if (e.value("class", std::string()) == "StaticMesh") PortMesh(c, e, false);
    if (options.importAnimations)
        for (const json& e : assets)
            if (e.value("class", std::string()) == "AnimSequence") PortAnim(c, e);
    for (const json& e : assets)
        if (e.value("class", std::string()) == "SoundWave") PortSound(c, e);
    for (const json& e : assets) {
        const std::string cls = e.value("class", std::string());
        if (e.contains("skipped") && cls != "Skeleton" && cls != "World") c.Warn(cls + " " + e.value("path", std::string()) + ": 지원하지 않는 형식");
    }
    if (options.importScenes)
        for (const json& lv : man.value("levels", json::array())) PortLevel(c, lv);
    AssetManager::Rescan();
    res.ok = true;
    CE_LOGI(Import, "%s", res.Summary().c_str());
    return res;
}

} // namespace ce::editor
