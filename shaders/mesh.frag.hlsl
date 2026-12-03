// PBR 픽셀 셰이더 (메탈릭·러프니스 워크플로) — 기본 도형과 FBX 모델이 함께 쓴다. 출력은 선형 HDR.
//   직접광: GGX 법선 분포 + 높이 상관 스미스 가시성 + 슐릭 프레넬, 에너지 보존 램버트 확산
//   간접광: 하늘/지면 반구 조도 + 근사 환경 BRDF (Karis 해석 근사)
//   방향광 그림자: 섀도맵 비교 샘플 12탭 포아송 PCF / 점광원 최대 8개 (역제곱 + 범위 창 함수) / 거리 지수 안개
// SDL_GPU 바인딩(HLSL): 픽셀 셰이더 텍스처·샘플러 = t#/s#, space2 / uniform = b#, space3
Texture2D<float>       ShadowMap     : register(t0, space2);
SamplerComparisonState ShadowSampler : register(s0, space2);
Texture2D<float4>      BaseColorMap  : register(t1, space2); // sRGB 텍스처 → 하드웨어가 선형으로
SamplerState           BaseColorSamp : register(s1, space2);
Texture2D<float4>      NormalMap     : register(t2, space2);
SamplerState           NormalSamp    : register(s2, space2);
Texture2D<float4>      OrmMap        : register(t3, space2); // R 차폐, G 거칠기, B 금속성
SamplerState           OrmSamp       : register(s3, space2);
Texture2D<float4>      EmissiveMap   : register(t4, space2);
SamplerState           EmissiveSamp  : register(s4, space2);

#ifndef CE_INSTANCED
cbuffer Material : register(b0, space3)
{
    float4 uBaseColor; // 선형 RGB, a = 불투명도
    float4 uParams;    // x 금속성, y 거칠기, z 노멀 세기, w 1 이면 조명 없음
    float4 uEmissive;  // 선형 RGB * 세기
    float4 uUv;        // xy UV 반복, z 1 이면 DirectX 노멀맵(초록 아래), w 1 이면 노멀맵 있음
};
#endif

// 이번 픽셀의 머티리얼 값 (일반: cbuffer, 인스턴싱: 정점 셰이더가 넘긴 인스턴스 값)
static float4 gBaseColor, gParams, gEmissive, gUv;

cbuffer Frame : register(b1, space3)
{
    float4   uEye;
    float4   uLightDir;     // xyz = 빛이 나가는 방향, w = 그림자 사용
    float4   uLightColor;   // 선형 RGB * 세기
    float4   uSkyColor;     // 하늘 쪽 주변광 (선형, 세기 포함)
    float4   uGroundColor;  // 지면 쪽 주변광
    float4   uFog;          // rgb 안개 색(선형), a 밀도
    float4x4 uShadowVP;
    float4   uShadowParams; // x 바이어스, y 텍셀 크기, z 부드러움(텍셀)
    float4   uPointCount;
    float4   uPointPos[8];   // xyz 위치, w 범위
    float4   uPointColor[8]; // 선형 RGB * 세기
};

struct PSIn
{
    float3 worldPos : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float2 uv       : TEXCOORD2;
#ifdef CE_INSTANCED
    nointerpolation float4 instBaseColor : TEXCOORD3;
    nointerpolation float4 instParams    : TEXCOORD4;
    nointerpolation float4 instEmissive  : TEXCOORD5;
    nointerpolation float4 instUv        : TEXCOORD6;
#endif
};

static const float PI = 3.14159265;

float D_GGX(float NoH, float a)
{
    float a2 = a * a;
    float d = NoH * NoH * (a2 - 1.0) + 1.0;
    return a2 / (PI * d * d);
}

float V_SmithGGXCorrelated(float NoV, float NoL, float a)
{
    float a2 = a * a;
    float gv = NoL * sqrt(NoV * NoV * (1.0 - a2) + a2);
    float gl = NoV * sqrt(NoL * NoL * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 1e-5);
}

float3 F_Schlick(float3 f0, float VoH)
{
    return f0 + (1.0 - f0) * pow(1.0 - VoH, 5.0);
}

float2 EnvBRDFApprox(float roughness, float NoV)
{
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}

static const float2 kPoisson[12] = {
    float2(-0.326, -0.406), float2(-0.840, -0.074), float2(-0.696, 0.457), float2(-0.203, 0.621),
    float2(0.962, -0.195), float2(0.473, -0.480), float2(0.519, 0.767), float2(0.185, -0.893),
    float2(0.507, 0.064), float2(0.896, 0.412), float2(-0.322, -0.933), float2(-0.792, -0.598)
};

float ShadowFactor(float3 worldPos, float3 n)
{
    if (uLightDir.w < 0.5) return 1.0;
    // 법선 방향으로 살짝 밀어 그림자 여드름(acne) 감소
    float3 p = worldPos + n * (uShadowParams.w);
    float4 sp = mul(uShadowVP, float4(p, 1.0));
    float3 c = sp.xyz / sp.w;
    float2 uv = float2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0) || c.z > 1.0) return 1.0;
    float depth = c.z - uShadowParams.x;
    float r = uShadowParams.y * uShadowParams.z;
    float sum = 0.0;
    [unroll] for (int i = 0; i < 12; ++i)
        sum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + kPoisson[i] * r, depth);
    return sum / 12.0;
}

