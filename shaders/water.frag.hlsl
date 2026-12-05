// 물 부피 표면 셰이더 (닫힌 물 덩어리의 겉껍질 — 윗면·옆면·바닥). 출력은 선형 HDR, 블렌드 없이 뒤 장면을 직접 합성한다.
//   뒤 장면 = 물을 그리기 직전의 HDR 복사본 (굴절 오프셋으로 샘플). 깊이 복사본으로 물 뒤 불투명 물체까지의 거리를 구한다
//   두께 = min(상자∩수면 평면 안에서 나가는 거리, 불투명 물체까지 거리) → Beer-Lambert 흡수 → 물 몸 산란색으로 수렴
//   반사 = 프레넬(슐릭) × 반구 환경 + 방향광 스펙큘러 (미세 잔물결 법선 포함)
// SDL_GPU 바인딩(HLSL): 픽셀 셰이더 텍스처·샘플러 = t#/s#, space2 / uniform = b#, space3
Texture2D<float4>      SceneColor    : register(t0, space2);
SamplerState           SceneSamp     : register(s0, space2);
Texture2D<float>       SceneDepth    : register(t1, space2);
SamplerState           DepthSamp     : register(s1, space2); // 점 샘플러
Texture2D<float>       ShadowMap     : register(t2, space2);
SamplerComparisonState ShadowSampler : register(s2, space2);

cbuffer Water : register(b0, space3)
{
    float4x4 uInvModel;   // 월드 → 로컬 (물 컨테이너)
    float4x4 uInvViewProj;
    float4   uBoxHalf;    // xyz 로컬 상자 반 크기
    float4   uPlane;      // xyz 로컬 수면 평면 법선, w = d (n·p <= d 가 물 안)
    float4   uPlaneWorld; // xyz 월드 수면 평면 법선
    float4   uAbsorb;     // rgb 흡수 계수 (1/m), w = 시간 s
    float4   uScatter;    // rgb 물 몸 산란색 (선형), w = 굴절 세기
    float4   uView;       // xy = 1 / 화면 크기(px), z = 미세 잔물결 세기, w = 반사 세기
    float4   uCamRight;   // xyz 카메라 오른쪽
    float4   uCamUp;      // xyz 카메라 위
    float4   uSurface;    // x = 표면 전용(1), y = 기본 혼합, z = 프레넬 혼합, w = 가장자리 페이드 폭 (m)
    float4   uSurface2;   // x = IOR, y = 거칠기
    float4   uCamFwd;     // xyz 카메라 앞 방향, w = 직교 투영(1)
    float4   uSurfTint;   // xyz 표면 아래 장면에 곱하는 투과 틴트 (선형)
};

cbuffer Frame : register(b1, space3)
{
    float4   uEye;
    float4   uLightDir;     // xyz = 빛이 나가는 방향, w = 그림자 사용
    float4   uLightColor;   // 선형 RGB * 세기
    float4   uSkyColor;
    float4   uGroundColor;
    float4   uFog;
    float4x4 uShadowVP;
    float4   uShadowParams;
    float4   uPointCount;
    float4   uPointPos[8];
    float4   uPointColor[8];
};

struct PSIn
{
    float3 worldPos : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float2 uv       : TEXCOORD2; // x = 1 윗면 / 0 옆면·바닥
    float4 pos      : SV_Position;
};

static const float PI = 3.14159265;

float3 WorldFromDepth(float2 uv, float depth)
{
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    float4 w = mul(uInvViewProj, clip);
    return w.xyz / w.w;
}

// 윗면 미세 잔물결: 방향이 다른 사인파 몇 개의 기울기 합 (법선 흔들림)
float2 RippleSlope(float2 p, float t)
{
    float2 s = float2(0, 0);
    const float2 dirs[4] = { float2(0.8, 0.6), float2(-0.5, 0.86), float2(0.97, -0.25), float2(-0.9, -0.43) };
    const float freq[4] = { 38.0, 61.0, 93.0, 131.0 };
    const float amp[4] = { 1.0, 0.7, 0.45, 0.3 };
    const float spd[4] = { 1.1, -1.5, 1.9, -2.3 };
    [unroll] for (int i = 0; i < 4; ++i) {
        float ph = dot(p, dirs[i]) * freq[i] + t * spd[i];
        s += dirs[i] * (cos(ph) * amp[i] * freq[i]);
    }
    return s * 0.00028;
}

