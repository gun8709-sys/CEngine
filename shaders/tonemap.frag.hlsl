// 톤매핑: 선형 HDR + 블룸 → 노출 → ACES 근사(Narkowicz 2015) → 감마 2.2. 알파는 그대로 (PIP 투명 배경)
Texture2D<float4> HdrTex       : register(t0, space2);
SamplerState      HdrSampler   : register(s0, space2);
Texture2D<float4> BloomTex     : register(t1, space2);
SamplerState      BloomSampler : register(s1, space2);

cbuffer Post : register(b0, space3)
{
    float4 uParams; // x 노출, y 블룸 세기
};

float3 ACESFilm(float3 x)
{
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float4 main(float2 uv : TEXCOORD0) : SV_Target0
{
    float4 hdr = HdrTex.SampleLevel(HdrSampler, uv, 0);
    float3 bloom = BloomTex.SampleLevel(BloomSampler, uv, 0).rgb;
    float3 c = ACESFilm(max(hdr.rgb + bloom * uParams.y, 0.0) * uParams.x);
    c = pow(c, 1.0 / 2.2);
    // 블룸이 투명 배경(PIP)에도 보이도록 알파를 조금 올린다
    float a = saturate(hdr.a + dot(bloom * uParams.y, float3(0.3, 0.5, 0.2)));
    return float4(c, a);
}
