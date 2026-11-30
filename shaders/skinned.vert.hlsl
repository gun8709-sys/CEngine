// 스키닝 메시 정점 셰이더 (FBX 모델). 뼈 4개 가중 합 — 정적 메시는 뼈 0 = 단위 행렬, 가중치 1
// SDL_GPU 바인딩 규칙(HLSL): 정점 셰이더 uniform = b#, space1
cbuffer Object : register(b0, space1)
{
    float4x4 uMVP;
    float4x4 uModel;
    float4x4 uNormal;
};

cbuffer Bones : register(b1, space1)
{
    float4x4 uBones[128]; // 모델 공간 뼈 행렬 * 역바인드
};

struct VSIn
{
    float3 pos     : TEXCOORD0;
    float3 normal  : TEXCOORD1;
    float2 uv      : TEXCOORD2;
    uint4  bones   : TEXCOORD3;
    float4 weights : TEXCOORD4;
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
    float4x4 skin = uBones[i.bones.x] * i.weights.x + uBones[i.bones.y] * i.weights.y +
                    uBones[i.bones.z] * i.weights.z + uBones[i.bones.w] * i.weights.w;
    float4 p = mul(skin, float4(i.pos, 1.0));
    float3 n = mul(skin, float4(i.normal, 0.0)).xyz;
    VSOut o;
    o.pos = mul(uMVP, p);
    o.worldPos = mul(uModel, p).xyz;
    o.normal = mul(uNormal, float4(n, 0.0)).xyz;
    o.uv = i.uv;
    return o;
}
