#include "ce/Events.h"

#include <algorithm>
#include <cstdlib>

#include <SDL3/SDL.h>

#include "ce/Input.h"
#include "ce/Log.h"
#include "ce/MediaComponents.h"
#include "ce/Physics2D.h"
#include "ce/Sprite2D.h"
#include "ce/UI.h"
#include "ce/World.h"

namespace ce {

// ─── 리플렉션 ────────────────────────────────────────────────────────────────

CE_IMPLEMENT_CLASS(EventSender, "이벤트 보내기")
{
    type.Property(&EventSender::eventName, "eventName", "이벤트 이름");
    type.EnumProperty(&EventSender::when, "when", "언제", { { 0, "Start", "시작할 때" }, { 1, "Timer", "일정 간격" }, { 2, "KeyPressed", "키를 누를 때" } });
    type.Property(&EventSender::interval, "interval", "간격(초)").Range(0.01f, 3600.0f).Speed(0.05f);
    type.Property(&EventSender::key, "key", "키 이름").Tooltip("E, Space, Return, F 등 (SDL 키 이름)");
    type.Property(&EventSender::once, "once", "한 번만");
}

namespace {
void FitTriggerBox(Object* added)
{
    auto* box = static_cast<BoxCollider2D*>(added);
    box->isTrigger = true;
    if (auto* sr = box->Owner()->GetComponent<SpriteRenderer>()) {
        float x0, y0, x1, y1;
        sr->LocalRect(x0, y0, x1, y1);
        box->size = { x1 - x0, y1 - y0 };
        box->offset = { (x0 + x1) * 0.5f, (y0 + y1) * 0.5f };
    }
}
} // namespace

CE_IMPLEMENT_CLASS(TriggerEvent2D, "트리거 이벤트 (2D)")
{
    type.Require(Collider2D::StaticType(), &BoxCollider2D::StaticType(), &FitTriggerBox);
    type.Property(&TriggerEvent2D::eventName, "eventName", "이벤트 이름");
    type.EnumProperty(&TriggerEvent2D::when, "when", "언제",
                      { { 0, "Enter", "트리거에 들어올 때" }, { 1, "Exit", "트리거에서 나갈 때" }, { 2, "CollisionEnter", "부딪힐 때" } });
    type.Property(&TriggerEvent2D::otherName, "otherName", "상대 이름").Tooltip("비우면 누구든");
    type.Property(&TriggerEvent2D::otherComponent, "otherComponent", "상대 컴포넌트").Tooltip("상대가 이 타입 컴포넌트를 가질 때만 (예: PlatformerController2D)");
    type.Property(&TriggerEvent2D::once, "once", "한 번만");
    type.Property(&TriggerEvent2D::cooldown, "cooldown", "다시 보내기 대기(초)").Range(0.0f, 60.0f).Speed(0.01f);
}

CE_IMPLEMENT_CLASS(EventResponse, "이벤트 받기")
{
    type.Property(&EventResponse::eventName, "eventName", "이벤트 이름");
    type.EnumProperty(&EventResponse::action, "action", "동작",
                      { { 0, "SetActive", "켜기/끄기" }, { 1, "ToggleActive", "켜짐 뒤집기" }, { 2, "Destroy", "삭제" },
                        { 3, "Impulse2D", "2D 충격 (vector)" }, { 4, "SetVelocity2D", "2D 속도 (vector)" }, { 5, "MoveBy", "위치 이동 (vector)" },
                        { 6, "TeleportTo", "다른 오브젝트 위치로 (text)" }, { 7, "SetText", "글자 바꾸기 (text)" },
                        { 8, "AddToCounter", "점수 더하기 (number, text=앞 글자)" }, { 9, "PlaySound", "소리 재생" },
                        { 10, "SetMotorSpeed", "조인트 모터 속도 (number 도/초)" }, { 11, "EmitEvent", "다른 이벤트 보내기 (text)" },
                        { 12, "Log", "로그 (text)" } });
    type.Property(&EventResponse::target, "target", "대상 이름").Tooltip("비우면 자신 · {other} = 이벤트 상대 · {sender} = 보낸 쪽");
    type.Property(&EventResponse::delay, "delay", "지연(초)").Range(0.0f, 3600.0f).Speed(0.01f);
    type.Property(&EventResponse::flag, "flag", "켜기 (켜기/끄기)");
    type.Property(&EventResponse::vector, "vector", "벡터").Speed(0.05f);
    type.Property(&EventResponse::number, "number", "숫자").Speed(0.1f);
    type.Property(&EventResponse::text, "text", "글자");
}

// ─── EventBus ───────────────────────────────────────────────────────────────

int EventBus::Subscribe(const std::string& name, Handler handler)
{
    const int id = m_nextId++;
    m_subs.push_back({ id, name, std::move(handler) });
    return id;
}

void EventBus::Unsubscribe(int id)
{
    std::erase_if(m_subs, [&](const Sub& s) { return s.id == id; });
}

void EventBus::Emit(const GameEvent& e)
{
    if (e.name.empty()) return;
    if (m_depth >= 16) {
        CE_LOG_WARN("[이벤트] '%s' 연쇄가 너무 깊어 멈춤 (이벤트끼리 서로 부르는지 확인)", e.name.c_str());
        return;
    }
    m_recent.push_back({ m_time, e.name, e.sender ? e.sender->name : "", e.other ? e.other->name : "" });
    if (m_recent.size() > 50) m_recent.erase(m_recent.begin());
    // 전달 중 구독·해제가 일어나도 안전하게: 지금 구독자 ID 만 모아 두고 아직 있을 때만 부른다
    std::vector<int> ids;
    for (const Sub& s : m_subs)
        if (s.name.empty() || s.name == e.name) ids.push_back(s.id);
    ++m_depth;
    for (int id : ids) {
        auto it = std::find_if(m_subs.begin(), m_subs.end(), [&](const Sub& s) { return s.id == id; });
        if (it == m_subs.end()) continue;
        Handler fn = it->fn; // 핸들러가 자기 자신을 해제해도 안전하게 복사
        fn(e);
    }
    --m_depth;
}

void EventBus::Schedule(float delay, std::function<void()> fn)
{
    m_timers.push_back({ std::max(delay, 0.0f), std::move(fn) });
}

void EventBus::Update(float dt)
{
    if (m_timers.empty()) return;
    std::vector<std::function<void()>> due;
    for (auto it = m_timers.begin(); it != m_timers.end();) {
        it->left -= dt;
        if (it->left <= 0.0f) {
            due.push_back(std::move(it->fn));
            it = m_timers.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& fn : due) fn(); // 실행 중 새로 예약된 것은 다음 프레임
}

void EventBus::Reset()
{
    m_subs.clear();
    m_timers.clear();
    m_recent.clear();
    m_depth = 0;
}

// ─── EventSender ────────────────────────────────────────────────────────────

void EventSender::BeginPlay()
{
    m_time = 0.0f;
    m_sent = false;
    m_scancode = when == EventSendWhen::KeyPressed ? static_cast<int>(SDL_GetScancodeFromName(key.c_str())) : 0;
    if (when == EventSendWhen::Start) Send();
}

void EventSender::Send()
{
    if (once && m_sent) return;
    m_sent = true;
    if (World* w = GetWorld()) w->Events().Emit(eventName, Owner());
}

void EventSender::Tick(float dt)
{
    if (when == EventSendWhen::Timer) {
        m_time += dt;
        if (interval > 0.0f && m_time >= interval) {
            m_time -= interval;
            Send();
        }
    } else if (when == EventSendWhen::KeyPressed && m_scancode > 0 && Input::KeyPressed(static_cast<SDL_Scancode>(m_scancode))) {
        Send();
    }
}

// ─── TriggerEvent2D ─────────────────────────────────────────────────────────

void TriggerEvent2D::BeginPlay()
{
    m_fired = false;
    m_last = -1e9;
}

void TriggerEvent2D::Fire(GameObject* other)
{
    World* w = GetWorld();
    if (!w || !other || (once && m_fired)) return;
    if (!otherName.empty() && other->name != otherName) return;
    if (!otherComponent.empty()) {
        const TypeInfo* t = TypeRegistry::Find(otherComponent);
        bool has = false;
        if (t)
            for (const auto& c : other->Components())
                if (c->GetType().IsA(*t)) has = true;
        if (!has) return;
    }
    if (w->TimeSeconds() - m_last < cooldown) return;
    m_last = w->TimeSeconds();
    m_fired = true;
    w->Events().Emit(eventName, Owner(), other);
}

void TriggerEvent2D::OnTriggerEnter2D(Collider2D* other)
{
    if (when == TriggerEventWhen::Enter && other) Fire(other->Owner());
}

void TriggerEvent2D::OnTriggerExit2D(Collider2D* other)
{
    if (when == TriggerEventWhen::Exit && other) Fire(other->Owner());
}

void TriggerEvent2D::OnCollisionEnter2D(const Collision2D& c)
{
    if (when == TriggerEventWhen::CollisionEnter) Fire(c.other);
}

// ─── EventResponse ──────────────────────────────────────────────────────────

void EventResponse::BeginPlay()
{
    World* w = GetWorld();
    if (!w || eventName.empty()) return;
    m_sub = w->Events().Subscribe(eventName, [this](const GameEvent& e) {
        if (!enabled) return;
        if (delay <= 0.0f) {
            Execute(e);
            return;
        }
        // 지연 실행: 그 사이 지워질 수 있으니 ID 로 다시 찾는다
        World* world = GetWorld();
        const uint64_t ownerId = Owner()->Id(), senderId = e.sender ? e.sender->Id() : 0, otherId = e.other ? e.other->Id() : 0;
        const EventResponse* self = this;
        const std::string name = e.name;
        const float value = e.value;
        world->Events().Schedule(delay, [world, ownerId, self, senderId, otherId, name, value]() {
            GameObject* o = world->Find(ownerId);
            if (!o) return;
            for (const auto& c : o->Components())
                if (c.get() == self && c->IsA<EventResponse>()) { // 지운 자리에 다른 종류가 같은 주소로 생겼을 수 있다
                    static_cast<EventResponse*>(c.get())->Execute(GameEvent{ name, world->Find(senderId), world->Find(otherId), value });
                    return;
                }
        });
    });
}

void EventResponse::EndPlay()
{
    if (World* w = GetWorld(); w && m_sub) w->Events().Unsubscribe(m_sub);
    m_sub = 0;
}

GameObject* EventResponse::ResolveTarget(const GameEvent& e) const
{
    if (target.empty()) return Owner();
    if (target == "{other}") return e.other;
    if (target == "{sender}") return e.sender;
    World* w = GetWorld();
    return w ? w->FindByName(target) : nullptr;
}

void EventResponse::Execute(const GameEvent& e)
{
    World* w = GetWorld();
    if (!w) return;
    GameObject* t = ResolveTarget(e);
    if (!t && action != EventAction::EmitEvent && action != EventAction::Log) {
        CE_LOG_WARN("[이벤트] '%s' 대상 '%s' 를 찾지 못함 (%s)", e.name.c_str(), target.c_str(), Owner()->name.c_str());
        return;
    }
    switch (action) {
    case EventAction::SetActive: t->active = flag; break;
    case EventAction::ToggleActive: t->active = !t->active; break;
    case EventAction::Destroy: w->Destroy(t); break;
    case EventAction::Impulse2D:
        if (auto* rb = t->GetComponent<Rigidbody2D>()) rb->AddImpulse(vector);
        break;
    case EventAction::SetVelocity2D:
        if (auto* rb = t->GetComponent<Rigidbody2D>()) rb->SetVelocity(vector);
        break;
    case EventAction::MoveBy: {
        Mat4 m = t->WorldMatrix();
        m.m[12] += vector.x;
        m.m[13] += vector.y;
        t->SetWorldMatrix(m);
        break;
    }
    case EventAction::TeleportTo:
        if (GameObject* dst = w->FindByName(text)) {
            Mat4 m = t->WorldMatrix();
            const Vec3 p = dst->WorldPosition();
            m.m[12] = p.x;
            m.m[13] = p.y;
            t->SetWorldMatrix(m);
        }
        break;
    case EventAction::SetText:
        if (auto* ui = t->GetComponent<UIText>()) ui->text = text;
        break;
    case EventAction::AddToCounter:
        if (auto* ui = t->GetComponent<UIText>()) {
            double cur = 0.0;
            if (ui->text.rfind(text, 0) == 0) cur = std::strtod(ui->text.c_str() + text.size(), nullptr);
            const double next = cur + number;
            char buf[64];
            SDL_snprintf(buf, sizeof(buf), next == static_cast<double>(static_cast<long long>(next)) ? "%.0f" : "%.2f", next);
            ui->text = text + buf;
        }
        break;
    case EventAction::PlaySound:
        if (auto* a = t->GetComponent<AudioSource>()) a->Play();
        break;
    case EventAction::SetMotorSpeed:
        for (const auto& c : t->Components())
            if (c->IsA<Joint2D>()) static_cast<Joint2D*>(c.get())->SetMotorSpeed(number);
        break;
    case EventAction::EmitEvent: w->Events().Emit(text, Owner(), e.other, e.value); break;
    case EventAction::Log: CE_LOG_INFO("[이벤트] %s: %s", e.name.c_str(), text.c_str()); break;
    }
}

} // namespace ce