float ShadowFactor(float3 worldPos, float3 n)
{
    if (uLightDir.w < 0.5) return 1.0;
    float3 p = worldPos + n * uShadowParams.w;
    float4 sp = mul(uShadowVP, float4(p, 1.0));
    float3 c = sp.xyz / sp.w;
    float2 uv = float2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0) || c.z > 1.0) return 1.0;
    float depth = c.z - uShadowParams.x;
    float r = uShadowParams.y * uShadowParams.z;
    float sum = 0.0;
    sum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv, depth);
    sum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + float2(r, 0), depth);
    sum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + float2(-r, 0), depth);
    sum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + float2(0, r), depth);
    sum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + float2(0, -r), depth);
    return sum / 5.0;
}

// 유전체 프레넬 반사율 (정확식, Blender Fresnel 노드와 같다). c = cos(입사각), eta = IOR
float FresnelDielectric(float c, float eta)
{
    c = saturate(c);
    float g2 = eta * eta - 1.0 + c * c;
    float g = sqrt(max(g2, 0.0));
    float a = (g - c) / (g + c);
    float b = (c * (g + c) - 1.0) / (c * (g - c) + 1.0);
    return saturate(0.5 * a * a * (1.0 + b * b));
}

// 표면 전용 경로 (컨셉 수면): 부피 흡수·산란·안개·굴절 없이 단일 수평 표면을 뒤 장면 위에 얇게 얹는다.
//   불투명도 = (기본 + 프레넬 계수 × Fresnel(IOR)) × 가장자리 페이드. 색 = 선형 기본색(uScatter.rgb) 조명 + 환경 반사, 거칠기 GGX 하이라이트
float4 SurfaceOnlyMain(PSIn i)
{
    float3 n = normalize(i.normal);
    float3 v = uCamFwd.w > 0.5 ? -normalize(uCamFwd.xyz) : normalize(uEye.xyz - i.worldPos);
    if (dot(n, v) < 0.0) n = -n; // 아래에서 본 면도 같은 표면 (구멍 없이)
    float2 suv = i.pos.xy * uView.xy;
    float sceneD = SceneDepth.SampleLevel(DepthSamp, suv, 0);
    float3 sceneW = WorldFromDepth(suv, sceneD);
    float tScene = sceneD >= 0.99999 ? 1e4 : (uCamFwd.w > 0.5 ? dot(sceneW - i.worldPos, uCamFwd.xyz) : length(sceneW - uEye.xyz) - length(uEye.xyz - i.worldPos));
    if (tScene < -0.003) discard; // 불투명 물체가 표면보다 앞
    float3 behind = SceneColor.SampleLevel(SceneSamp, suv, 0).rgb;

    float3 pl = mul(uInvModel, float4(i.worldPos, 1.0)).xyz;
    float edge = min(uBoxHalf.x - abs(pl.x), uBoxHalf.z - abs(pl.z));
    float fade = uSurface.w > 1e-5 ? saturate(edge / uSurface.w) : 1.0;
    float NoV = saturate(dot(n, v));
    float Fr = FresnelDielectric(NoV, uSurface2.x);
    float alpha = saturate((uSurface.y + uSurface.z * Fr) * fade);

    float3 lightAmb = uSkyColor.rgb * 0.55 + uLightColor.rgb * PI * 0.22;
    float3 r = reflect(-v, n);
    float3 env = lerp(uGroundColor.rgb, uSkyColor.rgb, saturate(r.y * 0.5 + 0.5));
    float3 l = -uLightDir.xyz;
    float3 h = normalize(v + l);
    float NoH = saturate(dot(n, h));
    float NoL = saturate(dot(n, l));
    float a = max(uSurface2.y * uSurface2.y, 0.02);
    float a2 = a * a;
    float dd = NoH * NoH * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * dd * dd);
    float3 specCol = uLightColor.rgb * PI * D * 0.25 * NoL * Fr * ShadowFactor(i.worldPos, n);
    float3 surfCol = lerp(uScatter.rgb * lightAmb, env * 0.9, Fr) + specCol;
    behind *= lerp(1.0, uSurfTint.xyz, fade); // 투과 틴트: 물속·수면 너머가 옅은 청록. 휘도 보존 색조 이동이라 채널별로 1 을 조금 넘을 수 있다 (물리 투과 아님). 가장자리 페이드를 따른다
    return float4(lerp(behind, surfCol, alpha), 1.0);
}

