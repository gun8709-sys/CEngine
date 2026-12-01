#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "ce/GameObject.h"

// 이벤트 드리븐 (코드 없이 Details 에서 연결): 월드마다 이벤트 버스 하나.
//   보내기: EventSender(시작·타이머·키), TriggerEvent2D(트리거·충돌), Collectible2D(수집), UIButton(클릭), 코드 Emit
//   받기:   EventResponse(이름이 같은 이벤트가 오면 동작 실행 — 켜기/끄기·삭제·힘·이동·글자·점수·소리·모터·다른 이벤트)
//   코드:   world->Events().Subscribe("door_open", [](const GameEvent& e) { ... });

namespace ce {

class World;

struct GameEvent
{
    std::string name;
    GameObject* sender = nullptr; // 보낸 오브젝트 (없을 수 있음)
    GameObject* other = nullptr;  // 함께 관련된 오브젝트 (트리거에 들어온 쪽, 수집한 쪽 등)
    float       value = 0.0f;
};

class EventBus
{
public:
    using Handler = std::function<void(const GameEvent&)>;
    int  Subscribe(const std::string& name, Handler handler); // name "" = 모든 이벤트. 반환값으로 해제
    void Unsubscribe(int id);
    // 곧바로 구독자에게 전달 (구독자 안에서 다시 Emit 해도 된다 — 깊이 16 까지)
    void Emit(const GameEvent& e);
    void Emit(const std::string& name, GameObject* sender = nullptr, GameObject* other = nullptr, float value = 0.0f)
    {
        Emit(GameEvent{ name, sender, other, value });
    }
    // delay 초 뒤 실행 (World::Tick 이 진행). 오브젝트는 ID 로 다시 찾아 쓴다
    void Schedule(float delay, std::function<void()> fn);
    void Update(float dt);
    void Reset(); // 플레이 시작·정지

    struct Record { double time; std::string name; std::string sender; std::string other; };
    const std::vector<Record>& Recent() const { return m_recent; } // 최근 50개 (MCP·테스트)
    void SetTime(double t) { m_time = t; }

private:
    struct Sub { int id; std::string name; Handler fn; };
    struct Timer { float left; std::function<void()> fn; };
    std::vector<Sub>    m_subs;
    std::vector<Timer>  m_timers;
    std::vector<Record> m_recent;
    int    m_nextId = 1;
    int    m_depth = 0;
    double m_time = 0.0;
};

// 시작·일정 간격·키 입력 때 이벤트를 보낸다
enum class EventSendWhen : int { Start = 0, Timer = 1, KeyPressed = 2 };
class EventSender : public Component
{
    CE_CLASS(EventSender, Component)
public:
    std::string   eventName = "event";
    EventSendWhen when = EventSendWhen::Start;
    float         interval = 1.0f;   // 타이머 (초)
    std::string   key = "E";         // 키 입력 (SDL 키 이름: E, Space, Return ...)
    bool          once = false;      // 한 번만

    void BeginPlay() override;
    void Tick(float dt) override;

private:
    void Send();
    float m_time = 0.0f;
    bool  m_sent = false;
    int   m_scancode = 0;
};

// 트리거·충돌이 일어나면 이벤트를 보낸다 (충돌체가 없으면 트리거 상자가 자동으로 붙는다)
enum class TriggerEventWhen : int { Enter = 0, Exit = 1, CollisionEnter = 2 };
class TriggerEvent2D : public Component
{
    CE_CLASS(TriggerEvent2D, Component)
public:
    std::string      eventName = "trigger";
    TriggerEventWhen when = TriggerEventWhen::Enter;
    std::string      otherName;      // 상대 이름 (비우면 누구든)
    std::string      otherComponent; // 상대가 가진 컴포넌트 타입 (예: PlatformerController2D). 비우면 상관없음
    bool             once = false;
    float            cooldown = 0.2f; // 같은 이벤트 연속 방지 (초)

    void BeginPlay() override;
    void OnTriggerEnter2D(Collider2D* other) override;
    void OnTriggerExit2D(Collider2D* other) override;
    void OnCollisionEnter2D(const Collision2D& c) override;

private:
    void Fire(GameObject* other);
    bool   m_fired = false;
    double m_last = -1e9;
};

// 이벤트를 받으면 동작을 실행한다. 같은 오브젝트에 여러 개 붙여 여러 동작을 연결한다
enum class EventAction : int
{
    SetActive = 0,      // 대상 켜기/끄기 (flag)
    ToggleActive = 1,
    Destroy = 2,
    Impulse2D = 3,      // 대상 2D 강체에 충격 (vector, N·s)
    SetVelocity2D = 4,  // 대상 2D 강체 속도 (vector)
    MoveBy = 5,         // 대상 위치 + vector
    TeleportTo = 6,     // 대상을 text 이름 오브젝트 위치로
    SetText = 7,        // 대상 UIText 글자 = text
    AddToCounter = 8,   // 대상 UIText 끝 숫자 + number (text = 앞 글자)
    PlaySound = 9,      // 대상 AudioSource 재생
    SetMotorSpeed = 10, // 대상 경첩·바퀴 조인트 모터 속도 = number (도/초)
    EmitEvent = 11,     // 다른 이벤트 보내기 (text = 이름)
    Log = 12,           // 출력 로그에 text
};
class EventResponse : public Component
{
    CE_CLASS(EventResponse, Component)
public:
    std::string eventName = "event";
    EventAction action = EventAction::SetActive;
    std::string target;              // 대상 오브젝트 이름 (비우면 자신, "{other}" = 이벤트의 상대, "{sender}" = 보낸 쪽)
    float       delay = 0.0f;        // 초
    bool        flag = false;        // SetActive
    Vec2        vector{ 0, 0 };      // Impulse·속도·MoveBy
    float       number = 1.0f;       // 점수·모터 속도
    std::string text;                // 글자·이름

    void BeginPlay() override;
    void EndPlay() override;
    void Execute(const GameEvent& e); // 지연 없이 바로 실행

private:
    GameObject* ResolveTarget(const GameEvent& e) const;
    int m_sub = 0;
};

} // namespace ce
