#include "ce/Scene.h"

namespace ce {

Scene MakeDemoScene()
{
    Scene s;
    s.boxes = {
        { {  0, 0.5f,  0 }, { 0.5f, 0.5f, 0.5f },    { 0.85f, 0.55f, 0.25f } },
        { {  3, 1.0f, -2 }, { 1.0f, 1.0f, 1.0f },    { 0.3f, 0.6f, 0.9f } },
        { { -4, 0.75f, 2 }, { 0.75f, 0.75f, 0.75f }, { 0.4f, 0.8f, 0.4f } },
        { { -2, 0.25f, -5 }, { 0.25f, 0.25f, 0.25f }, { 0.85f, 0.3f, 0.6f } },
    };
    return s;
}

} // namespace ce
