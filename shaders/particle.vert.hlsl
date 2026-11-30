// 파티클 빌보드 정점 셰이더 (CPU 가 카메라를 향한 사각형을 만들어 보낸다)
cbuffer Frame : register(b0, space1)
{
    float4x4 uViewProj;
};

struct VSIn
{
    float3 pos   : TEXCOORD0;
    float2 uv    : TEXCOORD1;
    float4 color : TEXCOORD2;
};

struct VSOut
{
    float2 uv    : TEXCOORD0;
    float4 color : TEXCOORD1;
    float4 pos   : SV_Position;
};

VSOut main(VSIn i)
{
    VSOut o;
    o.pos = mul(uViewProj, float4(i.pos, 1.0));
    o.uv = i.uv;
    o.color = i.color;
    return o;
}
