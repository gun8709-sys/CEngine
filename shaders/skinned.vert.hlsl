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

// 스키닝 법선 = (S3^-1)^T * n. 역행렬 대신 여인자 행렬(행 r0,r1,r2 → cross(r1,r2), cross(r2,r0), cross(r0,r1))을 쓴다.
// 뼈에 비균등 스케일(납작·늘이기 애니메이션)이 있어도 법선이 표면에 수직으로 남는다. 크기는 프래그먼트가 정규화하므로
// 1/det 대신 부호만 곱한다. 가중 합이 거의 특이(det≈0)해 결과가 0 벡터면 기존 방식(행렬 그대로)으로 되돌린다
float3 SkinNormal(float4x4 skin, float3 n)
{
    const float3 r0 = skin[0].xyz, r1 = skin[1].xyz, r2 = skin[2].xyz;
    const float3 c0 = cross(r1, r2), c1 = cross(r2, r0), c2 = cross(r0, r1);
    const float det = dot(r0, c0);
    const float3 m = float3(dot(c0, n), dot(c1, n), dot(c2, n)) * (det < 0.0 ? -1.0 : 1.0);
    return dot(m, m) > 1e-24 ? m : mul((float3x3)skin, n);
}

VSOut main(VSIn i)
{
    float4x4 skin = Bone(i.bones.x) * i.weights.x + Bone(i.bones.y) * i.weights.y +
                    Bone(i.bones.z) * i.weights.z + Bone(i.bones.w) * i.weights.w;
    float4 p = mul(skin, float4(i.pos, 1.0));
    float3 n = normalize(SkinNormal(skin, i.normal)); // 여인자 결과 크기는 배율 제곱에 비례 — 보간이 치우치지 않게 정점에서 한 번 정규화
    VSOut o;
    o.pos = mul(uMVP, p);
    o.worldPos = mul(uModel, p).xyz;
    o.normal = mul(uNormal, float4(n, 0.0)).xyz;
    o.uv = i.uv;
    return o;
}
