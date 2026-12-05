// 톤매핑: 선형 HDR + 블룸 → 노출 → 곡선 → 표시 인코딩. 알파는 그대로 (PIP 투명 배경)
// uParams.z = 곡선 방식: 0 ACES 근사(Narkowicz 2015) + 감마 2.2, 1 톤매핑 없음(잘라내기 + 정확한 sRGB, 2D 아트 색 그대로),
//             2 AgX (Blender «AgX» 뷰 변환 근사 — Rec.2020 기준 inset → AgX Log 정규화 → 룩 대비(uParams.w) → 기본 곡선 → outset → sRGB)
// AgX 구조(Rec.2020 기준 inset/outset 행렬, AgX Log 25 stop 범위 -12.47393~12.526, 로그 공간 룩 대비)는 Blender 5.2 OCIO 설정과 같다.
//   inset/outset 행렬은 공개 구현 three.js AgXToneMapping (MIT)·Google Filament (Apache-2.0) 의 수치. 기본 곡선은 그 6차 근사 대신
//   Blender 5.2 «AgX» 뷰 변환의 회색 램프 출력(501 표본)에 직접 맞춘 8차 다항식이다 (최대 오차 4.1/255, CustomEngine_25 build/C25/agx/fit/fit.py).
//   «AgX - Medium High Contrast» 룩 = 대비 1.2 (Blender 값): 회색 최대 4/255·채도 높은 색 최대 약 17/255 차이 (Blender 의 휘도 보정·E-Gamut 3D LUT 는 재현하지 않음)
Texture2D<float4> HdrTex       : register(t0, space2);
SamplerState      HdrSampler   : register(s0, space2);
Texture2D<float4> BloomTex     : register(t1, space2);
SamplerState      BloomSampler : register(s1, space2);

cbuffer Post : register(b0, space3)
{
    float4 uParams; // x 노출, y 블룸 세기, z 톤매핑 방식 (0 ACES, 1 없음, 2 AgX), w AgX 룩 대비 (0 또는 1 = 기본 «AgX Base»)
};

float3 ACESFilm(float3 x)
{
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float3 LinearToSrgb(float3 c)
{
    c = saturate(c);
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

// AgX 기본 곡선 (AgX Log 0~1 → 표시 곡선 값, 선형 = 값^2.2). Blender 5.2 AgX 회색 램프에 맞춘 8차 다항식 (Horner)
float3 AgXCurve(float3 x)
{
    float3 y = 493.273472;
    y = y * x - 2084.03178;
    y = y * x + 3542.15768;
    y = y * x - 3068.14397;
    y = y * x + 1412.21536;
    y = y * x - 330.896242;
    y = y * x + 37.9042835;
    y = y * x - 1.4881624;
    y = y * x + 0.016022818;
    return max(y, 0.0);
}

// 선형 sRGB(Rec.709) HDR → AgX 표시 sRGB (0~1, 감마 인코딩된 값)
float3 AgX(float3 lin, float lookContrast)
{
    // Rec.709 → Rec.2020 (행 우선: 결과 성분 = 행 · 입력)
    const float3x3 toRec2020 = float3x3(0.6274, 0.3293, 0.0433,
                                        0.0691, 0.9195, 0.0113,
                                        0.0164, 0.0880, 0.8956);
    const float3x3 fromRec2020 = float3x3( 1.6605, -0.5876, -0.0728,
                                          -0.1246,  1.1329, -0.0083,
                                          -0.0182, -0.1006,  1.1187);
    const float3x3 inset = float3x3(0.856627153315983, 0.0951212405381588, 0.0482516061458583,
                                    0.137318972929847, 0.761241990602591, 0.101439036467562,
                                    0.11189821299995, 0.0767994186031903, 0.811302368396859);
    const float3x3 outset = float3x3( 1.1271005818144368, -0.11060664309660323, -0.016493938717834573,
                                     -0.1413297634984383,  1.157823702216272,   -0.016493938717834257,
                                     -0.14132976349843826, -0.11060664309660294,  1.2519364065950405);
    const float minEv = -12.47393, maxEv = 12.5260688117; // Blender AgX Log 범위 (log2, 25 stop)
    float3 c = mul(toRec2020, lin);
    c = mul(inset, c);
    c = clamp((log2(max(c, 1e-10)) - minEv) / (maxEv - minEv), 0.0, 1.0);
    // 룩: AgX Log 공간에서 중간 회색(0.18 → 0.4) 기준 대비 (Blender GradingPrimary log 대비와 같은 형태). Medium High Contrast = 1.2
    const float pivot = (log2(0.18) - minEv) / (maxEv - minEv);
    if (lookContrast > 0.0 && lookContrast != 1.0) c = saturate((c - pivot) * lookContrast + pivot);
    c = AgXCurve(c);
    c = mul(outset, c);
    c = pow(max(c, 0.0), 2.2);       // 표시 곡선을 선형으로
    c = saturate(mul(fromRec2020, c)); // Rec.2020 → Rec.709, 색역 밖은 잘라낸다
    return LinearToSrgb(c);           // 정확한 sRGB 인코딩
}

float3 Curve(float3 lin)
{
    if (uParams.z > 1.5) return AgX(lin, uParams.w);
    if (uParams.z > 0.5) return LinearToSrgb(lin);
    return pow(ACESFilm(lin), 1.0 / 2.2);
}

float4 main(float2 uv : TEXCOORD0) : SV_Target0
{
    float4 hdr = HdrTex.SampleLevel(HdrSampler, uv, 0);
    float3 bloom = BloomTex.SampleLevel(BloomSampler, uv, 0).rgb;
    // 투명 배경(PIP·낚시 오버레이) 위에 알파 합성된 픽셀은 rgb 에 알파가 이미 곱해져 있다 (선형 c·a).
    // 곡선(sRGB·ACES·AgX)은 곱해지기 전 색에 걸고 다시 알파를 곱해야 바탕화면 합성(out = rgb + 바탕·(1-a))과 맞는다.
    // 불투명(a=1)과 완전 투명(a=0, 블룸만) 픽셀은 예전과 같은 값이다
    const float a0 = saturate(hdr.a);
    const float3 straight = a0 > 1e-4 ? hdr.rgb / a0 : hdr.rgb;
    const float3 lin = max(straight + bloom * uParams.y, 0.0) * uParams.x;
    const float3 bloomLin = max(bloom * uParams.y, 0.0) * uParams.x;
    const float3 cSurf = Curve(lin);
    const float3 cBloom = a0 < 1.0 ? Curve(bloomLin) : float3(0.0, 0.0, 0.0); // 불투명 픽셀은 쓰지 않는다 (AgX 는 비싸다)
    float3 c = cSurf * a0 + cBloom * (1.0 - a0);
    // 블룸이 투명 배경(PIP)에도 보이도록 알파를 조금 올린다
    float a = saturate(hdr.a + dot(bloom * uParams.y, float3(0.3, 0.5, 0.2)));
    return float4(c, a);
}
