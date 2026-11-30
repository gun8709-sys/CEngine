// 파티클 픽셀 셰이더: 텍스처 없이 부드러운 원형 (가장자리로 갈수록 투명)
struct PSIn
{
    float2 uv    : TEXCOORD0;
    float4 color : TEXCOORD1;
};

float4 main(PSIn i) : SV_Target0
{
    float d = length(i.uv * 2.0 - 1.0);
    float a = saturate(1.0 - d);
    a = a * a * (3.0 - 2.0 * a);
    return float4(i.color.rgb, i.color.a * a);
}
