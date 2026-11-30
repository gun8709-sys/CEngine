// 블룸 업샘플: 3x3 텐트 필터로 한 단계 작은 결과를 키워 더한다 (파이프라인이 더하기 합성)
Texture2D<float4> Src     : register(t0, space2);
SamplerState      SrcSamp : register(s0, space2);

cbuffer Params : register(b0, space3)
{
    float4 uParams; // xy = 원본 텍셀 크기, z = 반경 배율
};

float4 main(float2 uv : TEXCOORD0) : SV_Target0
{
    float2 t = uParams.xy * uParams.z;
    float3 c = Src.SampleLevel(SrcSamp, uv, 0).rgb * 4.0;
    c += (Src.SampleLevel(SrcSamp, uv + float2(-t.x, 0), 0).rgb + Src.SampleLevel(SrcSamp, uv + float2(t.x, 0), 0).rgb +
          Src.SampleLevel(SrcSamp, uv + float2(0, -t.y), 0).rgb + Src.SampleLevel(SrcSamp, uv + float2(0, t.y), 0).rgb) * 2.0;
    c += Src.SampleLevel(SrcSamp, uv + float2(-t.x, -t.y), 0).rgb + Src.SampleLevel(SrcSamp, uv + float2(t.x, -t.y), 0).rgb +
         Src.SampleLevel(SrcSamp, uv + float2(-t.x, t.y), 0).rgb + Src.SampleLevel(SrcSamp, uv + float2(t.x, t.y), 0).rgb;
    return float4(c / 16.0, 1.0);
}