float4 main(PSIn i) : SV_Target0
{
    if (uSurface.x > 0.5) return SurfaceOnlyMain(i);
    const bool top = i.uv.x > 0.5;
    float3 n = normalize(i.normal);
    float3 toEye = uEye.xyz - i.worldPos;
    float dist = length(toEye);
    float3 v = toEye / max(dist, 1e-4);
    if (!top && dot(n, v) < 0.0) discard; // 뒷면 (바깥쪽 껍질만 본다)
    if (top && dot(n, v) < 0.0) n = reflect(n, v); // 윗면: 스침각에서 법선이 등을 돌려도 구멍이 나지 않게

    float2 suv = i.pos.xy * uView.xy;
    float sceneD = SceneDepth.SampleLevel(DepthSamp, suv, 0);
    float3 sceneW = WorldFromDepth(suv, sceneD);
    float tScene = sceneD >= 0.99999 ? 1e4 : length(sceneW - uEye.xyz) - dist;
    if (tScene < -0.003) discard; // 불투명 물체가 물 표면보다 앞 (물에 가려지면 안 됨)

    // 윗면: 미세 잔물결을 법선에 더한다 (월드 xz 가 아닌 로컬 xz 로 정해 수조와 함께 움직임)
    float3 pl = mul(uInvModel, float4(i.worldPos, 1.0)).xyz;
    if (top) {
        float2 sl = RippleSlope(pl.xz, uAbsorb.w) * uView.z;
        n = normalize(n + float3(sl.x, 0.0, sl.y)); // 수조가 기울어도 로컬 기준 흔들림이므로 월드 법선에 가볍게 더한다 (미세한 양)
    }

    // 두께: 이 점에서 시선 방향으로 물 부피를 나갈 때까지
    float3 dw = -v;
    float3 dl = mul((float3x3)uInvModel, dw);
    float3 p0 = pl + dl * 0.002;
    float tExit = 1e4;
    [unroll] for (int a = 0; a < 3; ++a) {
        float da = dl[a];
        if (abs(da) > 1e-6) {
            float t = ((da > 0.0 ? uBoxHalf[a] : -uBoxHalf[a]) - p0[a]) / da;
            tExit = min(tExit, t);
        }
    }
    float nd = dot(uPlane.xyz, dl);
    if (nd > 1e-6) tExit = min(tExit, (uPlane.w - dot(uPlane.xyz, p0)) / nd);
    // 가장자리(나가는 면이 가까운 곳)에서 두께가 0 으로 사라져 부피 윤곽이 배경에 녹지 않도록 광학 두께에 최소값을 더한다
    // 물 안 물체(물고기·장식)가 보이는 곳은 최소값을 줄여 물빛에 묻히지 않게 한다
    const bool objBehind = sceneD < 0.99999;
    float thick = max(min(tExit, tScene), 0.0) + (objBehind ? 0.10 : 0.30);
    // 물 안 물체(물고기·장식·바닥)는 깊어도 형체와 색이 남도록 흡수 두께를 포화시킨다 (깊이 감쇠는 유지하되 완전히 지워지지 않게). 빈 배경 쪽은 그대로
    const float thickAbs = objBehind ? thick / (1.0 + 0.85 * thick) : thick;

    // 굴절: 잔물결 기울기만큼 뒤 장면 샘플 위치를 민다 (평평한 부분은 그대로). 앞에 물체가 있으면 원위치
    float3 dev = top ? (n - normalize(uPlaneWorld.xyz)) : float3(0, 0, 0);
    float2 off = float2(dot(dev, uCamRight.xyz), -dot(dev, uCamUp.xyz)) * uScatter.w * saturate(thick * 2.0 + 0.1);
    float2 ruv = saturate(suv + off);
    float rd = SceneDepth.SampleLevel(DepthSamp, ruv, 0);
    float3 rw = WorldFromDepth(ruv, rd);
    if (rd < 0.99999 && length(rw - uEye.xyz) < dist) ruv = suv; // 굴절 샘플이 표면보다 앞 물체 → 번짐 방지
    float3 behind = SceneColor.SampleLevel(SceneSamp, ruv, 0).rgb;

    // Beer-Lambert 흡수 + 물 몸 산란
    float3 T = exp(-uAbsorb.rgb * thickAbs);
    // 옆면 너머가 빈 배경이면 투과율에 상한을 둬 물 덩어리가 배경에 녹지 않게 한다 (참고처럼 선명한 터콰이즈 옆면).
    // 물 안에 물체(물고기·장식·바닥)가 있는 곳은 그대로 두어 물빛에 묻히지 않는다
    if (!top && sceneD >= 0.99999) T = min(T, float3(0.34, 0.52, 0.55));
    float3 lightAmb = uSkyColor.rgb * 0.55 + uLightColor.rgb * PI * 0.22;
    // 수면 아래 깊이: 깊을수록 몸 색이 어두워지고, 옆면 윗가장자리(수면선)에는 얇고 밝은 띠를 둬 부피의 경계를 또렷이 한다
    float depthBelow = max(uPlane.w - dot(uPlane.xyz, pl), 0.0);
    float3 body = uScatter.rgb * lightAmb * (1.0 - T) * lerp(1.0, 0.55, saturate(depthBelow * 0.7));
    if (!top) body += float3(0.75, 0.95, 0.95) * exp(-depthBelow * 55.0) * 0.45;
    float3 refr = behind * T + body;
    // 옆면 테두리: 모서리(다른 면과 만나는 선)까지 거리로 얇은 짙은 윤곽선 + 그 안쪽의 밝은 하이라이트 → 물 덩어리가 배경에 녹지 않고 유리 블록처럼 윤곽이 산다
    if (!top) {
        float3 dd = max(uBoxHalf.xyz - abs(pl), 0.0);
        float m0 = min(dd.x, min(dd.y, dd.z));
        float m2 = max(dd.x, max(dd.y, dd.z));
        float m1 = dd.x + dd.y + dd.z - m0 - m2; // 면 축(거의 0) 다음으로 가까운 축 = 모서리까지 거리
        float outline = exp(-m1 * 140.0);
        float he = (m1 - 0.025) * 60.0; // pow(음수, 2) 는 정의되지 않으므로 직접 제곱
        float hi = exp(-he * he);
        refr = lerp(refr, refr * float3(0.62, 0.80, 0.82), outline * 0.75);
        refr += float3(0.80, 0.97, 0.96) * hi * 0.30;
    }

    // 반사: 프레넬 × 반구 환경, 방향광 스펙큘러
    float NoV = saturate(dot(n, v));
    float F = 0.02 + 0.98 * pow(1.0 - NoV, 5.0);
    if (!top) F = max(F, 0.28 * pow(1.0 - NoV, 3.0)); // 옆면 스침각 테두리: 비스듬히 보이는 면일수록 하늘빛이 감돌게
    F = saturate(F * uView.w * (top ? 1.0 : 0.7));
    float3 r = reflect(-v, n);
    float3 env = lerp(uGroundColor.rgb, uSkyColor.rgb, saturate(r.y * 0.5 + 0.5));
    float3 l = -uLightDir.xyz;
    float3 h = normalize(v + l);
    float NoH = saturate(dot(n, h));
    float NoL = saturate(dot(n, l));
    float spec = (top ? 1.0 : 0.35) * (pow(NoH, 700.0) * (700.0 + 8.0) / (8.0 * PI) + 0.10 * pow(NoH, 60.0) * (60.0 + 8.0) / (8.0 * PI)) * NoL; // 좁은 햇빛 반짝임 + 넓은 부드러운 번쩍임
    float3 specCol = uLightColor.rgb * PI * spec * (0.04 + 0.96 * pow(1.0 - saturate(dot(h, v)), 5.0)) * ShadowFactor(i.worldPos, n);
    float3 color = lerp(refr, env * 0.9, F) + specCol;
    if (top) color *= 1.06; // 윗면은 옆면보다 살짝 밝게 (하늘빛 확산)
    return float4(color, 1.0);
}