// 탄젠트 없이 화면 미분으로 TBN 을 만들어 노멀맵 적용 (Schüler 2013 "Followup: Normal Mapping Without Precomputed Tangents")
float3 PerturbNormal(float3 n, float3 p, float2 uv, float3 mapSample)
{
    float3 m = mapSample * 2.0 - 1.0;
    if (gUv.z > 0.5) m.y = -m.y;
    m.xy *= gParams.z;
    float3 dp1 = ddx(p), dp2 = ddy(p);
    float2 duv1 = ddx(uv), duv2 = ddy(uv);
    float3 dp2perp = cross(dp2, n);
    float3 dp1perp = cross(n, dp1);
    float3 t = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 b = dp2perp * duv1.y + dp1perp * duv2.y;
    float invmax = rsqrt(max(max(dot(t, t), dot(b, b)), 1e-12));
    // 이 엔진의 UV 는 아래로 갈수록 v 증가 (DirectX) → 비탄젠트 부호를 뒤집어 OpenGL 식 노멀맵 기준으로 맞춘다
    return normalize(t * invmax * m.x - b * invmax * m.y + n * m.z);
}

float3 Shade(float3 albedo, float metallic, float roughness, float3 n, float3 v, float3 l, float3 radiance)
{
    float NoL = saturate(dot(n, l));
    if (NoL <= 0.0) return float3(0, 0, 0);
    float3 h = normalize(v + l);
    float NoV = max(dot(n, v), 1e-4);
    float NoH = saturate(dot(n, h));
    float VoH = saturate(dot(v, h));
    float a = roughness * roughness;
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 F = F_Schlick(f0, VoH);
    float3 spec = D_GGX(NoH, a) * V_SmithGGXCorrelated(NoV, NoL, a) * F;
    float3 diff = (1.0 - F) * (1.0 - metallic) * albedo / PI;
    return (diff + spec) * radiance * NoL;
}

float4 main(PSIn i) : SV_Target0
{
#ifdef CE_INSTANCED
    gBaseColor = i.instBaseColor; gParams = i.instParams; gEmissive = i.instEmissive; gUv = i.instUv;
#else
    gBaseColor = uBaseColor; gParams = uParams; gEmissive = uEmissive; gUv = uUv;
#endif
    float2 uv = i.uv * gUv.xy;
    float4 baseTex = BaseColorMap.Sample(BaseColorSamp, uv);
    float3 albedo = gBaseColor.rgb * baseTex.rgb;
    // 불투명 파이프라인(블렌드 없음)은 알파를 1로 내보내야 톤매핑 출력(뷰포트·PIP 투명 창)에 구멍이 나지 않는다.
    // 반투명 파이프라인(mesh_alpha.frag, CE_TRANSLUCENT)만 머티리얼·텍스처 알파를 쓴다
#ifdef CE_TRANSLUCENT
    const float alpha = saturate(gBaseColor.a * baseTex.a);
    if (alpha <= 0.002) discard;
#else
    const float alpha = 1.0;
#endif
    float3 emissive = gEmissive.rgb * EmissiveMap.Sample(EmissiveSamp, uv).rgb;
    if (gParams.w > 0.5) return float4(albedo + emissive, alpha);

    float3 n = normalize(i.normal);
    float3 toEye = uEye.xyz - i.worldPos;
    float dist = length(toEye);
    float3 v = toEye / max(dist, 1e-4);
    if (dot(n, v) < 0.0) n = -n; // 양면 (평면 뒷면 등)
    const float3 geoN = n; // 그림자 오프셋은 노멀맵 전 기하 법선으로 (노멀맵 디테일로 샘플 위치가 흔들리지 않게)
    if (gUv.w > 0.5) n = PerturbNormal(n, i.worldPos, uv, NormalMap.Sample(NormalSamp, uv).xyz);
    float3 orm = OrmMap.Sample(OrmSamp, uv).rgb;
    float metallic = saturate(gParams.x * orm.b);
    float roughness = clamp(gParams.y * orm.g, 0.03, 1.0);

    // 직접광: 방향광 (세기 1 = 예전 램버트 밝기가 되도록 PI 를 곱한다)
    // 빛을 등진 면은 0 이므로 12탭 PCF 를 건너뛴다
    float3 color = Shade(albedo, metallic, roughness, n, v, -uLightDir.xyz, uLightColor.rgb * PI);
    if (any(color > 0.0)) color *= ShadowFactor(i.worldPos, geoN);

    // 점광원
    int count = (int)uPointCount.x;
    for (int k = 0; k < count; ++k) {
        float3 d = uPointPos[k].xyz - i.worldPos;
        float d2 = max(dot(d, d), 1e-4);
        float range = uPointPos[k].w;
        float win = saturate(1.0 - pow(d2 / (range * range), 2.0));
        float att = win * win / (d2 + 1.0);
        if (att > 0.0) color += Shade(albedo, metallic, roughness, n, v, d * rsqrt(d2), uPointColor[k].rgb * att * PI);
    }

    // 간접광: 하늘·지면 반구
    float NoV = max(dot(n, v), 1e-4);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 irradiance = lerp(uGroundColor.rgb, uSkyColor.rgb, n.y * 0.5 + 0.5);
    float3 r = reflect(-v, n);
    float3 env = lerp(uGroundColor.rgb, uSkyColor.rgb, saturate(r.y * 0.5 + 0.5 + roughness * 0.25));
    float2 ab = EnvBRDFApprox(roughness, NoV);
    float3 specAmb = env * (f0 * ab.x + ab.y);
    float3 diffAmb = irradiance * albedo * (1.0 - metallic);
    float ao = lerp(0.75, 1.0, saturate(n.y * 0.5 + 0.5)) * orm.r; // 아래를 향한 면은 조금 어둡게 + AO 맵
    color += (diffAmb + specAmb) * ao;
    color += emissive;

    // 거리 안개
    float fog = 1.0 - exp(-uFog.a * dist);
    color = lerp(color, uFog.rgb, saturate(fog));
    return float4(color, alpha);
}
