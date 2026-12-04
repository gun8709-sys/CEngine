#pragma once
#include "ce/Math.h"

namespace ce {

// 물 부피 렌더 설정 (ModelRenderer::water). 부피 = 모델 로컬의 상자 [-boxHalf, boxHalf] 중 평면 n·p <= planeD 아래.
// 두께(빛이 물속을 지난 길이)는 이 상자·평면과 불투명 장면 깊이로 구한다 — 윗면 높이장의 굴곡은 두께에 반영하지 않는다 (몇 cm 라 무시)
struct WaterShading
{
    Vec3  boxHalf{ 1, 1, 1 };
    Vec3  planeN{ 0, 1, 0 };       // 모델 로컬 수면 평면 법선
    float planeD = 0.0f;
    float absorb[3] = { 0.55f, 0.16f, 0.09f };   // Beer-Lambert 흡수 계수 (1/m, 선형 RGB) — 클수록 짙다
    float scatter[3] = { 0.10f, 0.55f, 0.58f };  // 물 몸 산란색 (선형 RGB). 두꺼울수록 이 색으로 수렴
    float refraction = 0.05f;      // 굴절 오프셋 세기 (화면 비율)
    float detail = 1.0f;           // 윗면 미세 잔물결 세기 (0 이면 매끈)
    float reflection = 1.0f;       // 프레넬 반사 세기 배수
    float causticStrength = 0.8f;  // 코스틱 밝기 (0 이면 끔)
    float causticScale = 14.0f;    // 코스틱 무늬 크기 (1/m)
    float causticFade = 0.9f;      // 깊이 감쇠 (1/m)
    float time = 0.0f;             // 애니메이션 시간 s (호출자가 올린다)
};

} // namespace ce
