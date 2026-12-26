/**
 * hzb_occlusion.hlsli — 월드 상자를 HZB 에 견주는 가림 판정. 인스턴스 컬링(gpu_cull.hlsl)과 메시렛 컬링(meshlet_cull.hlsl)이 같은 함수를 쓴다.
 *
 * include 앞에 HZB 피라미드 버퍼를 `g_HZB`(float2 구조 버퍼, hzb.hlsli 배치)로 선언한다. 리소스를 함수 인자로 넘기는 것은 백엔드 변환마다 달라 전역 이름으로 받는다.
 * 상자를 HZB 의 깊이를 그린 뷰-투영(@p viewProj)으로 옮겨 화면 사각형과 가장 가까운 깊이를 구하고, 사각형이 한 축 발자국 텍셀(control.w) 안에 드는 가장 고운 밉에서
 * 덮는 텍셀의 최대 깊이보다 멀면 가려졌다(언리얼 HZB 가림과 같다). 모서리 하나라도 카메라 뒤 · 가까운 평면 앞이면, 사각형이 화면 밖이면 판정하지 않는다(보인다).
 * 상자 → 사각형 · 밉 고르기는 C++ HZBScreenRect::projectBox · HZBLayout::selectMip 과 같은 식이다(단위 테스트 HZBPyramidTest).
 */

#ifndef SW_ENGINE_HZB_OCCLUSION_HLSLI
#define SW_ENGINE_HZB_OCCLUSION_HLSLI

#include "post/hzb.hlsli"
#include "shared/binding/binding_slots.hlsli"

/**
 * @brief 월드 상자(중심 @p center, 반 크기 @p extent)가 HZB 깊이 뒤에 숨었으면 true 입니다.
 * @param control xy 깊이 크기, z 밉 수, w 판정 발자국(0 이면 판정하지 않는다)
 * @param depthBias 가려졌다고 보는 깊이 여유
 */
bool isBoxHiddenByHZB( float4x4 viewProj, uint4 control, float depthBias, float3 center, float3 extent )
{
    const uint footprint = control.w;
    if ( footprint == 0u )
        return false;
    float2 minUv    = float2( 1.0f, 1.0f );
    float2 maxUv    = float2( 0.0f, 0.0f );
    float  minDepth = 1.0f;
    SW_UNROLL for ( uint corner = 0u; corner < 8u; ++corner )
    {
        const float3 offset = float3( ( corner & 1u ) != 0u ? extent.x : -extent.x, ( corner & 2u ) != 0u ? extent.y : -extent.y, ( corner & 4u ) != 0u ? extent.z : -extent.z );
        const float4 clip   = mul( float4( center + offset, 1.0f ), viewProj );
        if ( clip.w <= SW_OCCLUSION_MIN_CLIP_W )
            return false;
        const float3 ndc = clip.xyz / clip.w;
        const float2 uv  = ndc.xy * float2( 0.5f, -0.5f ) + 0.5f;
        minUv            = min( minUv, uv );
        maxUv            = max( maxUv, uv );
        minDepth         = min( minDepth, ndc.z );
    }
    // 가까운 평면을 걸치거나 HZB 화면 밖이면 그 깊이가 자리를 모른다.
    const bool bOutsideHZB = minDepth <= 0.0f || maxUv.x <= 0.0f || maxUv.y <= 0.0f || minUv.x >= 1.0f || minUv.y >= 1.0f;
    if ( bOutsideHZB )
        return false;
    // 사각형이 한 축 발자국 텍셀 안에 드는 가장 고운 밉에서 덮는 텍셀의 최대 깊이를 모은다(발자국 상한이 넷이라 최대 4 x 4 번 읽는다).
    const uint2 depthSize  = control.xy;
    const uint  mipCount   = control.z;
    const uint2 firstPixel = HZB::toPixel( minUv, depthSize );
    const uint2 lastPixel  = HZB::toPixel( maxUv, depthSize );
    const uint  mip        = HZB::selectMip( firstPixel, lastPixel, footprint, mipCount );
    if ( mip >= mipCount )
        return false;
    const uint  shift      = mip + 1u;
    const uint2 size       = HZB::computeMipSize( depthSize, mip );
    const uint  offset     = HZB::computeMipOffset( depthSize, mip );
    const uint2 firstTexel = min( firstPixel >> shift, size - uint2( 1u, 1u ) );
    const uint2 lastTexel  = min( lastPixel >> shift, size - uint2( 1u, 1u ) );
    float       maxDepth   = 0.0f;
    for ( uint texelY = firstTexel.y; texelY <= lastTexel.y; ++texelY )
    {
        for ( uint texelX = firstTexel.x; texelX <= lastTexel.x; ++texelX )
        {
            maxDepth = max( maxDepth, g_HZB[offset + texelY * size.x + texelX].y );
        }
    }
    return minDepth > maxDepth + depthBias;
}

#endif // SW_ENGINE_HZB_OCCLUSION_HLSLI
