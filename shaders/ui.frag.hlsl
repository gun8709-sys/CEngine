// 게임 UI 픽셀 셰이더. 출력은 톤매핑이 끝난 화면(감마 공간)이라 색을 그대로 쓴다.
// 모드: 0 단색·선형 텍스처, 1 글자(아틀라스 R = 덮임), 2 sRGB 텍스처(하드웨어가 선형으로 풀어 준 것을 다시 감마로)
// 둥근 모서리: 사각형 SDF (Inigo Quilez, "2D distance functions") 로 가장자리 1px 부드럽게
Texture2D<float4> Tex  : register(t0, space2);
SamplerState      Samp : register(s0, space2);

struct PSIn
{
    float2 uv    : TEXCOORD0;
    float4 color : TEXCOORD1;
    float4 rect  : TEXCOORD2;
    float2 param : TEXCOORD3;
};

float4 main(PSIn i) : SV_Target0
{
    float4 t = Tex.Sample(Samp, i.uv);
    float4 c = i.color;
    int mode = (int)(i.param.y + 0.5);
    if (mode == 1) c.a *= t.r;
    else if (mode == 2) c *= float4(pow(saturate(t.rgb), 1.0 / 2.2), t.a);
    else c *= t;
    float r = min(i.param.x, min(i.rect.z, i.rect.w));
    if (r > 0.0) {
        float2 q = abs(i.rect.xy) - (i.rect.zw - r);
        float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
        c.a *= saturate(0.5 - d);
    }
    return c;
}
