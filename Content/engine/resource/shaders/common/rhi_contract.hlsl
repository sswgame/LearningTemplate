// rhi_contract.hlsl — RHI 계약 검사(C++ RHIContractCheck)의 풀스크린 그리기. 루트 상수의 색 · t11 구조 버퍼의 첫 원소 · 엔진 텍스처 칸(에뮬은 t64)의 텍셀을 더해 쓴다 — 어느 값이 걸렸는지가 픽셀에 남는다.
#define SW_OWN_ROOT_CONSTANTS 1
#include "binding/binding.hlsli"
#include "common/fullscreen.hlsli"

SW_DECLARE_STRUCTURED_BUFFER( float4, g_RHIContractValues, SW_SLOT_PASS_SRV );

#include "shared/common/root_constant_blocks.hlsli"
SW_ROOT_CONSTANTS_BEGIN
{
    RHIContractRootConstants g_Root;
};
SW_ROOT_CONSTANTS_END
// 검사 텍스처에만 쓴다(화면에 쓰지 않는다).
static uint SurfaceRotation::getQuarterTurns()
{
    return 0u;
}

float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    const float4 texel = Bindless::sampleIndexLevelZero( SW_ROOT( g_Root )._textureIndex, SW_EMULATION_SLOT_WaterRipple, float2( 0.5f, 0.5f ) );
    return SW_ROOT( g_Root )._color + g_RHIContractValues[0] + texel;
}
