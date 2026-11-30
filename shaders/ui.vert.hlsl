// 게임 UI 정점 셰이더: 화면 픽셀 좌표(왼쪽 위 원점) → 클립 공간
cbuffer Frame : register(b0, space1)
{
    float4 uScreen; // xy = 렌더 타깃 크기(px)
};

struct VSIn
{
    float4 posUv : TEXCOORD0; // xy 픽셀 위치, zw UV
    float4 color : TEXCOORD1;
    float4 rect  : TEXCOORD2; // xy 사각형 중심 기준 위치(px), zw 반폭·반높이(px)
    float2 param : TEXCOORD3; // x 모서리 반경(px), y 모드
};

struct VSOut
{
    float2 uv    : TEXCOORD0;
    float4 color : TEXCOORD1;
    float4 rect  : TEXCOORD2;
    float2 param : TEXCOORD3;
    float4 pos   : SV_Position;
};

VSOut main(VSIn i)
{
    VSOut o;
    float2 ndc = i.posUv.xy / uScreen.xy * 2.0 - 1.0;
    o.pos = float4(ndc.x, -ndc.y, 0.0, 1.0);
    o.uv = i.posUv.zw;
    o.color = i.color;
    o.rect = i.rect;
    o.param = i.param;
    return o;
}
