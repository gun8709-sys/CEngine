// 블룸 다운샘플: 13탭 필터 (Jimenez 2014, "Next Generation Post Processing in Call of Duty: Advanced Warfare").
// 첫 단계는 밝은 부분만 남기는 부드러운 임계값(soft knee) 적용
Texture2D<float4> Src     : register(t0, space2);
SamplerState      SrcSamp : register(s0, space2);

cbuffer Params : register(b0, space3)
{
    float4 uParams; // xy = 원본 텍셀 크기, z = 임계값, w = 1 이면 첫 단계
};

float3 Prefilter(float3 c)
{
    float br = max(c.r, max(c.g, c.b));
    float knee = uParams.z * 0.5;
    float soft = clamp(br - uParams.z + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee + 1e-4);
    float contrib = max(soft, br - uParams.z) / max(br, 1e-4);
    return c * contrib;
}

float4 main(float2 uv : TEXCOORD0) : SV_Target0
{
    float2 t = uParams.xy;
    float3 a = Src.SampleLevel(SrcSamp, uv + t * float2(-2, -2), 0).rgb;
    float3 b = Src.SampleLevel(SrcSamp, uv + t * float2(0, -2), 0).rgb;
    float3 c = Src.SampleLevel(SrcSamp, uv + t * float2(2, -2), 0).rgb;
    float3 d = Src.SampleLevel(SrcSamp, uv + t * float2(-2, 0), 0).rgb;
    float3 e = Src.SampleLevel(SrcSamp, uv, 0).rgb;
    float3 f = Src.SampleLevel(SrcSamp, uv + t * float2(2, 0), 0).rgb;
    float3 g = Src.SampleLevel(SrcSamp, uv + t * float2(-2, 2), 0).rgb;
    float3 h = Src.SampleLevel(SrcSamp, uv + t * float2(0, 2), 0).rgb;
    float3 i = Src.SampleLevel(SrcSamp, uv + t * float2(2, 2), 0).rgb;
    float3 j = Src.SampleLevel(SrcSamp, uv + t * float2(-1, -1), 0).rgb;
    float3 k = Src.SampleLevel(SrcSamp, uv + t * float2(1, -1), 0).rgb;
    float3 l = Src.SampleLevel(SrcSamp, uv + t * float2(-1, 1), 0).rgb;
    float3 m = Src.SampleLevel(SrcSamp, uv + t * float2(1, 1), 0).rgb;
    float3 col = e * 0.125 + (a + c + g + i) * 0.03125 + (b + d + f + h) * 0.0625 + (j + k + l + m) * 0.125;
    if (uParams.w > 0.5) col = Prefilter(min(col, 64.0)); // 반딧불(fireflies) 방지용 상한
    return float4(col, 1.0);
}
