// 스키닝 메시 정점 셰이더 (FBX 모델). 뼈 4개 가중 합 — 정적 메시는 뼈 0 = 단위 행렬, 가중치 1
// SDL_GPU 바인딩 규칙(HLSL): 정점 스토리지 버퍼 = t#, space0 / 정점 셰이더 uniform = b#, space1
cbuffer Object : register(b0, space1)
{
    float4x4 uMVP;
    float4x4 uModel;
    float4x4 uNormal;
    uint4    uBones;   // x = 뼈 버퍼에서 이 모델의 시작, y = 뼈 개수 (정적 메시는 0번 단위 행렬 1개)
};

// 모든 모델의 뼈 행렬(모델 공간 뼈 행렬 * 역바인드)을 모은 버퍼
StructuredBuffer<float4x4> Bones : register(t0, space0);

float4x4 Bone(uint i)
{
    return Bones[uBones.x + min(i, uBones.y - 1)]; // 범위 밖 인덱스는 마지막 뼈로 자른다
}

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
    float4x4 skin = Bone(i.bones.x) * i.weights.x + Bone(i.bones.y) * i.weights.y +
                    Bone(i.bones.z) * i.weights.z + Bone(i.bones.w) * i.weights.w;
    float4 p = mul(skin, float4(i.pos, 1.0));
    float3 n = mul(skin, float4(i.normal, 0.0)).xyz;
    VSOut o;
    o.pos = mul(uMVP, p);
    o.worldPos = mul(uModel, p).xyz;
    o.normal = mul(uNormal, float4(n, 0.0)).xyz;
    o.uv = i.uv;
    return o;
}
