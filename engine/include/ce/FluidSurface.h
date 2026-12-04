#pragma once
#include <vector>

#include "ce/Asset.h"
#include "ce/Fluid.h"

// 유체 표면 메시 (Surface Nets): 입자 밀도장을 컨테이너 로컬 격자에서 만들어 등위면을 MeshAsset 으로 뽑는다.
// 메시는 컨테이너 로컬 좌표 — 렌더할 때 컨테이너 자세 행렬을 곱한다. 반투명 물에 쓴다 (법선은 밀도 기울기, 바깥쪽).
namespace ce {

struct FluidSurfaceParams
{
    float cellSize = 0.0f;     // 0 = 입자 간격의 0.6 배
    float isoLevel = 0.5f;     // 밀도장(입자 간격 단위로 정규화) 등위값
    float radiusScale = 1.6f;  // 입자 기여 반경 = 간격 × 이 값
    int   smoothIterations = 1;// 정점 라플라시안 평활
    bool  closeAtWalls = true; // 컨테이너 벽에 닿는 면을 벽 평면까지 늘려 닫는다 (물이 벽에서 끊겨 보이지 않게)
};

class FluidSurfaceBuilder
{
public:
    // 반환: 정점 수. mesh 의 정점/인덱스를 덮어쓰고 FinishMesh 와 같은 방식으로 경계·revision 을 갱신한다.
    // 입자가 하나도 없으면 빈 메시.
    size_t Build(const Fluid& fluid, const FluidSurfaceParams& params, MeshAsset& mesh);
    float  LastBuildMs() const { return m_ms; }
private:
    float m_ms = 0;
    std::vector<float> m_field;
    std::vector<int>   m_index;
};

} // namespace ce
