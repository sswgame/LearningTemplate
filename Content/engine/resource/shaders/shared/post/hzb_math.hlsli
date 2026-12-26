/**
 * hzb_math.hlsli — HZB 피라미드의 축 하나 스칼라 식(`HZBMath`). 셰이더(hzb.hlsli)와 C++ `HZBLayout`(Engine/Rendering/Renderer/Frame/View/HZBLayout.h)이 **같은 파일**을 컴파일한다(shader_shared.hlsli).
 */

#ifndef SW_ENGINE_HZBMATH_HLSLI
#define SW_ENGINE_HZBMATH_HLSLI

#include "shared/binding/binding_slots.hlsli"
#include "shared/common/shader_shared.hlsli"

SW_SHADER_SHARED_BEGIN

struct HZBMath
{
    static uint computeMipExtent( uint depthExtent, uint mip );                                               ///< 한 축 밉 크기 ceil( 깊이 / 2^(mip+1) ), 최소 1
    static uint toPixel( float uv, uint depthExtent );                                                        ///< 화면 UV 한 축을 깊이 픽셀로(0 ~ 깊이 - 1 로 자른다)
    static uint selectMip( uint firstX, uint firstY, uint lastX, uint lastY, uint footprint, uint mipCount ); ///< 사각형을 한 축 footprint 텍셀 안에 덮는 가장 고운 밉(없으면 mipCount)
};

SW_SHADER_SHARED_DEFINITION uint HZBMath::computeMipExtent( uint depthExtent, uint mip )
{
    const uint shift = mip + 1u;
    return max( ( depthExtent + ( ( 1u << shift ) - 1u ) ) >> shift, 1u );
}

SW_SHADER_SHARED_DEFINITION uint HZBMath::toPixel( float uv, uint depthExtent )
{
    return min( (uint)( saturate( uv ) * (float)depthExtent ), depthExtent - 1u );
}

SW_SHADER_SHARED_DEFINITION uint HZBMath::selectMip( uint firstX, uint firstY, uint lastX, uint lastY, uint footprint, uint mipCount )
{
    // 맞는 밉을 찾아도 고리를 끝까지 돈다 — 한 출구(early return 없음, GL 드라이버 함정 binding.hlsli MorphPool::computeElement).
    uint found = mipCount;
    for ( uint mip = 0u; mip < mipCount; ++mip )
    {
        const uint shift = mip + 1u;
        const uint spanX = ( lastX >> shift ) - ( firstX >> shift ) + 1u;
        const uint spanY = ( lastY >> shift ) - ( firstY >> shift ) + 1u;
        found            = ( found == mipCount && spanX <= footprint && spanY <= footprint ) ? mip : found;
    }
    return found;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_HZBMATH_HLSLI
