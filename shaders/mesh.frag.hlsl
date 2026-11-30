// 메시 픽셀 셰이더: 방향광 램버트 + 반구 앰비언트 + 약한 하이라이트
// SDL_GPU 바인딩 규칙(HLSL): 픽셀 셰이더 uniform = b#, space3
cbuffer Material : register(b0, space3)
{
    float4 uColor;
    float4 uLightDir;   // xyz = 빛이 나가는 방향 (정규화)
    float4 uLightColor; // rgb = 색 * 세기
    float4 uAmbient;    // rgb
    float4 uEye;        // xyz = 카메라 위치
};

struct PSIn
{
    float3 worldPos : TEXCOORD0;
    float3 normal   : TEXCOORD1;
};

float4 main(PSIn i) : SV_Target0
{
    float3 n = normalize(i.normal);
    float3 v = normalize(uEye.xyz - i.worldPos);
    if (dot(n, v) < 0.0) n = -n; // 양면 (평면 뒷면 등)
    float3 l = -uLightDir.xyz;
    float ndl = saturate(dot(n, l));
    float3 h = normalize(l + v);
    float spec = pow(saturate(dot(n, h)), 32.0) * 0.15 * ndl;
    float hemi = 0.65 + 0.35 * n.y;
    float3 lit = uColor.rgb * (uAmbient.rgb * hemi + uLightColor.rgb * ndl) + uLightColor.rgb * spec;
    return float4(lit, uColor.a);
}
