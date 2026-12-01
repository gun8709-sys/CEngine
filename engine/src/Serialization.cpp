#include "ce/Serialization.h"
#include "ce/CrashReporter.h"
#include "ce/GameObject.h"
#include "ce/Log.h"
#include "ce/World.h"
#include "JsonUtil.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cinttypes>
#include <climits>
#include <cmath>
#include <cstdio>

// ─── 엔진 내부 JSON 유틸 ─────────────────────────────────────────────────────

namespace ce::detail {

json Vec3ToJson(const Vec3& v) { return json::array({ v.x, v.y, v.z }); }
json ColorToJson(const Color& c) { return json::array({ c.r, c.g, c.b, c.a }); }

void JsonToFloats(const json& j, float* out, int n)
{
    if (!j.is_array()) return;
    for (int i = 0; i < n && i < static_cast<int>(j.size()); ++i)
        if (j[i].is_number()) out[i] = j[i].get<float>();
}

void JsonToVec(const json& j, Vec2& v)
{
    float f[2] = { v.x, v.y };
    JsonToFloats(j, f, 2);
    v = { f[0], f[1] };
}

void JsonToVec(const json& j, Vec3& v)
{
    float f[3] = { v.x, v.y, v.z };
    JsonToFloats(j, f, 3);
    v = { f[0], f[1], f[2] };
}

void JsonToVec(const json& j, Color& c)
{
    float f[4] = { c.r, c.g, c.b, c.a };
    JsonToFloats(j, f, 4);
    c.r = f[0]; c.g = f[1]; c.b = f[2]; c.a = f[3];
}

void JsonToVec(const json& j, Quat& q)
{
    float f[4] = { q.x, q.y, q.z, q.w };
    JsonToFloats(j, f, 4);
    q.x = f[0]; q.y = f[1]; q.z = f[2]; q.w = f[3];
}

void WriteProperties(const Object& obj, json& out)
{
    obj.GetType().ForEachProperty([&](const PropertyInfo& p) {
        switch (p.type) {
        case PropertyType::Bool:   out[p.name] = p.Get<bool>(&obj); break;
        case PropertyType::Int:    out[p.name] = p.Get<int>(&obj); break;
        case PropertyType::Float:  out[p.name] = p.Get<float>(&obj); break;
        case PropertyType::Vec3:   out[p.name] = Vec3ToJson(p.Get<Vec3>(&obj)); break;
        case PropertyType::Vec2:   out[p.name] = json::array({ p.Get<Vec2>(&obj).x, p.Get<Vec2>(&obj).y }); break;
        case PropertyType::Color:  out[p.name] = ColorToJson(p.Get<Color>(&obj)); break;
        case PropertyType::String: out[p.name] = p.Get<std::string>(&obj); break;
        case PropertyType::Asset:  out[p.name] = p.Get<AssetRef>(&obj).guid; break;
        case PropertyType::Enum: {
            const int v = p.Get<int>(&obj);
            const char* key = nullptr;
            for (const EnumEntry& e : p.enumEntries)
                if (e.value == v) key = e.name;
            if (key) out[p.name] = key;
            else out[p.name] = v;
            break;
        }
        }
    });
}

namespace {
// 파일 값은 신뢰하지 않는다: 유한하지 않으면 건너뛰고, Range 가 있으면 그 안으로, 정수는 int 범위로 자른다
bool ReadNumber(const json& v, const PropertyInfo& p, bool integral, double& out)
{
    if (!v.is_number()) return false;
    double d = v.get<double>();
    if (!std::isfinite(d)) return false;
    if (p.min < p.max) d = std::clamp(d, static_cast<double>(p.min), static_cast<double>(p.max));
    if (integral) d = std::clamp(d, static_cast<double>(INT_MIN), static_cast<double>(INT_MAX));
    out = d;
    return true;
}
} // namespace

void ReadProperties(Object& obj, const json& in)
{
    obj.GetType().ForEachProperty([&](const PropertyInfo& p) {
        auto it = in.find(p.name);
        if (it == in.end()) return;
        const json& v = *it;
        switch (p.type) {
        case PropertyType::Bool:   if (v.is_boolean()) p.Get<bool>(&obj) = v.get<bool>(); break;
        case PropertyType::Int: {
            double d = 0;
            if (ReadNumber(v, p, true, d)) p.Get<int>(&obj) = static_cast<int>(d);
            break;
        }
        case PropertyType::Float: {
            double d = 0;
            if (ReadNumber(v, p, false, d)) p.Get<float>(&obj) = static_cast<float>(d);
            break;
        }
        case PropertyType::Vec3:   JsonToVec(v, p.Get<Vec3>(&obj)); break;
        case PropertyType::Vec2:   JsonToVec(v, p.Get<Vec2>(&obj)); break;
        case PropertyType::Color:  JsonToVec(v, p.Get<Color>(&obj)); break;
        case PropertyType::String: if (v.is_string()) p.Get<std::string>(&obj) = v.get<std::string>(); break;
        case PropertyType::Asset:  if (v.is_string()) p.Get<AssetRef>(&obj).guid = v.get<std::string>(); break;
        case PropertyType::Enum: {
            double d = 0;
            if (ReadNumber(v, p, true, d)) {
                // 파일 값은 신뢰하지 않는다: 등록된 enum 값만 받는다 (범위 밖 값이 배열 인덱스로 쓰이는 것 방지)
                const int iv = static_cast<int>(d);
                for (const EnumEntry& e : p.enumEntries)
                    if (e.value == iv) p.Get<int>(&obj) = iv;
            } else if (v.is_string())
                for (const EnumEntry& e : p.enumEntries)
                    if (v.get<std::string>() == e.name) p.Get<int>(&obj) = e.value;
            break;
        }
        }
    });
}

namespace {
bool (*g_checkoutHook)(const std::string&) = nullptr;
}

void SetCheckoutHook(bool (*hook)(const std::string& path)) { g_checkoutHook = hook; }

void EnsureWritable(const std::string& path)
{
    SDL_IOStream* probe = SDL_IOFromFile(path.c_str(), "r+b");
    if (probe) {
        SDL_CloseIO(probe);
        return;
    }
    if (!SDL_GetPathInfo(path.c_str(), nullptr)) return; // 새 파일
    if (g_checkoutHook && g_checkoutHook(path)) return;
    CE_LOGW(Scene, "읽기 전용 파일입니다 (체크아웃 필요): %s", path.c_str());
}

bool WriteFileAtomic(const std::string& path, const std::vector<std::pair<const void*, size_t>>& chunks)
{
    EnsureWritable(path);
    const std::string tmp = path + ".tmp";
    SDL_IOStream* io = SDL_IOFromFile(tmp.c_str(), "wb");
    if (!io) {
        CE_LOGE(Scene, "파일 쓰기 실패 %s: %s", tmp.c_str(), SDL_GetError());
        return false;
    }
    bool ok = true;
    for (const auto& [data, size] : chunks)
        if (size && SDL_WriteIO(io, data, size) != size) ok = false;
    if (!SDL_CloseIO(io)) ok = false; // 닫을 때 플러시 실패도 실패로
    // SDL_RenamePath 는 Windows 에서 MoveFileEx(REPLACE_EXISTING), POSIX 에서 rename — 기존 파일을 한 번에 교체한다
    if (ok && !SDL_RenamePath(tmp.c_str(), path.c_str())) {
        CE_LOGE(Scene, "파일 교체 실패 %s: %s", path.c_str(), SDL_GetError());
        ok = false;
    }
    if (!ok) SDL_RemovePath(tmp.c_str());
    return ok;
}

bool WriteTextFile(const std::string& path, const std::string& text)
{
    return WriteFileAtomic(path, { { text.data(), text.size() } });
}

bool ReadTextFile(const std::string& path, std::string& out)
{
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) return false;
    out.assign(static_cast<const char*>(data), size);
    SDL_free(data);
    return true;
}

} // namespace ce::detail

