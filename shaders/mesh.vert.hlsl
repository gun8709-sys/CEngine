// 기본 도형 메시 정점 셰이더 (PBR 셰이딩용 월드 위치·법선 출력). 그림자 패스에서는 uMVP 만 쓴다
// SDL_GPU 바인딩 규칙(HLSL): 정점 셰이더 uniform = b#, space1
cbuffer Object : register(b0, space1)
{
    float4x4 uMVP;
    float4x4 uModel;
    float4x4 uNormal; // 모델 행렬 역전치 (비균일 스케일 대응)
};

struct VSIn
{
    float3 pos    : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv     : TEXCOORD2;
};

struct VSOut
{
    float3 worldPos : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float2 uv       : TEXCOORD2;
    float4 pos      : SV_Position;
};

VSOut main(VSIn i)
{
    VSOut o;
    o.pos = mul(uMVP, float4(i.pos, 1.0));
    o.worldPos = mul(uModel, float4(i.pos, 1.0)).xyz;
    o.normal = mul(uNormal, float4(i.normal, 0.0)).xyz;
    o.uv = i.uv;
    return o;
}
