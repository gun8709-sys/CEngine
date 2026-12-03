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
    // 투명 배경(PIP·낚시 오버레이) 위에 알파 합성된 픽셀은 rgb 에 알파가 이미 곱해져 있다 (선형 c·a).
    // 곡선(sRGB·ACES)은 곱해지기 전 색에 걸고 다시 알파를 곱해야 바탕화면 합성(out = rgb + 바탕·(1-a))과 맞는다.
    // 불투명(a=1)과 완전 투명(a=0, 블룸만) 픽셀은 예전과 같은 값이다
    const float a0 = saturate(hdr.a);
    const float3 straight = a0 > 1e-4 ? hdr.rgb / a0 : hdr.rgb;
    const float3 lin = max(straight + bloom * uParams.y, 0.0) * uParams.x;
    const float3 bloomLin = max(bloom * uParams.y, 0.0) * uParams.x;
    const float3 cSurf = uParams.z > 0.5 ? LinearToSrgb(lin) : pow(ACESFilm(lin), 1.0 / 2.2);
    const float3 cBloom = uParams.z > 0.5 ? LinearToSrgb(bloomLin) : pow(ACESFilm(bloomLin), 1.0 / 2.2);
    float3 c = cSurf * a0 + cBloom * (1.0 - a0);
    // 블룸이 투명 배경(PIP)에도 보이도록 알파를 조금 올린다
    float a = saturate(hdr.a + dot(bloom * uParams.y, float3(0.3, 0.5, 0.2)));
    return float4(c, a);
}
