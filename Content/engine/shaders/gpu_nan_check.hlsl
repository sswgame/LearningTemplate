#include "binding.hlsli"

/**
 * gpu_nan_check.hlsl — 패스 출력 텍스처의 NaN · Inf 감시(컴퓨트, RenderPassKind::NanCheck). 언리얼 r.CheckNaN 과 같은 선이다.
 *
 * 스레드 하나가 텍셀 하나다. 네 채널 중 하나라도 NaN 이면 슬롯의 NaN 카운터에, NaN 은 없고 무한이 있으면 Inf 카운터에 하나를 더한다(원자 연산).
 * 카운터는 지우지 않는 누적 값이다 — CPU 가 지난번 읽은 값과의 차로 이번 프레임의 수를 구한다(GPUNanCheck). 슬롯은 패스 출력마다 하나이고 슬롯의 이름은 CPU 가 안다.
 *
 * 텍스처는 엔진 텍스처로 읽는다(Bindless::loadEngineTexel — 네이티브는 bindless 번호, 에뮬은 SourceColor 칸).
 *
 * 바인딩 계약: 쓰기 u0 카운터(슬롯마다 uint 둘: [슬롯 * 2] NaN 텍셀 수 · [슬롯 * 2 + 1] Inf 텍셀 수), 루트 상수 아래 블록.
 * C++: GPUNanCheck::scan — dispatchCompute( ceil(너비 / 8), ceil(높이 / 8), 1 ).
 */

SW_ROOT_CONSTANTS_BEGIN
{
    uint g_NanTextureIndex; // 감시할 텍스처의 bindless 번호
    uint g_NanWidth;        // 텍스처 크기(px)
    uint g_NanHeight;
    uint g_NanSlot; // 카운터 슬롯
};
SW_ROOT_CONSTANTS_END

SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_NanCountRW, 0 );

SW_NUMTHREADS( 8, 8, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID )
{
    if ( dispatchThreadID.x >= SW_ROOT( g_NanWidth ) || dispatchThreadID.y >= SW_ROOT( g_NanHeight ) )
        return;
    const float4 texel = Bindless::loadEngineTexel( SW_ROOT( g_NanTextureIndex ), SW_EMU_SLOT_SourceColor, int2( dispatchThreadID.xy ) );
    // 비트 패턴으로 가른다 — FXC 는 /Gis 없이 isnan 을 지우고(X3577), Tint 는 IsNan 을 받지 않는다(WGSL 은 NaN 을 나타내지 못한다). 지수가 모두 1 이고 가수가 0 이 아니면 NaN, 0 이면 무한이다.
    const uint4 magnitude = asuint( texel ) & 0x7FFFFFFFu;
    const bool  bNan      = any( magnitude > 0x7F800000u );
    const bool  bInfOnly  = bNan == false && any( magnitude == 0x7F800000u );
    if ( bNan )
        InterlockedAdd( g_NanCountRW[SW_ROOT( g_NanSlot ) * 2u], 1u );
    if ( bInfOnly )
        InterlockedAdd( g_NanCountRW[SW_ROOT( g_NanSlot ) * 2u + 1u], 1u );
}