// ─── 씬 직렬화 ──────────────────────────────────────────────────────────────

namespace ce::Serialization {

using namespace ce::detail;

namespace {

constexpr const char* kFormat = "CustomEngine.Scene";
constexpr int kVersion = 1;

std::string IdToString(uint64_t id)
{
    char buf[32];
    SDL_snprintf(buf, sizeof(buf), "%016" PRIx64, id);
    return buf;
}

uint64_t IdFromJson(const json& j)
{
    if (j.is_string()) return SDL_strtoull(j.get<std::string>().c_str(), nullptr, 16);
    if (j.is_number_unsigned()) return j.get<uint64_t>();
    return 0;
}

json ObjectToJson(const GameObject& o)
{
    json j;
    j["id"] = IdToString(o.Id());
    WriteProperties(o, j);
    json comps = json::array();
    for (const auto& c : o.Components()) {
        json cj;
        cj["type"] = c->GetType().name;
        WriteProperties(*c, cj);
        comps.push_back(std::move(cj));
    }
    j["components"] = std::move(comps);
    json children = json::array();
    for (const auto& ch : o.Children()) children.push_back(ObjectToJson(*ch));
    j["children"] = std::move(children);
    return j;
}

// 깊은 중첩(손상·악의적 파일)으로 재귀가 스택을 넘지 않도록 하는 상한
constexpr int kMaxObjectDepth = 512;

// 객체가 아닌 항목(손상된 파일·붙여넣기)은 건너뛰고 nullptr.
// 플레이 중이어도 BeginPlay 는 미룬다 — 속성·컴포넌트·자식을 다 채운 뒤 호출자가 시작한다
GameObject* ObjectFromJsonImpl(World& world, const json& j, GameObject* parent, bool newIds, int depth)
{
    if (depth > kMaxObjectDepth) {
        CE_LOGW(Scene, "오브젝트 중첩이 %d 단계를 넘음 — 하위 항목 건너뜀", kMaxObjectDepth);
        return nullptr;
    }
    if (!j.is_object()) {
        CE_LOGW(Scene, "오브젝트 항목이 JSON 객체가 아님 — 건너뜀");
        return nullptr;
    }
    const uint64_t id = newIds ? 0 : IdFromJson(JsonMember(j, "id"));
    GameObject* o = world.CreateWithId(id, JsonValue(j, "name", "GameObject"), parent, /*beginPlay=*/false);
    ReadProperties(*o, j);
    if (auto it = j.find("components"); it != j.end() && it->is_array()) {
        for (const json& cj : *it) {
            if (!cj.is_object()) continue;
            const std::string typeName = JsonValue(cj, "type", "");
            const TypeInfo* type = TypeRegistry::Find(typeName);
            if (!type || !type->factory) {
                CE_LOGW(Scene, "알 수 없는 컴포넌트 타입 '%s' (오브젝트 '%s') — 건너뜀", typeName.c_str(), o->name.c_str());
                continue;
            }
            if (Component* c = o->AddComponent(*type)) ReadProperties(*c, cj);
        }
    }
    if (auto it = j.find("children"); it != j.end() && it->is_array())
        for (const json& cj : *it) ObjectFromJsonImpl(world, cj, o, newIds, depth + 1);
    return o;
}

GameObject* ObjectFromJson(World& world, const json& j, GameObject* parent, bool newIds)
{
    GameObject* o = ObjectFromJsonImpl(world, j, parent, newIds, 0);
    if (o) world.BeginPlaySpawned(*o);
    return o;
}

} // namespace

std::string WorldToString(const World& world, bool pretty)
{
    json j;
    j["format"] = kFormat;
    j["version"] = kVersion;
    j["name"] = world.name;
    json settings = json::object();
    WriteProperties(world.settings, settings);
    j["settings"] = std::move(settings);
    json objs = json::array();
    for (const auto& r : world.Roots()) objs.push_back(ObjectToJson(*r));
    j["objects"] = std::move(objs);
    return j.dump(pretty ? 2 : -1, ' ', false, json::error_handler_t::replace);
}

bool WorldFromString(World& world, const std::string& text, std::string* error)
{
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        if (error) *error = "JSON 파싱 실패";
        return false;
    }
    if (JsonValue(j, "format", "") != kFormat) {
        if (error) *error = "CustomEngine 씬 파일이 아닙니다";
        return false;
    }
    world.Clear();
    try {
        world.name = JsonValue(j, "name", "Untitled");
        if (auto it = j.find("settings"); it != j.end() && it->is_object()) {
            world.settings = WorldSettings{};
            ReadProperties(world.settings, *it);
        }
        for (const json& oj : JsonArray(j, "objects")) ObjectFromJson(world, oj, nullptr, false);
    } catch (const nlohmann::json::exception& e) {
        // 남은 형식 오류로 에디터가 죽지 않게 — 읽은 데까지만 남기고 실패로 알린다
        CE_LOGE(Scene, "씬 JSON 형식 오류: %s", e.what());
        if (error) *error = std::string("씬 JSON 형식 오류: ") + e.what();
        return false;
    }
    return true;
}

