#pragma once
#include <vector>

namespace ce {

// 임시 씬 데이터 (월드/액터 시스템이 들어오면 교체). 에디터와 게임이 같은 씬을 본다.
struct SceneBox
{
    float center[3];
    float half[3];   // 축별 반 크기
    float color[3];
};

struct Scene
{
    std::vector<SceneBox> boxes;
    int gridHalfExtent = 20; // 바닥 격자 반경(m). 0 이면 격자 없음
};

// 지금까지 에디터 Viewport 에 보이던 데모 씬
Scene MakeDemoScene();

} // namespace ce
