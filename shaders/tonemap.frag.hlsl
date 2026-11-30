// 톤매핑: 선형 HDR → 노출 → ACES 근사(Narkowicz 2015) → 감마 2.2. 알파는 그대로 (PIP 투명 배경)
Texture2D<float4> HdrTex     : register(t0, space2);
SamplerState      HdrSampler : register(s0, space2);

cbuffer Post : register(b0, space3)
{
    float4 uParams; // x 노출
};

float3 ACESFilm(float3 x)
{
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float4 main(float2 uv : TEXCOORD0) : SV_Target0
{
    float4 hdr = HdrTex.SampleLevel(HdrSampler, uv, 0);
    float3 c = ACESFilm(max(hdr.rgb, 0.0) * uParams.x);
    c = pow(c, 1.0 / 2.2);
    return float4(c, saturate(hdr.a));
}
