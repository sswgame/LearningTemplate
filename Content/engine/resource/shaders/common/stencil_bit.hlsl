// stencil_bit.hlsl — 장면 깊이의 스텐실을 색 텍스처로 옮기는 풀스크린 그리기(개발 도구, C++ PassCapture). 스텐실 면을 읽는 뷰는 어느 백엔드에도 없어, 비트마다 그 비트가 선 픽셀만 스텐실 테스트로 골라 값을 더한다.
#define SW_OWN_ROOT_CONSTANTS 1
#include "binding/binding.hlsli"
#include "common/fullscreen.hlsli"

SW_ROOT_CONSTANTS_BEGIN
{
    float g_StencilBitValue; // 비트 값 / 255
};
SW_ROOT_CONSTANTS_END
// 사본 텍스처에만 쓴다(화면에 쓰지 않는다).
static uint SurfaceRotation::getQuarterTurns()
{
    return 0u;
}

// 알파 0 의 프리멀티플라이 블렌드는 더하기다.
float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    return float4( SW_ROOT( g_StencilBitValue ), 0.0f, 0.0f, 0.0f );
}
