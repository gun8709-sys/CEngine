#include "ce/dev/SceneTools.h"

#include "JsonUtil.h" // 엔진 내부: 리플렉션 ↔ JSON
#include "ce/GameObject.h"
#include "ce/World.h"

#include <SDL3/SDL.h>
#include <cinttypes>

namespace ce::dev {

using nlohmann::json;

std::string IdStr(uint64_t id)
{
    char b[32];
    SDL_snprintf(b, sizeof(b), "%016" PRIx64, id);
    return b;
}

GameObject* FindObjectByIdOrName(const World& w, const std::string& s)
{
    // 문자열 전체가 16진수일 때만 ID 로 본다 ("Bed"·"Face" 같은 이름이 ID 로 잡히지 않게). ID 로 못 찾으면 이름으로
    char* end = nullptr;
    const unsigned long long id = SDL_strtoull(s.c_str(), &end, 16);
    if (!s.empty() && end && *end == '\0')
        if (GameObject* o = w.Find(id)) return o;
    return w.FindByName(s);
}

json ObjectSummary(const GameObject& o)
{
    json comps = json::array();
    for (const auto& c : o.Components()) comps.push_back(c->GetType().name);
    return { { "id", IdStr(o.Id()) }, { "name", o.name }, { "active", o.active }, { "parent", o.Parent() ? IdStr(o.Parent()->Id()) : "" },
             { "components", comps }, { "childCount", o.Children().size() } };
}

json ObjectFull(const GameObject& o)
{
    json j;
    j["id"] = IdStr(o.Id());
    detail::WriteProperties(o, j);
    json comps = json::array();
    for (size_t i = 0; i < o.Components().size(); ++i) {
        const Component& c = *o.Components()[i];
        json cj;
        cj["index"] = i;
        cj["type"] = c.GetType().name;
        detail::WriteProperties(c, cj);
        comps.push_back(cj);
    }
    j["components"] = comps;
    json ch = json::array();
    for (const auto& c : o.Children()) ch.push_back(IdStr(c->Id()));
    j["children"] = ch;
    j["parent"] = o.Parent() ? IdStr(o.Parent()->Id()) : "";
    return j;
}

} // namespace ce::dev
