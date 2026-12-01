#include "FbxImporter.h"
#include "TextureImporter.h"
#include "ce/Asset.h"
#include "ce/CrashReporter.h"
#include "ce/Log.h"

#include <SDL3/SDL.h>
#include "ufbx.h"
#include "meshoptimizer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <unordered_map>

namespace ce::editor {

namespace {

constexpr int kMaxSkinBones = 128; // skinned.vert.hlsl 의 uBones 크기

Mat4 ToMat4(const ufbx_matrix& m)
{
    Mat4 r;
    for (int c = 0; c < 4; ++c)
        for (int k = 0; k < 3; ++k) r.m[c * 4 + k] = static_cast<float>(m.cols[c].v[k]);
    r.m[3] = r.m[7] = r.m[11] = 0.0f;
    r.m[15] = 1.0f;
    return r;
}

Transform ToTransform(const ufbx_transform& t)
{
    Transform r;
    r.t = { static_cast<float>(t.translation.x), static_cast<float>(t.translation.y), static_cast<float>(t.translation.z) };
    r.r = { static_cast<float>(t.rotation.x), static_cast<float>(t.rotation.y), static_cast<float>(t.rotation.z), static_cast<float>(t.rotation.w) };
    r.s = { static_cast<float>(t.scale.x), static_cast<float>(t.scale.y), static_cast<float>(t.scale.z) };
    return r;
}

std::string FileStem(const std::string& path)
{
    size_t s = path.find_last_of("/\\");
    std::string f = s == std::string::npos ? path : path.substr(s + 1);
    size_t d = f.find_last_of('.');
    return d == std::string::npos ? f : f.substr(0, d);
}

std::string SafeName(std::string s)
{
    for (char& c : s)
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || c == '.') c = '_';
    if (s.empty()) s = "Unnamed";
    return s;
}

// 같은 경로의 애셋이 있으면 GUID 를 이어받아 덮어쓴다
template <class T> bool SaveAsset(const std::shared_ptr<T>& a, const std::string& relDir, const std::string& name)
{
    const std::string dir = AssetManager::ContentDir() + (relDir.empty() ? "" : "/" + relDir);
    SDL_CreateDirectory(dir.c_str());
    a->name = name;
    a->path = dir + "/" + name + AssetTypeExtension(a->Type());
    if (const AssetManager::Entry* e = AssetManager::FindByPath(a->path)) a->guid = e->guid;
    if (a->guid.empty()) a->guid = AssetManager::NewGuid();
    AssetManager::Unload(a->guid); // 다음 Load 때 새 데이터를 읽도록
    return AssetManager::Save(*a);
}

struct VertexKey
{
    SkinnedVertex v;
    bool operator==(const VertexKey& o) const { return std::memcmp(&v, &o.v, sizeof(v)) == 0; }
};
struct VertexHash
{
    size_t operator()(const VertexKey& k) const
    {
        const auto* p = reinterpret_cast<const uint8_t*>(&k.v);
        size_t h = 1469598103934665603ull;
        for (size_t i = 0; i < sizeof(k.v); ++i) h = (h ^ p[i]) * 1099511628211ull;
        return h;
    }
};

} // namespace

