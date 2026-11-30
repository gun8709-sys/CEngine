// SDL_GPU 바인딩 규칙(HLSL): 픽셀 셰이더 텍스처·샘플러 = t#/s#, space2 / uniform = b#, space3
float4 main(float4 color : TEXCOORD0) : SV_Target0
{
    return color;
}
