#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "ce/Math.h"

namespace ce {

class EffectAsset;
class World;

struct Particle
{
    Vec3  pos;
    Vec3  vel;
    float age = 0.0f;
    float life = 1.0f;
    float rot = 0.0f;
};

// 이펙트 애셋 하나를 재생하는 실행 인스턴스 (CPU 시뮬레이션). 렌더러가 particles 를 빌보드로 그린다
class EffectInstance
{
public:
    uint32_t                     id = 0;
    std::shared_ptr<EffectAsset> asset;
    Mat4                         emitter;            // 방출 위치·방향 (월드)
    uint64_t                     followObject = 0;   // 0 이 아니면 매 프레임 이 오브젝트 월드 행렬 * offset 을 따른다
    Vec3                         offset{ 0, 0, 0 };
    bool                         autoDestroy = true; // 방출이 끝나고 입자가 다 사라지면 제거
    std::vector<Particle>        particles;

    void  Play();
    void  Stop(bool clearParticles); // 방출 중단 (clear 면 남은 입자도 즉시 제거)
    void  Update(float dt);
    bool  IsEmitting() const { return m_emitting; }
    bool  IsFinished() const { return !m_emitting && particles.empty(); }
    float Time() const { return m_time; }

private:
    void     Emit(int count);
    float    Rand01();
    bool     m_emitting = false;
    float    m_time = 0.0f;
    float    m_emitAccum = 0.0f;
    uint32_t m_rng = 0x12345678u;
};

// 월드가 가진 이펙트 목록. 컴포넌트(ParticleSystem)·앙상블 태스크가 여기서 스폰한다
class EffectSystem
{
public:
    EffectInstance* Spawn(const std::shared_ptr<EffectAsset>& asset, const Mat4& emitter, uint64_t followObject = 0,
                          const Vec3& offset = {}, bool autoDestroy = true);
    EffectInstance* Find(uint32_t id);
    void            Destroy(uint32_t id);
    void            Update(World& world, float dt);
    void            Clear() { m_instances.clear(); }
    const std::vector<std::unique_ptr<EffectInstance>>& Instances() const { return m_instances; }
    size_t          ParticleCount() const;

private:
    std::vector<std::unique_ptr<EffectInstance>> m_instances;
    uint32_t m_nextId = 1;
};

} // namespace ce
