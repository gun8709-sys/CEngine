// 톤매핑: 선형 HDR + 블룸 → 노출 → ACES 근사(Narkowicz 2015) → 감마 2.2. 알파는 그대로 (PIP 투명 배경)
// uParams.z = 1 이면 톤매핑 없음: 잘라내기 + 정확한 sRGB 변환 (2D 아트 색을 그대로 보이게)
Texture2D<float4> HdrTex       : register(t0, space2);
SamplerState      HdrSampler   : register(s0, space2);
Texture2D<float4> BloomTex     : register(t1, space2);
SamplerState      BloomSampler : register(s1, space2);

cbuffer Post : register(b0, space3)
{
    float4 uParams; // x 노출, y 블룸 세기, z 톤매핑 방식 (0 ACES, 1 없음)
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

float4 main(float2 uv : TEXCOORD0) : SV_Target0
{
    float4 hdr = HdrTex.SampleLevel(HdrSampler, uv, 0);
    float3 bloom = BloomTex.SampleLevel(BloomSampler, uv, 0).rgb;
    float3 lin = max(hdr.rgb + bloom * uParams.y, 0.0) * uParams.x;
    float3 c = uParams.z > 0.5 ? LinearToSrgb(lin) : pow(ACESFilm(lin), 1.0 / 2.2);
    // 블룸이 투명 배경(PIP)에도 보이도록 알파를 조금 올린다
    float a = saturate(hdr.a + dot(bloom * uParams.y, float3(0.3, 0.5, 0.2)));
    return float4(c, a);
}
