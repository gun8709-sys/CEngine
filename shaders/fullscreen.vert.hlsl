// 화면 전체를 덮는 삼각형 하나 (정점 버퍼 없이 SV_VertexID 로 생성). uv: 왼쪽 위 (0,0)
struct VSOut
{
    float2 uv  : TEXCOORD0;
    float4 pos : SV_Position;
};

VSOut main(uint id : SV_VertexID)
{
    VSOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv.x * 2.0 - 1.0, 1.0 - o.uv.y * 2.0, 0.0, 1.0);
    return o;
}
