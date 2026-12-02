// GC 조사 도구: 사람이 읽는 이름 · 추정 크기 · 타입별 집계 · 누수 검사 (docs/GC.md "조사 도구").
// 참조 경로(FindRootPath)·목록 순회(ForEachObject)는 GC 목록을 직접 보는 GC.cpp 에 있고, 여기서는 그것을 엮는다.
#include "ce/GC.h"

#include <algorithm>
#include <cstdio>
#include <unordered_map>

#include "ce/Asset.h"
#include "ce/GameObject.h"
#include "ce/Log.h"

namespace ce::GC {

std::string Describe(const Object& obj)
{
    const TypeInfo& t = obj.GetType();
    std::string s = t.name ? t.name : "Object";
    if (const auto* go = obj.Cast<GameObject>()) return s + " '" + go->name + "'";
    if (const auto* c = obj.Cast<Component>()) return s + (c->Owner() ? " ('" + c->Owner()->name + "' 의 컴포넌트)" : " (주인 없음)");
    if (const auto* a = obj.Cast<Asset>()) return s + " '" + (a->name.empty() ? a->guid : a->name) + "'";
    char buf[32];
    std::snprintf(buf, sizeof(buf), " #%u", obj.GcIndex());
    return s + buf;
}

size_t EstimateBytes(const Object& obj)
{
    if (const auto* t = obj.Cast<TextureAsset>()) return t->pixels.capacity();
    if (const auto* m = obj.Cast<MeshAsset>())
        return m->vertices.capacity() * sizeof(SkinnedVertex) + m->indices.capacity() * sizeof(uint32_t) + m->inverseBind.capacity() * sizeof(Mat4);
    if (const auto* a = obj.Cast<AnimClipAsset>()) return a->keys.capacity() * sizeof(Transform);
    if (const auto* s = obj.Cast<SoundAsset>()) return s->pcm.capacity() * sizeof(float);
    if (const auto* k = obj.Cast<SkeletonAsset>()) return k->bones.capacity() * sizeof(Bone);
    return 0;
}

std::vector<TypeCount> Census()
{
    std::unordered_map<const TypeInfo*, TypeCount> byType;
    ForEachObject([&](const ObjectInfo& i) {
        const TypeInfo* t = &i.obj->GetType();
        TypeCount& c = byType[t];
        c.type = t;
        ++c.count;
        switch (i.ownership) {
        case GcOwnership::Gc: ++c.gc; break;
        case GcOwnership::Cache: ++c.cache; break;
        default: ++c.external; break;
        }
        if (i.rooted) ++c.rooted;
        if (i.pendingKill) ++c.pendingKill;
        c.bytes += EstimateBytes(*i.obj);
    });
    std::vector<TypeCount> out;
    out.reserve(byType.size());
    for (auto& [t, c] : byType) out.push_back(c);
    std::sort(out.begin(), out.end(), [](const TypeCount& a, const TypeCount& b) {
        if (a.count != b.count) return a.count > b.count;
        return std::string(a.type->name) < std::string(b.type->name);
    });
    return out;
}

std::vector<Leak> FindLeaksSince(uint64_t afterBirth, uint64_t upToBirth, const std::function<bool(const Object*)>& ignore, size_t maxPaths)
{
    // 진행 중인 증분 주기는 이미 살림 표시를 했을 수 있다 → 마저 끝내고 새 주기를 처음부터 끝까지 한 번 더
    if (IsCollecting()) Collect(true);
    Collect(true);
    struct Suspect { const Object* obj; bool gcOwned; };
    std::vector<Suspect> suspects;
    ForEachObject([&](const ObjectInfo& i) {
        if (i.birth <= afterBirth || i.birth > upToBirth || i.pendingKill) return;
        // GC 소유가 살아 있음 = 어딘가 루트에서 아직 닿는다. GameObject·컴포넌트는 월드가 지웠어야 한다
        const bool gcOwned = i.ownership == GcOwnership::Gc;
        if (gcOwned || i.obj->IsA<GameObject>() || i.obj->IsA<Component>()) suspects.push_back({ i.obj, gcOwned });
    });
    // 목록 잠금 밖에서 거른다 (CDO 조회는 다른 잠금을 잡는다): 클래스 기본 오브젝트는 처음 쓸 때 만들어져 끝까지 남는 것이 정상
    std::erase_if(suspects, [&](const Suspect& s) {
        const TypeInfo& t = s.obj->GetType();
        if (t.HasDefaultObject() && t.DefaultObject() == s.obj) return true;
        return ignore && ignore(s.obj);
    });
    std::stable_sort(suspects.begin(), suspects.end(), [](const Suspect& a, const Suspect& b) { return a.gcOwned && !b.gcOwned; });
    // 경로는 GC 소유에만 (C++ 소유는 경로가 늘 자기 자신) — 너비 우선 탐색 한 번으로
    std::vector<const Object*> pathTargets;
    for (const Suspect& s : suspects)
        if (s.gcOwned && pathTargets.size() < maxPaths) pathTargets.push_back(s.obj);
    std::vector<std::vector<PathStep>> paths;
    if (!pathTargets.empty()) FindRootPaths(pathTargets, paths);
    std::vector<Leak> out;
    out.reserve(suspects.size());
    for (size_t i = 0; i < suspects.size(); ++i) {
        Leak l;
        l.obj = suspects[i].obj;
        l.name = Describe(*l.obj);
        if (i < paths.size()) l.path = std::move(paths[i]);
        out.push_back(std::move(l));
    }
    return out;
}

std::string FormatPath(const std::vector<PathStep>& path)
{
    std::string s;
    for (size_t i = 0; i < path.size(); ++i) {
        const std::string name = path[i].obj ? Describe(*path[i].obj) : "?";
        if (i == 0) s += name + " [" + path[i].via + "]";
        else s += " → " + name + " (" + path[i].via + ")";
    }
    return s;
}

} // namespace ce::GC
