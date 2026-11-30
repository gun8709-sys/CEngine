#include "ce/Serialization.h"
#include "ce/GameObject.h"
#include "ce/Log.h"
#include "ce/World.h"

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <cinttypes>
#include <cstdio>

namespace ce::Serialization {

using nlohmann::json;

namespace {

constexpr const char* kFormat = "CustomEngine.Scene";
constexpr int kVersion = 1;

json Vec3ToJson(const Vec3& v) { return json::array({ v.x, v.y, v.z }); }
json ColorToJson(const Color& c) { return json::array({ c.r, c.g, c.b, c.a }); }

void JsonToFloats(const json& j, float* out, int n)
{
    if (!j.is_array()) return;
    for (int i = 0; i < n && i < static_cast<int>(j.size()); ++i)
        if (j[i].is_number()) out[i] = j[i].get<float>();
}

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

// 리플렉션 속성 전부 → JSON 객체
void WriteProperties(const Object& obj, json& out)
{
    obj.GetType().ForEachProperty([&](const PropertyInfo& p) {
        switch (p.type) {
        case PropertyType::Bool:   out[p.name] = p.Get<bool>(&obj); break;
        case PropertyType::Int:    out[p.name] = p.Get<int>(&obj); break;
        case PropertyType::Float:  out[p.name] = p.Get<float>(&obj); break;
        case PropertyType::Vec3:   out[p.name] = Vec3ToJson(p.Get<Vec3>(&obj)); break;
        case PropertyType::Color:  out[p.name] = ColorToJson(p.Get<Color>(&obj)); break;
        case PropertyType::String: out[p.name] = p.Get<std::string>(&obj); break;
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

// JSON 객체 → 리플렉션 속성 (없는 키는 기본값 유지 — 새 속성이 생겨도 옛 씬이 열린다)
void ReadProperties(Object& obj, const json& in)
{
    obj.GetType().ForEachProperty([&](const PropertyInfo& p) {
        auto it = in.find(p.name);
        if (it == in.end()) return;
        const json& v = *it;
        switch (p.type) {
        case PropertyType::Bool:   if (v.is_boolean()) p.Get<bool>(&obj) = v.get<bool>(); break;
        case PropertyType::Int:    if (v.is_number()) p.Get<int>(&obj) = v.get<int>(); break;
        case PropertyType::Float:  if (v.is_number()) p.Get<float>(&obj) = v.get<float>(); break;
        case PropertyType::Vec3:   JsonToFloats(v, p.Get<Vec3>(&obj).Data(), 3); break;
        case PropertyType::Color:  JsonToFloats(v, p.Get<Color>(&obj).Data(), 4); break;
        case PropertyType::String: if (v.is_string()) p.Get<std::string>(&obj) = v.get<std::string>(); break;
        case PropertyType::Enum:
            if (v.is_number()) p.Get<int>(&obj) = v.get<int>();
            else if (v.is_string())
                for (const EnumEntry& e : p.enumEntries)
                    if (v.get<std::string>() == e.name) p.Get<int>(&obj) = e.value;
            break;
        }
    });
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

GameObject* ObjectFromJson(World& world, const json& j, GameObject* parent, bool newIds)
{
    const uint64_t id = newIds ? 0 : IdFromJson(j.value("id", json()));
    GameObject* o = world.CreateWithId(id, j.value("name", std::string("GameObject")), parent);
    ReadProperties(*o, j);
    if (auto it = j.find("components"); it != j.end() && it->is_array()) {
        for (const json& cj : *it) {
            const std::string typeName = cj.value("type", std::string());
            const TypeInfo* type = TypeRegistry::Find(typeName);
            if (!type || !type->factory) {
                CE_LOG_WARN("알 수 없는 컴포넌트 타입 '%s' (오브젝트 '%s') — 건너뜀", typeName.c_str(), o->name.c_str());
                continue;
            }
            if (Component* c = o->AddComponent(*type)) ReadProperties(*c, cj);
        }
    }
    if (auto it = j.find("children"); it != j.end() && it->is_array())
        for (const json& cj : *it) ObjectFromJson(world, cj, o, newIds);
    return o;
}

bool WriteTextFile(const std::string& path, const std::string& text)
{
    SDL_IOStream* io = SDL_IOFromFile(path.c_str(), "wb");
    if (!io) {
        CE_LOG_ERROR("파일 쓰기 실패 %s: %s", path.c_str(), SDL_GetError());
        return false;
    }
    const bool ok = SDL_WriteIO(io, text.data(), text.size()) == text.size();
    SDL_CloseIO(io);
    return ok;
}

} // namespace

std::string WorldToString(const World& world, bool pretty)
{
    json j;
    j["format"] = kFormat;
    j["version"] = kVersion;
    j["name"] = world.name;
    j["settings"] = { { "backgroundColor", ColorToJson(world.backgroundColor) },
                      { "ambientColor", ColorToJson(world.ambientColor) },
                      { "killZ", world.killZ } };
    json objs = json::array();
    for (const auto& r : world.Roots()) objs.push_back(ObjectToJson(*r));
    j["objects"] = std::move(objs);
    return j.dump(pretty ? 2 : -1);
}

bool WorldFromString(World& world, const std::string& text, std::string* error)
{
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        if (error) *error = "JSON 파싱 실패";
        return false;
    }
    if (j.value("format", std::string()) != kFormat) {
        if (error) *error = "CustomEngine 씬 파일이 아닙니다";
        return false;
    }
    world.Clear();
    world.name = j.value("name", std::string("Untitled"));
    if (auto it = j.find("settings"); it != j.end() && it->is_object()) {
        if (it->contains("backgroundColor")) JsonToFloats((*it)["backgroundColor"], world.backgroundColor.Data(), 4);
        if (it->contains("ambientColor")) JsonToFloats((*it)["ambientColor"], world.ambientColor.Data(), 4);
        world.killZ = it->value("killZ", world.killZ);
    }
    if (auto it = j.find("objects"); it != j.end() && it->is_array())
        for (const json& oj : *it) ObjectFromJson(world, oj, nullptr, false);
    return true;
}

bool SaveWorld(const World& world, const std::string& path)
{
    const bool ok = WriteTextFile(path, WorldToString(world, true));
    if (ok) CE_LOG_INFO("씬 저장: %s", path.c_str());
    return ok;
}

bool LoadWorld(World& world, const std::string& path, std::string* error)
{
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) {
        if (error) *error = SDL_GetError();
        CE_LOG_ERROR("씬 읽기 실패 %s: %s", path.c_str(), SDL_GetError());
        return false;
    }
    const std::string text(static_cast<const char*>(data), size);
    SDL_free(data);
    std::string err;
    if (!WorldFromString(world, text, &err)) {
        if (error) *error = err;
        CE_LOG_ERROR("씬 해석 실패 %s: %s", path.c_str(), err.c_str());
        return false;
    }
    CE_LOG_INFO("씬 열기: %s (오브젝트 %zu개)", path.c_str(), world.ObjectCount());
    return true;
}

std::string ObjectsToString(const std::vector<const GameObject*>& objects)
{
    json j;
    j["format"] = "CustomEngine.Objects";
    json arr = json::array();
    for (const GameObject* o : objects) arr.push_back(ObjectToJson(*o));
    j["objects"] = std::move(arr);
    return j.dump();
}

std::vector<GameObject*> ObjectsFromString(World& world, const std::string& text, GameObject* parent, bool newIds)
{
    std::vector<GameObject*> out;
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || j.value("format", std::string()) != "CustomEngine.Objects") return out;
    for (const json& oj : j["objects"]) out.push_back(ObjectFromJson(world, oj, parent, newIds));
    return out;
}

} // namespace ce::Serialization
