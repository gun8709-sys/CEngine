// 인스턴싱 정점 셰이더: 같은 도형·같은 텍스처 묶음을 한 번의 드로콜로 그린다.
// 인스턴스 데이터(월드·법선 행렬, 머티리얼 값)는 정점 스토리지 버퍼에서 SV_InstanceID + 묶음 시작 위치로 읽는다.
// (D3D12 의 SV_InstanceID 는 시작 인스턴스를 더하지 않으므로 시작 위치를 유니폼으로 따로 넘긴다)
// SDL_GPU 바인딩(HLSL): 정점 스토리지 버퍼 = t#, space0 / 유니폼 = b#, space1
struct Instance
{
    float4x4 model;
    float4x4 normal;    // 모델 역전치
    float4   baseColor;
    float4   params;    // 금속성, 거칠기, 노멀 세기, 언릿
    float4   emissive;
    float4   uv;        // UV 반복 xy, DirectX 노멀맵, 노멀맵 있음
};
StructuredBuffer<Instance> Instances : register(t0, space0);

cbuffer Frame : register(b0, space1)
{
    float4x4 uViewProj;
    uint4    uOffset;   // x = 이 묶음의 첫 인스턴스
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
    nointerpolation float4 instBaseColor : TEXCOORD3;
    nointerpolation float4 instParams    : TEXCOORD4;
    nointerpolation float4 instEmissive  : TEXCOORD5;
    nointerpolation float4 instUv        : TEXCOORD6;
    float4 pos : SV_Position;
};

VSOut main(VSIn i, uint inst : SV_InstanceID)
{
    Instance d = Instances[uOffset.x + inst];
    VSOut o;
    float4 wp = mul(d.model, float4(i.pos, 1.0));
    o.pos = mul(uViewProj, wp);
    o.worldPos = wp.xyz;
    o.normal = mul(d.normal, float4(i.normal, 0.0)).xyz;
    o.uv = i.uv;
    o.instBaseColor = d.baseColor;
    o.instParams = d.params;
    o.instEmissive = d.emissive;
    o.instUv = d.uv;
    return o;
}
