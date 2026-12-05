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

    // ── 표면 전용 경로 (컨셉 수면). surfaceOnly 이면 부피(옆면·바닥)·깊이 안개·흡수·산란·코스틱 없이, 메시의 단일 수평 표면만 그린다.
    //   표면 불투명도 = (surfMixBase + surfMixFresnel × Fresnel(surfIor)) × 가장자리 페이드(surfEdgeFade m). 색은 scatter[] 를 선형 기본색으로 쓴다 (흡수 없음)
    bool  surfaceOnly = false;
    float surfMixBase = 0.047f;
    float surfMixFresnel = 0.30f;
    float surfEdgeFade = 0.022f;   // 수조 벽에서 안쪽으로 페이드 폭 (m, 모델 로컬)
    float surfIor = 1.333f;
    float surfRoughness = 0.24f;
    // 표면 아래로 보이는 장면(모래·장식·배경)에 곱하는 투과 틴트 (선형 RGB, 1 = 그대로). 휘도 보존 색조 이동으로 쓰면 채널별로 1 을 조금 넘을 수 있다 (물리 투과가 아님). 컨셉의 Transparent BSDF 색 램프에 해당 — 물속이 옅은 청록으로 보이고 수조 밖 배경 위에서는 옅은 수면 판으로 보인다
    float surfTint[3] = { 1.0f, 1.0f, 1.0f };
};

} // namespace ce
