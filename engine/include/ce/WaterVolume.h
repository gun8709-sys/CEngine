#pragma once
#include <functional>
#include <vector>

#include "ce/Asset.h"
#include "ce/Math.h"
#include "ce/WaterShading.h"

// 물 부피 메시 (닫힌 물 덩어리): 입자 유체 → 수면 높이장 → 컨테이너 로컬의 닫힌 겉껍질 메시 (ModelRenderer::water 로 그린다).
//   · 윗면 = 월드 수평 격자(sampleCell, 약 5 cm)에 입자 상단 높이를 표본 → 강건한 평면 맞춤 → 평면 대비 잔차를 가우스 평활(빈 칸은 정규화 합성곱으로 메움)
//     → 로컬 (x,z) 격자(meshCell)마다 수면 y 를 풀고, WaterRipple 같은 고해상도 잔물결 높이를 더한다. 입자의 거친 표면(Surface Nets)은 쓰지 않는다
//   · 옆면·바닥은 컨테이너 벽까지 내려 닫는다 (지형이 있으면 지형 높이까지만). 유리 외관은 그리지 않는다
//   · 기울임 = 평면 + 출렁임 성분이므로 흔들어도 수면이 찢어지지 않는다
//   · 컨테이너 로컬 +Y 의 월드 수직 성분(den)이 0.2 미만으로 기울면(옆으로 누움) 높이장 가정이 깨지므로 |den| 을 0.2 로 묶어 경사 구간을 완만히 근사한다 (부피는 대략 보존)
//   · den < 0 (90° 넘게 기울이거나 뒤집음) 이면 물은 로컬 [수면 y, +boxHalf.y] 구간이므로 윗면·벽·덮개를 위아래 반전해 만든다 (지형은 무시)
// 메시 정점: uv.x = 1 윗면, 0 옆면·바닥. 법선은 바깥쪽.
namespace ce {

struct WaterVolumeParams
{
    Vec3  boxHalf{ 1, 1, 1 };      // 컨테이너 로컬 상자 반 크기
    float sampleCell = 0.05f;      // 입자 상단 높이 표본 간격 (월드 수평)
    float meshCell = 0.03f;        // 윗면 메시 간격 (로컬 xz)
    float smoothSigma = 0.10f;     // 가우스 평활 반경 (m). 입자 간격이 더 크면 간격을 쓴다
    float particleSpacing = 0.0f;  // 입자 간격 (m, 0 이면 평활 반경만 쓴다)
    float restLevel = 0.0f;        // 입자가 없을 때 쓸 로컬 수위 y
    float surfaceOffsetScale = 0.55f; // 최상단 입자 중심에 더하는 높이 = 입자 간격 × 이 값
    float rippleGain = 1.0f;       // 잔물결 높이 배수
    bool  surfaceOnly = false;     // true = 수평 윗면 격자만 만든다 (옆면·바닥·덮개 없음, 렌더 전용 — 입자 물리와 무관). 컨셉 수면
    float restFlatten = 0.0f;      // > 0 (m) = 정지 평탄화: 이 크기보다 작은 기울기·수위 오프셋·잔차는 걸러 가만히 있을 때 수위 평면이 정확히 수평 (0 = 끔). 큰 출렁임은 높이장 그대로
};

class WaterRipple;

class WaterVolumeBuilder
{
public:
    // particles: 월드 입자 위치. localToWorld: 컨테이너 행렬(회전+이동, 스케일 없음). terrain: 로컬 (x,z) → 지형 윗면 y (없으면 바닥).
    // ripple: 있으면 로컬 (x,z) 높이를 윗면에 더하고 법선에 반영. shading 을 주면 boxHalf·수면 평면(planeN·planeD)을 채운다.
    // 반환: 정점 수. mesh 의 정점/인덱스/서브메시/경계/revision 을 갱신한다
    size_t Build(const std::vector<Vec3>& particles, const Mat4& localToWorld, const WaterVolumeParams& p, const std::function<float(float, float)>& terrain,
                 const WaterRipple* ripple, MeshAsset& mesh, WaterShading* shading);
    // 마지막 Build 의 수면 (로컬 x,z → 윗면 y, 잔물결 포함). 빌드 전엔 restLevel
    float SurfaceY(float x, float z) const;
    float LastBuildMs() const { return m_ms; }
    // 마지막 Build 의 윗면 높이장이 평면에서 벗어난 정도 (m, 잔차 최대 절댓값) — 시험용
    float LastResidualMax() const { return m_residualMax; }

private:
    float m_ms = 0, m_residualMax = 0;
    // 월드 격자
    int   m_wn = 0;
    float m_wOrgX = 0, m_wOrgZ = 0, m_wCell = 0.05f;
    std::vector<float> m_top1, m_top2, m_top3, m_cnt, m_res, m_wgt, m_tmpA, m_kernel;
    float m_kernelSigma = -1.0f; // m_kernel 을 만든 σ (격자 칸 단위) — 같으면 재사용
    // 마지막 윗면 (로컬 격자)
    int   m_nx = 0, m_nz = 0;
    float m_x0 = 0, m_z0 = 0, m_cell = 0.03f, m_dz = 0.03f, m_rest = 0;
    std::vector<float> m_y;
};

} // namespace ce
