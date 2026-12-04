// 절차적 하늘: 천정·지평선·지면 3색 그라데이션 + 태양 원반과 빛무리 (선형 HDR)
cbuffer Sky : register(b0, space3)
{
    float4x4 uInvViewProj;
    float4   uEye;
    float4   uSunDir;   // xyz = 태양을 향한 방향, w = 태양 크기
    float4   uSunColor; // 선형 RGB * 세기
    float4   uZenith;
    float4   uHorizon;
    float4   uGround;
    float4   uMode;     // x = 1 이면 화면 세로 그라데이션 (uZenith 위 → uGround 아래)
};

float4 main(float2 uv : TEXCOORD0) : SV_Target0
{
    if (uMode.x > 0.5) return float4(lerp(uZenith.rgb, uGround.rgb, smoothstep(0.0, 1.0, uv.y)), 1.0);
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 1.0, 1.0);
    float4 w = mul(uInvViewProj, clip);
    float3 dir = normalize(w.xyz / w.w - uEye.xyz);
    float t = dir.y;
    float3 col;
    if (t >= 0.0) col = lerp(uHorizon.rgb, uZenith.rgb, pow(saturate(t), 0.45));
    else col = lerp(uHorizon.rgb, uGround.rgb, pow(saturate(-t * 4.0), 0.6));
    float s = saturate(dot(dir, uSunDir.xyz));
    float size = max(uSunDir.w, 0.0);
    if (size > 0.0) {
        float edge = 1.0 - 0.00012 * size * size;
        float disk = smoothstep(edge - 0.00002, edge, s);
        float glow = pow(s, 400.0 / size) * 0.6 + pow(s, 12.0) * 0.08;
        col += uSunColor.rgb * (disk * 20.0 + glow) * step(-0.02, t);
    }
    return float4(col, 1.0);
}