bool SaveWorld(const World& world, const std::string& path)
{
    const bool ok = WriteTextFile(path, WorldToString(world, true));
    Crash::Breadcrumb("Scene", "save " + path);
    if (ok) CE_LOGI(Scene, "씬 저장: %s (오브젝트 %zu개)", path.c_str(), world.ObjectCount());
    else CE_LOGE(Scene, "씬 저장 실패: %s", path.c_str());
    return ok;
}

bool LoadWorld(World& world, const std::string& path, std::string* error)
{
    Crash::Breadcrumb("Scene", "load " + path);
    std::string text;
    if (!ReadTextFile(path, text)) {
        if (error) *error = SDL_GetError();
        CE_LOGE(Scene, "씬 읽기 실패 %s: %s", path.c_str(), SDL_GetError());
        return false;
    }
    std::string err;
    if (!WorldFromString(world, text, &err)) {
        if (error) *error = err;
        CE_LOGE(Scene, "씬 해석 실패 %s: %s", path.c_str(), err.c_str());
        return false;
    }
    CE_LOGI(Scene, "씬 열기: %s (오브젝트 %zu개)", path.c_str(), world.ObjectCount());
    Crash::SetContext("scene", world.name.empty() ? path : world.name);
    Crash::SetContext("scenePath", path);
    return true;
}

std::string ObjectsToString(const std::vector<const GameObject*>& objects)
{
    json j;
    j["format"] = "CustomEngine.Objects";
    json arr = json::array();
    for (const GameObject* o : objects) arr.push_back(ObjectToJson(*o));
    j["objects"] = std::move(arr);
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::vector<GameObject*> ObjectsFromString(World& world, const std::string& text, GameObject* parent, bool newIds)
{
    std::vector<GameObject*> out;
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || JsonValue(j, "format", "") != "CustomEngine.Objects") return out;
    try {
        for (const json& oj : JsonArray(j, "objects"))
            if (GameObject* o = ObjectFromJson(world, oj, parent, newIds)) out.push_back(o);
    } catch (const nlohmann::json::exception& e) {
        CE_LOGE(Scene, "오브젝트 JSON 형식 오류: %s", e.what()); // 이미 만든 것은 돌려줘 호출자가 선택·되돌리기에 쓴다
    }
    return out;
}

} // namespace ce::Serialization
