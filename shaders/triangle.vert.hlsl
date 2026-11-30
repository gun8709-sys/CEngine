// SDL_GPU 바인딩 규칙(HLSL): 정점 셰이더 uniform = b#, space1 / 텍스처·샘플러 = t#/s#, space0
cbuffer Frame : register(b0, space1)
{
    float4x4 uTransform;
};

struct VSIn
{
    float3 pos   : TEXCOORD0;
    float4 color : TEXCOORD1;
};

struct VSOut
{
    float4 color : TEXCOORD0;
    float4 pos   : SV_Position;
};

VSOut main(VSIn i)
{
    VSOut o;
    o.pos = mul(uTransform, float4(i.pos, 1.0));
    o.color = i.color;
    return o;
}