FbxImportResult ImportFbx(const std::string& fbxPath, const FbxImportOptions& opt)
{
    FbxImportResult res;
    const Uint64 importStart = SDL_GetTicksNS();
    Crash::Breadcrumb("Import", "FBX " + fbxPath);
    CE_LOGD(Import, "FBX 가져오기 시작: %s (배율 %.3f, 대상 %s)", fbxPath.c_str(), static_cast<double>(opt.scale), opt.targetDir.c_str());
    ufbx_load_opts lo = {};
    lo.target_axes = ufbx_axes_right_handed_y_up;
    // Y 축 회전: 목표 좌표계의 오른쪽·앞 축을 돌려 메시·뼈·애니메이션을 한꺼번에 돌린다 (포팅 시 원본 엔진 좌표와 맞추기)
    switch (((opt.yawDegrees % 360) + 360) % 360) {
    case 90:  lo.target_axes = { UFBX_COORDINATE_AXIS_NEGATIVE_Z, UFBX_COORDINATE_AXIS_POSITIVE_Y, UFBX_COORDINATE_AXIS_POSITIVE_X }; break;
    case 180: lo.target_axes = { UFBX_COORDINATE_AXIS_NEGATIVE_X, UFBX_COORDINATE_AXIS_POSITIVE_Y, UFBX_COORDINATE_AXIS_NEGATIVE_Z }; break;
    case 270: lo.target_axes = { UFBX_COORDINATE_AXIS_POSITIVE_Z, UFBX_COORDINATE_AXIS_POSITIVE_Y, UFBX_COORDINATE_AXIS_NEGATIVE_X }; break;
    default: break;
    }
    lo.target_unit_meters = 1.0f / std::max(opt.scale, 1e-6f);
    lo.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY; // 루트를 단위 행렬로 — 축·단위 변환을 데이터에 굽는다
    lo.generate_missing_normals = true;
    ufbx_error err;
    ufbx_scene* scene = ufbx_load_file(fbxPath.c_str(), &lo, &err);
    if (!scene) {
        char buf[512];
        ufbx_format_error(buf, sizeof(buf), &err);
        res.error = std::string("FBX 읽기 실패: ") + buf;
        CE_LOGE(Import, "%s", res.error.c_str());
        return res;
    }
    // 예외(bad_alloc 등)로 빠져나가도 씬이 새지 않게 RAII 로 해제
    struct SceneDeleter { void operator()(ufbx_scene* s) const { ufbx_free_scene(s); } };
    const std::unique_ptr<ufbx_scene, SceneDeleter> sceneGuard(scene);
    const std::string stem = SafeName(FileStem(fbxPath));
    const std::string relDir = opt.targetDir;

    // ─── 1) 뼈 노드 수집: 스킨 클러스터의 뼈 + 뼈 속성 노드 + 그 조상 (루트 제외) ───
    std::vector<const ufbx_node*> boneNodes;
    std::unordered_map<const ufbx_node*, int> boneIndex;
    {
        std::vector<const ufbx_node*> marks;
        for (size_t i = 0; i < scene->nodes.count; ++i) {
            const ufbx_node* n = scene->nodes.data[i];
            if (n->bone) marks.push_back(n);
        }
        for (size_t i = 0; i < scene->skin_clusters.count; ++i)
            if (scene->skin_clusters.data[i]->bone_node) marks.push_back(scene->skin_clusters.data[i]->bone_node);
        std::unordered_map<const ufbx_node*, bool> keep;
        for (const ufbx_node* n : marks)
            for (const ufbx_node* p = n; p && !p->is_root; p = p->parent) {
                if (p->mesh && !p->bone && p != n) break; // 메시 노드 위로는 올라가지 않음
                keep[p] = true;
            }
        // 부모가 앞에 오도록 깊이 순 정렬 (같은 깊이는 원래 순서)
        std::vector<const ufbx_node*> ordered;
        for (size_t i = 0; i < scene->nodes.count; ++i)
            if (keep.count(scene->nodes.data[i])) ordered.push_back(scene->nodes.data[i]);
        std::stable_sort(ordered.begin(), ordered.end(), [](const ufbx_node* a, const ufbx_node* b) { return a->node_depth < b->node_depth; });
        for (const ufbx_node* n : ordered) {
            boneIndex[n] = static_cast<int>(boneNodes.size());
            boneNodes.push_back(n);
        }
    }

    // ─── 2) 스켈레톤: 지정·자동 공유·새로 만들기 ───
    std::shared_ptr<SkeletonAsset> skeleton;
    std::vector<int> toSkel(boneNodes.size(), -1); // FBX 뼈 → 스켈레톤 뼈
    if (!boneNodes.empty()) {
        auto matches = [&](const SkeletonAsset& s) {
            for (const ufbx_node* n : boneNodes)
                if (s.FindBone(n->name.data) < 0) return false;
            return true;
        };
        if (!opt.useSkeletonGuid.empty()) {
            skeleton = AssetManager::Get<SkeletonAsset>(AssetRef{ opt.useSkeletonGuid });
            if (skeleton && skeleton->bones.empty()) skeleton.reset(); // 뼈 0개 스켈레톤은 쓸 수 없다
            if (!skeleton) res.messages.push_back("지정한 스켈레톤을 찾지 못해 새로 만듭니다");
        } else if (opt.autoShareSkeleton) {
            for (const AssetManager::Entry& e : AssetManager::Entries()) {
                if (e.type != AssetType::Skeleton) continue;
                auto s = AssetManager::Get<SkeletonAsset>(AssetRef{ e.guid });
                if (s && matches(*s)) {
                    skeleton = s;
                    break;
                }
            }
        }
        if (skeleton) {
            res.skeletonShared = true;
            int missing = 0;
            for (size_t i = 0; i < boneNodes.size(); ++i) {
                toSkel[i] = skeleton->FindBone(boneNodes[i]->name.data);
                if (toSkel[i] < 0) ++missing;
            }
            res.messages.push_back("기존 스켈레톤 공유: " + skeleton->name + (missing ? " (이름이 없는 뼈 " + std::to_string(missing) + "개는 가중치에서 빠짐)" : ""));
            // 이름이 없는 뼈는 -1 로 둔다: 가중치 단계에서 건너뛰고(남은 가중치 재정규화) 역바인드도 덮어쓰지 않는다
        } else {
            skeleton = std::make_shared<SkeletonAsset>();
            for (size_t i = 0; i < boneNodes.size(); ++i) {
                const ufbx_node* n = boneNodes[i];
                Bone b;
                b.name = n->name.data;
                b.parent = (n->parent && boneIndex.count(n->parent)) ? boneIndex[n->parent] : -1;
                b.bindLocal = ToTransform(n->local_transform);
                skeleton->bones.push_back(b);
                toSkel[i] = static_cast<int>(i);
            }
            if (!SaveAsset(skeleton, relDir, stem + "_Skeleton")) {
                res.error = "스켈레톤 저장 실패";
                return res;
            }
            res.messages.push_back("스켈레톤 생성: " + skeleton->name + " (뼈 " + std::to_string(skeleton->bones.size()) + "개)");
        }
        res.skeletonGuid = skeleton->guid;
        if (skeleton->bones.size() > static_cast<size_t>(kMaxSkinBones))
            res.messages.push_back("경고: 뼈가 128개를 넘습니다 — 128번 이후 뼈의 가중치는 버리고 나머지로 재정규화합니다");
    }

    // ─── 3) 메시: 모든 메시 노드를 하나의 메시 애셋으로 (재질별 서브메시) ───
    if (opt.importMesh) {
        auto mesh = std::make_shared<MeshAsset>();
        bool anySkinned = false;
        if (skeleton) {
            mesh->inverseBind.assign(skeleton->bones.size(), Mat4::Identity());
            // 메시가 없는 뼈의 역바인드는 기준 포즈의 역행렬 (뼈 표시용)
            std::vector<Mat4> model;
            std::vector<Transform> local;
            skeleton->BindPose(local);
            skeleton->LocalToModel(local, model);
            for (size_t i = 0; i < model.size(); ++i) mesh->inverseBind[i] = model[i].Inverse();
        }
        std::unordered_map<VertexKey, uint32_t, VertexHash> dedupe;
        std::map<std::string, std::vector<uint32_t>> byMaterial; // 재질 이름 → 인덱스
        std::map<std::string, Color> materialColor;
        // FBX 재질 → 머티리얼 애셋 (베이스 컬러·노멀·발광 텍스처는 FBX 옆 파일에서 가져온다)
        std::map<std::string, std::string> materialGuid; // 재질 이름 → 머티리얼 GUID
        {
            const std::string fbxDir = fbxPath.substr(0, fbxPath.find_last_of("/\\") == std::string::npos ? 0 : fbxPath.find_last_of("/\\"));
            // 텍스처는 FBX 폴더(하위 포함) 안에서만 찾는다: 악성 FBX 의 절대경로·'..' 로 디스크 임의 파일을 content 로 끌어오지 않게
            namespace fs = std::filesystem;
            auto P = [](const std::string& s) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size())); };
            std::error_code fec;
            const fs::path baseDir = fs::weakly_canonical(P(fbxDir.empty() ? std::string(".") : fbxDir), fec);
            auto insideFbxDir = [&](const fs::path& p) {
                std::error_code ec;
                const fs::path c = fs::weakly_canonical(p, ec);
                if (ec) return false;
                const fs::path rel = c.lexically_relative(baseDir);
                return !rel.empty() && *rel.begin() != "..";
            };
            auto textureFor = [&](const ufbx_texture* t, int srgb) -> std::string {
                if (!t) return "";
                std::string file;
                std::vector<fs::path> candidates;
                if (t->filename.length) candidates.push_back(P(t->filename.data));
                if (t->relative_filename.length) candidates.push_back(P(fbxDir) / P(t->relative_filename.data));
                if (t->filename.length) candidates.push_back(P(fbxDir) / P(t->filename.data).filename()); // 작업자 PC 절대경로 → FBX 옆 같은 이름
                for (const fs::path& c : candidates) {
                    const std::u8string u = c.u8string();
                    const std::string s(reinterpret_cast<const char*>(u.data()), u.size());
                    if (insideFbxDir(c) && SDL_GetPathInfo(s.c_str(), nullptr)) {
                        file = s;
                        break;
                    }
                }
                if (file.empty()) {
                    res.messages.push_back(std::string("텍스처 파일을 찾지 못함: ") + (t->relative_filename.length ? t->relative_filename.data : "?"));
                    return "";
                }
                // 다시 가져오기: 이미 있는 텍스처는 사용자가 고친 sRGB·밉맵을 유지한다 (-1 = 옛 애셋 값 유지, ImportTexture 참고)
                const std::string texPath = AssetManager::ContentDir() + "/" + relDir + "/Textures/" + FileStem(file) + AssetTypeExtension(AssetType::Texture);
                const bool texExists = AssetManager::FindByPath(texPath) != nullptr;
                auto tex = ImportTexture(file, relDir + "/Textures", texExists ? -1 : srgb);
                return tex ? tex->guid : "";
            };
            for (size_t mi = 0; opt.importMaterials && mi < scene->materials.count; ++mi) {
                const ufbx_material* um = scene->materials.data[mi];
                const std::string mname = um->name.data;
                // 다시 가져오기: 이미 있는 머티리얼은 사용자가 고쳤을 수 있으니 덮어쓰지 않는다 (텍스처는 아래에서 새로 가져온다)
                const std::string matName = SafeName(stem + "_" + mname);
                const std::string matPath = AssetManager::ContentDir() + "/" + relDir + "/Materials/" + matName + AssetTypeExtension(AssetType::Material);
                if (const AssetManager::Entry* existing = AssetManager::FindByPath(matPath)) {
                    textureFor(um->pbr.base_color.texture ? um->pbr.base_color.texture : um->fbx.diffuse_color.texture, 1);
                    textureFor(um->pbr.normal_map.texture ? um->pbr.normal_map.texture : um->fbx.normal_map.texture, 0);
                    textureFor(um->pbr.emission_color.texture, 1);
                    materialGuid[mname] = existing->guid;
                    res.messages.push_back("기존 머티리얼 유지: " + matName);
                    continue;
                }
                auto mat = std::make_shared<MaterialAsset>();
                const ufbx_material_map& bc = um->pbr.base_color.has_value ? um->pbr.base_color : um->fbx.diffuse_color;
                mat->baseColor = { static_cast<float>(bc.value_vec4.x), static_cast<float>(bc.value_vec4.y), static_cast<float>(bc.value_vec4.z), 1.0f };
                if (um->pbr.roughness.has_value) mat->roughness = std::clamp(static_cast<float>(um->pbr.roughness.value_real), 0.02f, 1.0f);
                if (um->pbr.metalness.has_value) mat->metallic = std::clamp(static_cast<float>(um->pbr.metalness.value_real), 0.0f, 1.0f);
                mat->baseColorMap.guid = textureFor(um->pbr.base_color.texture ? um->pbr.base_color.texture : um->fbx.diffuse_color.texture, 1);
                if (mat->baseColorMap.IsSet()) mat->baseColor = { 1, 1, 1, 1 };
                mat->normalMap.guid = textureFor(um->pbr.normal_map.texture ? um->pbr.normal_map.texture : um->fbx.normal_map.texture, 0);
                mat->emissiveMap.guid = textureFor(um->pbr.emission_color.texture, 1);
                if (um->pbr.emission_factor.has_value && um->pbr.emission_color.has_value) {
                    const float f = static_cast<float>(um->pbr.emission_factor.value_real);
                    mat->emissive = { static_cast<float>(um->pbr.emission_color.value_vec4.x), static_cast<float>(um->pbr.emission_color.value_vec4.y),
                                      static_cast<float>(um->pbr.emission_color.value_vec4.z), 1 };
                    mat->emissiveIntensity = (mat->emissive.r + mat->emissive.g + mat->emissive.b) > 0.0f ? f : 0.0f;
                }
                if (SaveAsset(mat, relDir + "/Materials", SafeName(stem + "_" + mname))) materialGuid[mname] = mat->guid;
            }
            if (!materialGuid.empty()) res.messages.push_back("머티리얼 " + std::to_string(materialGuid.size()) + "개");
        }
        std::vector<uint32_t> tri(64);
        Vec3 bmin{ 1e30f, 1e30f, 1e30f }, bmax{ -1e30f, -1e30f, -1e30f };

        auto inverseTranspose = [](const Mat4& m) {
            const Mat4 inv = m.Inverse();
            Mat4 t;
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r) t.m[c * 4 + r] = inv.m[r * 4 + c];
            return t;
        };
        // 역바인드를 먼저 모두 채운다: 뼈에 붙은 강체 메시는 그 뼈의 역바인드로 바인드 공간 위치를 계산하므로
        // 스킨 메시보다 먼저 나와도 같은 값을 써야 한다
        if (skeleton) {
            for (size_t ni = 0; ni < scene->nodes.count; ++ni) {
                const ufbx_node* node = scene->nodes.data[ni];
                const ufbx_mesh* m = node->mesh;
                if (!m || boneIndex.count(node) || !m->skin_deformers.count) continue;
                const ufbx_skin_deformer* skin = m->skin_deformers.data[0];
                for (size_t c = 0; c < skin->clusters.count; ++c) {
                    const ufbx_skin_cluster* cl = skin->clusters.data[c];
                    if (!cl->bone_node || !boneIndex.count(cl->bone_node)) continue;
                    const int sb = toSkel[boneIndex[cl->bone_node]];
                    if (sb < 0 || static_cast<size_t>(sb) >= mesh->inverseBind.size()) continue; // 공유 스켈레톤에 없는 뼈
                    // 정점은 "바인드 월드 공간"으로 저장 → 역바인드 = bind_to_world 의 역
                    mesh->inverseBind[sb] = ToMat4(cl->bind_to_world).Inverse();
                }
            }
        }
        // 스킨 FBX 안의, 어느 뼈 아래에도 없는 정적 파트(받침대 등)용 뼈: 애니메이션 트랙이 없는 단위 행렬 뼈.
        // 예전에는 0번 뼈(보통 엉덩이)를 따라 움직였다. 스켈레톤에 없으면 끝에 추가한다 (공유 스켈레톤이면 그 애셋에)
        constexpr const char* kStaticBoneName = "__Static";
        int staticBone = -1;
        bool staticBoneNew = false, staticUsed = false, staticOverflow = false;
        if (skeleton) {
            staticBone = skeleton->FindBone(kStaticBoneName);
            if (staticBone < 0) {
                staticBone = static_cast<int>(skeleton->bones.size());
                staticBoneNew = true;
            }
            if (staticBone >= kMaxSkinBones) staticBone = -1;
        }
        Mat4 skelParentInv = Mat4::Identity(); // 뼈 루트의 부모 노드(Armature 등) 월드 변환의 역
        if (!boneNodes.empty() && boneNodes[0]->parent) skelParentInv = ToMat4(boneNodes[0]->parent->node_to_world).Inverse();

        for (size_t ni = 0; ni < scene->nodes.count; ++ni) {
            const ufbx_node* node = scene->nodes.data[ni];
            const ufbx_mesh* m = node->mesh;
            if (!m || boneIndex.count(node)) continue;
            const ufbx_skin_deformer* skin = (skeleton && m->skin_deformers.count) ? m->skin_deformers.data[0] : nullptr;
            if (skin) anySkinned = true;
            const Mat4 geomToWorld = ToMat4(node->geometry_to_world);
            const Mat4 normalMat = inverseTranspose(geomToWorld);
            // 스킨이 없는 메시: 가장 가까운 조상 뼈에 강체로 붙인다. 지금 포즈에서의 뼈 기준 상대 위치를
            // 그 뼈의 바인드 포즈 위에 놓아 역바인드와 같은 공간에 저장한다 (지금 포즈 = 바인드 포즈면 그대로 월드 위치)
            int rigidBone = -1;
            Mat4 rigidMat = geomToWorld;
            if (skeleton && !skin) {
                for (const ufbx_node* p = node->parent; p && !p->is_root; p = p->parent) {
                    const auto it = boneIndex.find(p);
                    if (it == boneIndex.end()) continue;
                    const int sb = toSkel[static_cast<size_t>(it->second)];
                    if (sb < 0 || sb >= kMaxSkinBones || static_cast<size_t>(sb) >= mesh->inverseBind.size()) continue; // 공유 스켈레톤에 없으면 더 위로
                    rigidBone = sb;
                    rigidMat = mesh->inverseBind[static_cast<size_t>(sb)].Inverse() * ToMat4(p->node_to_world).Inverse() * geomToWorld;
                    break;
                }
                if (rigidBone < 0) {
                    if (staticBone >= 0) {
                        rigidBone = staticBone;
                        staticUsed = true;
                        // 스킨 정점은 렌더 때 (스켈레톤 모델 공간) = (월드) × (뼈 루트 부모의 월드)⁻¹ 로 놓이므로 같은 공간으로 맞춘다
                        rigidMat = skelParentInv * geomToWorld;
                    } else {
                        staticOverflow = true;
                    }
                }
            }
            const Mat4 rigidNormal = rigidBone >= 0 ? inverseTranspose(rigidMat) : normalMat;
            for (size_t pi = 0; pi < m->material_parts.count; ++pi) {
                const ufbx_mesh_part& part = m->material_parts.data[pi];
                if (part.num_triangles == 0) continue;
                std::string matName = "Default";
                Color col{ 0.8f, 0.8f, 0.8f, 1 };
                if (part.index < m->materials.count && m->materials.data[part.index]) {
                    const ufbx_material* mat = m->materials.data[part.index];
                    matName = mat->name.data;
                    const ufbx_material_map& bc = mat->pbr.base_color.has_value ? mat->pbr.base_color : mat->fbx.diffuse_color;
                    col = { static_cast<float>(bc.value_vec4.x), static_cast<float>(bc.value_vec4.y), static_cast<float>(bc.value_vec4.z), 1.0f };
                }
                materialColor[matName] = col;
                std::vector<uint32_t>& out = byMaterial[matName];
                for (size_t fi = 0; fi < part.face_indices.count; ++fi) {
                    const ufbx_face face = m->faces.data[part.face_indices.data[fi]];
                    if (face.num_indices < 3) continue;
                    if (tri.size() < face.num_indices * 3) tri.resize(face.num_indices * 3);
                    const uint32_t nt = ufbx_triangulate_face(tri.data(), tri.size(), m, face);
                    for (uint32_t k = 0; k < nt * 3; ++k) {
                        const uint32_t corner = tri[k];
                        const ufbx_vec3 p = ufbx_get_vertex_vec3(&m->vertex_position, corner);
                        const ufbx_vec3 n = m->vertex_normal.exists ? ufbx_get_vertex_vec3(&m->vertex_normal, corner) : ufbx_vec3{ 0, 1, 0 };
                        SkinnedVertex v{};
                        Vec3 pos{ static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z) };
                        Vec3 nor{ static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z) };
                        if (m->vertex_uv.exists) {
                            const ufbx_vec2 uv = ufbx_get_vertex_vec2(&m->vertex_uv, corner);
                            v.uv[0] = static_cast<float>(uv.x);
                            v.uv[1] = 1.0f - static_cast<float>(uv.y);
                        }
                        v.weights[0] = 1.0f;
                        if (skin) {
                            const uint32_t vi = m->vertex_indices.data[corner];
                            const ufbx_skin_vertex sv = skin->vertices.data[vi];
                            float wsum = 0.0f;
                            int count = 0;
                            Mat4 bindWorld; // 가장 큰 가중치 클러스터 기준으로 바인드 월드 위치 계산
                            bool haveBind = false;
                            for (uint32_t w = 0; w < sv.num_weights && count < 4; ++w) {
                                const ufbx_skin_weight sw = skin->weights.data[sv.weight_begin + w];
                                const ufbx_skin_cluster* cl = skin->clusters.data[sw.cluster_index];
                                if (!cl->bone_node || !boneIndex.count(cl->bone_node)) continue;
                                const int sb = toSkel[boneIndex[cl->bone_node]];
                                // 셰이더 뼈 배열(128) 밖 인덱스는 버린다 — 남은 가중치는 아래에서 재정규화
                                if (sb < 0 || sb >= kMaxSkinBones) continue;
                                v.bones[count] = static_cast<uint8_t>(sb);
                                v.weights[count] = static_cast<float>(sw.weight);
                                wsum += v.weights[count];
                                if (!haveBind) {
                                    bindWorld = ToMat4(cl->bind_to_world) * ToMat4(cl->geometry_to_bone);
                                    haveBind = true;
                                }
                                ++count;
                            }
                            if (wsum > 0.0f) {
                                for (int w = 0; w < 4; ++w) v.weights[w] /= wsum;
                            } else { // 유효한 가중치가 없는 정점: 0번 뼈를 따라가지 않게 정적 뼈에 묶는다
                                v.weights[0] = 1.0f;
                                if (staticBone >= 0) {
                                    v.bones[0] = static_cast<uint8_t>(staticBone);
                                    staticUsed = true;
                                }
                            }
                            if (haveBind) {
                                pos = bindWorld.TransformPoint(pos);
                                nor = Normalize(bindWorld.TransformDir(nor));
                            } else if (staticBone >= 0) {
                                const Mat4 sm = skelParentInv * geomToWorld;
                                pos = sm.TransformPoint(pos);
                                nor = Normalize(inverseTranspose(sm).TransformDir(nor));
                            } else {
                                pos = geomToWorld.TransformPoint(pos);
                                nor = Normalize(normalMat.TransformDir(nor));
                            }
                        } else {
                            pos = rigidMat.TransformPoint(pos);
                            nor = Normalize(rigidNormal.TransformDir(nor));
                            if (rigidBone >= 0) {
                                // 뼈에 붙은 강체 메시는 그 뼈를 100% 따르고, 뼈 밖 정적 파트는 움직이지 않는 __Static 뼈에 묶는다
                                v.bones[0] = static_cast<uint8_t>(rigidBone);
                                if (rigidBone != staticBone) anySkinned = true;
                            }
                        }
                        std::memcpy(v.pos, &pos, sizeof(v.pos));
                        std::memcpy(v.normal, &nor, sizeof(v.normal));
                        for (int a = 0; a < 3; ++a) {
                            bmin[a] = std::min(bmin[a], pos[a]);
                            bmax[a] = std::max(bmax[a], pos[a]);
                        }
                        VertexKey key{ v };
                        auto [it, inserted] = dedupe.emplace(key, static_cast<uint32_t>(mesh->vertices.size()));
                        if (inserted) mesh->vertices.push_back(v);
                        out.push_back(it->second);
                    }
                }
            }
        }
        for (auto& [name, idx] : byMaterial) {
            SubMesh sm;
            sm.name = name;
            sm.indexStart = static_cast<uint32_t>(mesh->indices.size());
            sm.indexCount = static_cast<uint32_t>(idx.size());
            sm.color = materialColor[name];
            if (auto mg = materialGuid.find(name); mg != materialGuid.end()) sm.material = mg->second;
            mesh->indices.insert(mesh->indices.end(), idx.begin(), idx.end());
            mesh->submeshes.push_back(sm);
        }
        // ── 메시 최적화 (meshoptimizer, MIT) ──
        //   1) 서브메시별 정점 캐시 최적화 (Forsyth 계열 — GPU 정점 셰이더 재사용률 향상)
        //   2) 자동 LOD: 삼각형 50% / 25% / 10% 로 단순화 (Garland-Heckbert 이차 오차 기반), 줄어드는 양이 적으면 중단
        if (!mesh->indices.empty()) {
            const size_t vcount = mesh->vertices.size();
            for (const SubMesh& sm : mesh->submeshes)
                meshopt_optimizeVertexCache(&mesh->indices[sm.indexStart], &mesh->indices[sm.indexStart], sm.indexCount, vcount);
            const float ratios[3] = { 0.5f, 0.25f, 0.1f };
            const float screens[3] = { 0.45f, 0.2f, 0.08f }; // 화면 높이 대비 크기가 이보다 작으면 이 LOD
            size_t prevTotal = mesh->indices.size();
            for (int li = 0; li < 3; ++li) {
                MeshAsset::Lod lod;
                lod.screenSize = screens[li];
                std::vector<uint32_t> lodIndices;
                size_t total = 0;
                for (const SubMesh& sm : mesh->submeshes) {
                    const size_t target = std::max<size_t>(3, static_cast<size_t>(sm.indexCount * ratios[li]) / 3 * 3);
                    std::vector<uint32_t> out(sm.indexCount);
                    float simplifyErr = 0.0f;
                    size_t n = meshopt_simplify(out.data(), &mesh->indices[sm.indexStart], sm.indexCount, mesh->vertices[0].pos, vcount,
                                                sizeof(SkinnedVertex), target, 0.05f, meshopt_SimplifyLockBorder, &simplifyErr);
                    if (n == 0) { // 너무 줄면 원래 것 유지
                        n = sm.indexCount;
                        std::copy(mesh->indices.begin() + sm.indexStart, mesh->indices.begin() + sm.indexStart + sm.indexCount, out.begin());
                    }
                    out.resize(n);
                    meshopt_optimizeVertexCache(out.data(), out.data(), n, vcount);
                    SubMesh s = sm;
                    s.indexStart = static_cast<uint32_t>(mesh->indices.size() + lodIndices.size());
                    s.indexCount = static_cast<uint32_t>(n);
                    lod.submeshes.push_back(s);
                    lodIndices.insert(lodIndices.end(), out.begin(), out.end());
                    total += n;
                }
                if (total > prevTotal * 85 / 100) break; // 15% 미만으로 줄면 의미 없음
                mesh->indices.insert(mesh->indices.end(), lodIndices.begin(), lodIndices.end());
                mesh->lods.push_back(std::move(lod));
                prevTotal = total;
            }
            if (!mesh->lods.empty()) {
                std::string desc = "LOD " + std::to_string(mesh->lods.size()) + "단계 (삼각형";
                for (const auto& l : mesh->lods) {
                    size_t t = 0;
                    for (const SubMesh& s : l.submeshes) t += s.indexCount / 3;
                    desc += " " + std::to_string(t);
                }
                res.messages.push_back(desc + ")");
            }
        }
        if (!mesh->vertices.empty()) {
            mesh->boundsMin = bmin;
            mesh->boundsMax = bmax;
            if (skeleton && anySkinned && staticUsed) {
                if (staticBoneNew) {
                    Bone b; // 부모 없음·단위 변환·애니메이션 트랙 없음 → 언제나 제자리
                    b.name = kStaticBoneName;
                    b.parent = -1;
                    skeleton->bones.push_back(b);
                    if (AssetManager::Save(*skeleton))
                        res.messages.push_back("뼈에 붙지 않은 정적 파트용 '" + std::string(kStaticBoneName) + "' 뼈를 스켈레톤 " + skeleton->name + " 에 추가");
                    else
                        res.messages.push_back("경고: 스켈레톤 저장 실패 — 정적 파트가 제자리에 있지 않을 수 있습니다");
                }
                if (mesh->inverseBind.size() <= static_cast<size_t>(staticBone)) mesh->inverseBind.resize(static_cast<size_t>(staticBone) + 1, Mat4::Identity());
                mesh->inverseBind[static_cast<size_t>(staticBone)] = Mat4::Identity();
            }
            if (skeleton && anySkinned && staticOverflow)
                res.messages.push_back("경고: 뼈가 128개라 정적 파트용 뼈를 추가하지 못했습니다 — 뼈에 붙지 않은 파트가 0번 뼈를 따라 움직입니다");
            if (skeleton && anySkinned) mesh->skeleton.guid = skeleton->guid;
            else mesh->inverseBind.clear();
            if (!SaveAsset(mesh, relDir, stem)) {
                res.error = "메시 저장 실패";
                return res;
            }
            res.meshGuid = mesh->guid;
            res.messages.push_back("메시: " + mesh->name + " (정점 " + std::to_string(mesh->vertices.size()) + ", 삼각형 " +
                                   std::to_string([&] { size_t t = 0; for (const SubMesh& s : mesh->submeshes) t += s.indexCount / 3; return t; }()) + ", 재질 " + std::to_string(mesh->submeshes.size()) +
                                   (mesh->IsSkinned() ? ", 스키닝)" : ", 정적)"));
        }
    }

    // ─── 4) 애니메이션: 스택마다 클립 하나, 뼈별 TRS 를 일정 간격으로 샘플링 ───
    if (opt.importAnimations && skeleton && !boneNodes.empty()) {
        for (size_t si = 0; si < scene->anim_stacks.count; ++si) {
            const ufbx_anim_stack* stack = scene->anim_stacks.data[si];
            const double t0 = stack->time_begin, t1 = stack->time_end;
            const double len = t1 - t0;
            if (!std::isfinite(len) || len <= 1e-6) continue;
            // 길이·샘플링 검사: 잘못된 파일이 수십억 프레임을 요구해 uint 넘침·메모리 폭주가 나지 않게
            constexpr double kMaxAnimSeconds = 3600.0;      // 1시간
            constexpr double kMaxAnimKeys = 4.0 * 1024 * 1024; // 프레임 × 뼈 상한 (키 약 420만 개 ≈ 170MB, 그 이상은 가져오기만으로 수 분 멈춤)
            const double rate = static_cast<double>(opt.sampleRate);
            if (!std::isfinite(rate) || rate <= 0.0 || rate > 1000.0) {
                res.messages.push_back("경고: 샘플링 비율이 잘못되어 애니메이션을 건너뜁니다");
                break;
            }
            const char* stackName = stack->name.data ? stack->name.data : "";
            if (len > kMaxAnimSeconds) {
                res.messages.push_back(std::string("경고: 애니메이션이 너무 깁니다 (1시간 초과) — 건너뜀: ") + stackName);
                continue;
            }
            const double frames = std::ceil(len * rate) + 1.0;
            if (frames * static_cast<double>(boneNodes.size()) > kMaxAnimKeys) {
                res.messages.push_back(std::string("경고: 애니메이션 키가 너무 많습니다 (프레임×뼈) — 건너뜀: ") + stackName);
                continue;
            }
            auto clip = std::make_shared<AnimClipAsset>();
            clip->skeleton.guid = skeleton->guid;
            clip->frameRate = opt.sampleRate;
            clip->frameCount = static_cast<uint32_t>(frames);
            clip->duration = static_cast<float>(len);
            for (const ufbx_node* n : boneNodes) clip->trackBones.push_back(n->name.data);
            clip->keys.resize(boneNodes.size() * clip->frameCount);
            for (size_t b = 0; b < boneNodes.size(); ++b)
                for (uint32_t f = 0; f < clip->frameCount; ++f) {
                    const double t = std::min(t0 + f / static_cast<double>(opt.sampleRate), t1);
                    clip->keys[b * clip->frameCount + f] = ToTransform(ufbx_evaluate_transform(stack->anim, boneNodes[b], t));
                }
            std::string clipName = stack->name.data;
            // Blender 는 "Armature|Walk" 처럼 내보낸다 → 뒤쪽만
            if (size_t bar = clipName.find_last_of('|'); bar != std::string::npos) clipName = clipName.substr(bar + 1);
            if (!SaveAsset(clip, relDir, stem + "_" + SafeName(clipName))) continue;
            res.animGuids.push_back(clip->guid);
            char line[256];
            SDL_snprintf(line, sizeof(line), "애니메이션: %s (%.2f초, %u프레임)", clip->name.c_str(), static_cast<double>(clip->duration), clip->frameCount);
            res.messages.push_back(line);
        }
    }

    AssetManager::Rescan();
    res.ok = true;
    for (const std::string& m : res.messages) CE_LOGI(Import, "FBX: %s", m.c_str());
    CE_LOGD(Import, "FBX 가져오기 완료: %s (뼈 %zu, 메시지 %zu줄, %.0f ms)", fbxPath.c_str(), boneNodes.size(), res.messages.size(),
            static_cast<double>(SDL_GetTicksNS() - importStart) * 1e-6);
    return res;
}

} // namespace ce::editor
