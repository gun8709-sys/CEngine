// 2D 스프라이트 픽셀 셰이더 (조명 없음). 정점 셰이더는 particle.vert 를 같이 쓴다 (위치·UV·색).
// 텍스처가 sRGB 면 하드웨어가 선형으로 풀어 주고, 정점 색도 CPU 에서 선형으로 바꿔 보낸다 → HDR 타깃에 선형으로 쓴다
Texture2D<float4> Tex  : register(t0, space2);
SamplerState      Samp : register(s0, space2);

struct PSIn
{
    float2 uv    : TEXCOORD0;
    float4 color : TEXCOORD1;
};

float4 main(PSIn i) : SV_Target0
{
    float4 c = Tex.Sample(Samp, i.uv) * i.color;
    if (c.a <= 0.002) discard; // 완전 투명 픽셀은 버린다 (가장자리 테두리·불필요한 합성 방지)
    return c;
}
