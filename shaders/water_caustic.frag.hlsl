// 물 속 코스틱: 불투명 장면 깊이에서 월드 위치를 복원해 물 부피 안에 있으면 움직이는 빛 무늬를 곱해 밝힌다 (HDR 에 곱하기 합성).
// 무늬 = 수면 법선 흔들림을 흉내 낸 위상 뒤틀림 능선(ridge) 곱. 빛 방향 따라 깊이만큼 밀어 시차를 주고, 깊을수록·그림자일수록 약하다.
Texture2D<float>       SceneDepth    : register(t0, space2);
SamplerState           DepthSamp     : register(s0, space2);
Texture2D<float>       ShadowMap     : register(t1, space2);
SamplerComparisonState ShadowSampler : register(s1, space2);

cbuffer Caustic : register(b0, space3)
{
    float4x4 uInvModel;
    float4x4 uInvViewProj;
    float4   uBoxHalf;
    float4   uPlane;     // 로컬 수면 평면 (n·p <= d)
    float4   uParams;    // x 세기, y 무늬 크기 (1/m), z 시간 s, w 깊이 감쇠 (1/m)
    float4   uView;      // xy = 1 / 화면 크기
};

cbuffer Frame : register(b1, space3)
{
    float4   uEye;
    float4   uLightDir;
    float4   uLightColor;
    float4   uSkyColor;
    float4   uGroundColor;
    float4   uFog;
    float4x4 uShadowVP;
    float4   uShadowParams;
    float4   uPointCount;
    float4   uPointPos[8];
    float4   uPointColor[8];
};

float Ridge(float x) { return 1.0 - abs(sin(x)); }

float CausticPattern(float2 p, float t)
{
    float2 q = p + 0.30 * float2(sin(p.y * 1.7 + t * 0.9), cos(p.x * 1.3 - t * 0.7));
    q += 0.16 * float2(sin(q.y * 3.1 - t * 1.3), cos(q.x * 2.7 + t * 1.1));
    float a = Ridge(q.x * 2.1 + t * 0.6) * Ridge(q.y * 2.3 - t * 0.5);
    float b = Ridge((q.x + q.y) * 1.9 - t * 0.8) * Ridge((q.x - q.y) * 2.7 + t * 0.4);
    float c = saturate(a * 0.7 + b * 0.7);
    return pow(c, 3.0);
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
    float sum = ShadowMap.SampleCmpLevelZero(ShadowSampler, uv, depth);
    sum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + float2(r, 0), depth);
    sum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + float2(-r, 0), depth);
    sum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + float2(0, r), depth);
    sum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + float2(0, -r), depth);
    return sum / 5.0;
}

float4 main(float2 uvIn : TEXCOORD0, float4 sv : SV_Position) : SV_Target0
{
    float2 uv = sv.xy * uView.xy;
    float d = SceneDepth.SampleLevel(DepthSamp, uv, 0);
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, d, 1.0);
    float4 w4 = mul(uInvViewProj, clip);
    float3 world = w4.xyz / w4.w;
    // 화면 미분은 흐름 제어 밖(조기 반환 전)에서 계산해야 쿼드 안 모든 픽셀이 균일하게 참여한다
    float3 dWx = ddx(world), dWy = ddy(world);
    if (d >= 0.99999) return float4(0, 0, 0, 0);
    float3 pl = mul(uInvModel, float4(world, 1.0)).xyz;
    // 상자 경계면(모래 단면·유리 안쪽 면)은 물속이 아니라 제외. 깊이로 복원한 위치는 몇 cm 흔들려 경계 4 cm 안쪽까지 여유를 둔다 (안 그러면 단면에 세로 줄무늬가 새어 든다)
    if (any(abs(pl) > uBoxHalf.xyz - float3(0.04, 0.012, 0.04))) return float4(0, 0, 0, 0);
    float depthBelow = uPlane.w - dot(uPlane.xyz, pl); // 수면 아래 깊이 (m)
    if (depthBelow < 0.0) return float4(0, 0, 0, 0);

    // 면 법선 (화면 미분) — 빛을 받는 정도
    float3 n = normalize(cross(dWx, dWy));
    if (dot(n, uEye.xyz - world) < 0.0) n = -n;
    float3 L = -uLightDir.xyz;
    float NoL = saturate(dot(n, L));
    float shadow = ShadowFactor(world, n);

    // 빛 방향으로 수면까지 거슬러 올라간 점의 로컬 xz (시차)
    float3 Ll = normalize(mul((float3x3)uInvModel, L));
    float2 pp = pl.xz + Ll.xz / max(abs(Ll.y), 0.35) * depthBelow;
    float c = CausticPattern(pp * uParams.y, uParams.z);
    float fade = exp(-depthBelow * uParams.w) * saturate(depthBelow * 12.0); // 수면 바로 밑은 서서히
    float gain = uParams.x * c * fade * shadow * (0.25 + 0.75 * NoL);
    return float4(gain, gain, gain * 0.96, 0.0);
}
