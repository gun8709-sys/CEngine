#include "ce/Effects.h"
#include "ce/Asset.h"
#include "ce/World.h"

#include <algorithm>
#include <cmath>

namespace ce {

float EffectInstance::Rand01()
{
    // xorshift32
    m_rng ^= m_rng << 13;
    m_rng ^= m_rng >> 17;
    m_rng ^= m_rng << 5;
    return static_cast<float>(m_rng & 0xFFFFFF) / static_cast<float>(0x1000000);
}

void EffectInstance::Play()
{
    m_emitting = true;
    m_time = 0.0f;
    m_emitAccum = 0.0f;
    m_rng = 0x9E3779B9u ^ (id * 2654435761u);
    if (asset && asset->burstCount > 0) Emit(asset->burstCount);
}

void EffectInstance::Stop(bool clearParticles)
{
    m_emitting = false;
    if (clearParticles) particles.clear();
}

void EffectInstance::Emit(int count)
{
    const EffectAsset& a = *asset;
    const Vec3 origin = emitter.GetTranslation();
    Vec3 dir = Normalize(emitter.TransformDir(Length(a.direction) > 1e-4f ? a.direction : Vec3{ 0, 1, 0 }));
    if (Length(dir) < 0.5f) dir = { 0, 1, 0 };
    // dir 에 수직인 두 축
    const Vec3 u = Normalize(Cross(dir, std::fabs(dir.y) < 0.9f ? Vec3{ 0, 1, 0 } : Vec3{ 1, 0, 0 }));
    const Vec3 v = Cross(dir, u);
    for (int i = 0; i < count && static_cast<int>(particles.size()) < a.maxParticles; ++i) {
        Particle p;
        Vec3 local{ 0, 0, 0 };
        Vec3 d = dir;
        switch (a.shape) {
        case EmitterShape::Point: break;
        case EmitterShape::Sphere: {
            const Vec3 n = Normalize({ Rand01() * 2 - 1, Rand01() * 2 - 1, Rand01() * 2 - 1 });
            local = n * (a.shapeSize.x * std::cbrt(Rand01()));
            if (Length(n) > 0.1f) d = n;
            break;
        }
        case EmitterShape::Box:
            local = emitter.TransformDir({ (Rand01() - 0.5f) * a.shapeSize.x, (Rand01() - 0.5f) * a.shapeSize.y, (Rand01() - 0.5f) * a.shapeSize.z });
            break;
        case EmitterShape::Cone: {
            const float ang = Rand01() * 2.0f * kPi;
            const float rad = std::sqrt(Rand01());
            const Vec3 radial = u * std::cos(ang) + v * std::sin(ang);
            local = radial * (a.shapeSize.x * rad);
            const float tilt = a.coneAngle * kDegToRad * rad;
            d = Normalize(dir * std::cos(tilt) + radial * std::sin(tilt));
            break;
        }
        }
        p.pos = origin + local;
        p.vel = d * (a.speedMin + (a.speedMax - a.speedMin) * Rand01());
        p.life = std::max(0.01f, a.lifetimeMin + (a.lifetimeMax - a.lifetimeMin) * Rand01());
        p.rot = Rand01() * 2.0f * kPi;
        particles.push_back(p);
    }
}

void EffectInstance::Update(float dt)
{
    if (!asset) return;
    const EffectAsset& a = *asset;
    if (m_emitting) {
        m_time += dt;
        m_emitAccum += a.emitRate * dt;
        const int n = static_cast<int>(m_emitAccum);
        m_emitAccum -= static_cast<float>(n);
        if (n > 0) Emit(n);
        if (m_time >= a.duration) {
            if (a.loop) {
                m_time = std::fmod(m_time, std::max(a.duration, 0.01f));
                if (a.burstCount > 0) Emit(a.burstCount);
            } else {
                m_emitting = false;
            }
        }
    }
    const float dragK = std::max(0.0f, 1.0f - a.drag * dt);
    for (size_t i = 0; i < particles.size();) {
        Particle& p = particles[i];
        p.age += dt;
        if (p.age >= p.life) {
            particles[i] = particles.back();
            particles.pop_back();
            continue;
        }
        p.vel += a.gravity * dt;
        p.vel *= dragK;
        p.pos += p.vel * dt;
        ++i;
    }
}

EffectInstance* EffectSystem::Spawn(const std::shared_ptr<EffectAsset>& asset, const Mat4& emitter, uint64_t followObject,
                                    const Vec3& offset, bool autoDestroy)
{
    if (!asset) return nullptr;
    auto inst = std::make_unique<EffectInstance>();
    inst->id = m_nextId++;
    inst->asset = asset;
    inst->emitter = emitter;
    inst->followObject = followObject;
    inst->offset = offset;
    inst->autoDestroy = autoDestroy;
    inst->Play();
    m_instances.push_back(std::move(inst));
    return m_instances.back().get();
}

EffectInstance* EffectSystem::Find(uint32_t id)
{
    for (auto& i : m_instances)
        if (i->id == id) return i.get();
    return nullptr;
}

void EffectSystem::Destroy(uint32_t id)
{
    m_instances.erase(std::remove_if(m_instances.begin(), m_instances.end(), [&](const auto& i) { return i->id == id; }),
                      m_instances.end());
}

void EffectSystem::Update(World& world, float dt)
{
    for (auto& inst : m_instances) {
        if (inst->followObject) {
            if (GameObject* o = world.Find(inst->followObject)) {
                const Mat4 m = o->WorldMatrix();
                const Vec3 p = m.TransformPoint(inst->offset);
                // 월드 공간이 아닌 이펙트는 입자도 같이 옮긴다
                if (inst->asset && !inst->asset->worldSpace) {
                    const Vec3 delta = p - inst->emitter.GetTranslation();
                    for (Particle& pt : inst->particles) pt.pos += delta;
                }
                Mat4 e = m;
                e.m[12] = p.x;
                e.m[13] = p.y;
                e.m[14] = p.z;
                inst->emitter = e;
            } else {
                // 따라가던 오브젝트가 사라짐 — 남은 입자가 다 지면 인스턴스도 정리한다 (autoDestroy=false 여도 고아로 남지 않게)
                if (inst->IsEmitting()) inst->Stop(false);
                inst->autoDestroy = true;
            }
        }
        inst->Update(dt);
    }
    m_instances.erase(std::remove_if(m_instances.begin(), m_instances.end(),
                                     [](const auto& i) { return i->autoDestroy && i->IsFinished(); }),
                      m_instances.end());
}

size_t EffectSystem::ParticleCount() const
{
    size_t n = 0;
    for (const auto& i : m_instances) n += i->particles.size();
    return n;
}

} // namespace ce
