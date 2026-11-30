#include "ce/DemoScene.h"
#include "ce/Components.h"
#include "ce/World.h"

namespace ce {

namespace {
GameObject* AddBox(World& w, const char* name, MeshShape shape, Vec3 pos, Vec3 scale, Color color, bool collider = true)
{
    GameObject* o = w.CreateGameObject(name);
    o->position = pos;
    o->scale = scale;
    auto* mr = o->AddComponent<MeshRenderer>();
    mr->shape = shape;
    mr->color = color;
    if (collider) o->AddComponent<BoxCollider>();
    return o;
}
} // namespace

void BuildDemoWorld(World& w)
{
    w.Clear();
    w.name = "Demo";

    GameObject* light = w.CreateGameObject("Directional Light");
    light->position = { 0, 8, 0 };
    light->rotation = { -50, -30, 0 };
    light->AddComponent<DirectionalLight>();

    GameObject* floor = AddBox(w, "Floor", MeshShape::Plane, { 0, 0, 0 }, { 40, 1, 40 }, { 0.42f, 0.45f, 0.42f, 1 }, false);
    auto* fc = floor->AddComponent<BoxCollider>();
    fc->center = { 0, -0.5f, 0 }; // 평면 아래 1m 두께 상자

    GameObject* player = w.CreateGameObject("Player");
    player->position = { 0, 0, 8 };
    player->AddComponent<FirstPersonController>();
    GameObject* cam = w.CreateGameObject("Main Camera", player);
    cam->position = { 0, 1.7f, 0 };
    cam->AddComponent<CameraComponent>();

    AddBox(w, "Crate", MeshShape::Cube, { 0, 0.5f, 0 }, { 1, 1, 1 }, { 0.85f, 0.55f, 0.25f, 1 });
    AddBox(w, "Big Block", MeshShape::Cube, { 3, 1, -2 }, { 2, 2, 2 }, { 0.3f, 0.6f, 0.9f, 1 });
    GameObject* step = AddBox(w, "Moving Step", MeshShape::Cube, { -4, 0.75f, 2 }, { 1.5f, 1.5f, 1.5f }, { 0.4f, 0.8f, 0.4f, 1 });
    step->AddComponent<Oscillator>()->amplitude = { 0, 0.6f, 0 };
    AddBox(w, "Small Box", MeshShape::Cube, { -2, 0.25f, -5 }, { 0.5f, 0.5f, 0.5f }, { 0.85f, 0.3f, 0.6f, 1 });
    AddBox(w, "Pillar", MeshShape::Cylinder, { 6, 1.5f, 3 }, { 1, 3, 1 }, { 0.75f, 0.72f, 0.65f, 1 });

    // 계층 예시: 회전하는 피벗 아래 공이 따라 돈다
    GameObject* pivot = w.CreateGameObject("Orbit Pivot");
    pivot->position = { 0, 2.5f, 0 };
    pivot->AddComponent<Rotator>()->degreesPerSecond = { 0, 60, 0 };
    GameObject* ball = AddBox(w, "Orbit Ball", MeshShape::Sphere, { 2.5f, 0, 0 }, { 0.6f, 0.6f, 0.6f }, { 0.95f, 0.85f, 0.2f, 1 }, false);
    w.SetParent(ball, pivot, -1, false);
}

void BuildPipDemoWorld(World& w)
{
    w.Clear();
    w.name = "PipDemo";
    GameObject* light = w.CreateGameObject("Directional Light");
    light->rotation = { -45, -30, 0 };
    light->AddComponent<DirectionalLight>();
    GameObject* cube = AddBox(w, "Cube", MeshShape::Cube, { 0, 0, 0 }, { 1.5f, 1.5f, 1.5f }, { 0.4f, 0.8f, 0.4f, 1 }, false);
    (void)cube;
}

} // namespace ce
