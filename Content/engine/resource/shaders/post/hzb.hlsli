/**
 * hzb.hlsli — HZB 피라미드(뷰마다 구조 버퍼 float2 하나: x 최소 깊이 · y 최대 깊이)의 배치 식. 짓는 쪽(hzb_build.hlsl)과 읽는 쪽(gpu_cull.hlsl 의 가림 판정 ·
 * screen_space_reflection.hlsl 의 hi-z trace)이 이 파일 하나를 쓴다.
 *
 * 밉 0 은 깊이 사각형 2 x 2 픽셀마다 하나, 밉 m 의 크기는 ceil( 깊이 / 2^(m+1) )(최소 1)이고 밉은 0 부터 차례로 버퍼에 붙는다. 깊이 픽셀 p 는 밉 m 의 텍셀 p >> (m+1) 에 든다.
 * 버퍼 배치라 밉 시작 원소는 앞 밉들의 합이다(밉 수가 열여섯 안이라 고리 하나로 센다 — 상수로 싣지 않아 C++ 와 맞출 표가 하나 줄어든다).
 * `HZB` 는 축 하나의 식 `HZBMath`(shared/post/hzb_math.hlsli, C++ 와 함께 컴파일)를 두 축에 부른다.
 */

#ifndef SW_ENGINE_HZB_HLSLI
#define SW_ENGINE_HZB_HLSLI

#include "shared/post/hzb_math.hlsli"

struct HZB
{
    static uint2 computeMipSize( uint2 depthSize, uint mip );
    static uint  computeMipOffset( uint2 depthSize, uint mip );
    static uint2 toPixel( float2 uv, uint2 depthSize );
    static uint  selectMip( uint2 firstPixel, uint2 lastPixel, uint footprint, uint mipCount );
};

/** @brief 깊이 사각형 @p depthSize 의 밉 @p mip 크기입니다 — 축마다 `HZBMath::computeMipExtent`. */
static uint2 HZB::computeMipSize( uint2 depthSize, uint mip )
{
    return uint2( HZBMath::computeMipExtent( depthSize.x, mip ), HZBMath::computeMipExtent( depthSize.y, mip ) );
}

/** @brief 밉 @p mip 의 버퍼 안 첫 원소입니다(앞 밉들의 원소 수 합 — C++ `HZBLayout::Mip::_offset`). */
static uint HZB::computeMipOffset( uint2 depthSize, uint mip )
{
    // 고정 상한(16 밉 = 깊이 6 만 5 천 px)으로 풀고 안에서 거른다 — 상수 밉을 넘기는 호출에서 FXC 가 X3557(하는 일 없는 반복을 억지로 푼다)을 낸다.
    static const uint kMaxMipCount = SW_HZB_MAX_MIP_COUNT;
    uint              offset       = 0u;
    [unroll] for ( uint level = 0u; level < kMaxMipCount; ++level )
    {
        const uint2 size = HZB::computeMipSize( depthSize, level );
        offset += level < mip ? size.x * size.y : 0u;
    }
    return offset;
}

/** @brief 화면 UV 를 깊이 픽셀로 옮깁니다 — 축마다 `HZBMath::toPixel`. */
static uint2 HZB::toPixel( float2 uv, uint2 depthSize )
{
    return uint2( HZBMath::toPixel( uv.x, depthSize.x ), HZBMath::toPixel( uv.y, depthSize.y ) );
}

/**
 * @brief 깊이 픽셀 사각형(@p firstPixel ~ @p lastPixel)을 한 축 @p footprint 텍셀 안에 덮는 가장 고운 밉입니다(`HZBMath::selectMip`).
 * @return 맞는 밉이 없으면 @p mipCount — 부르는 쪽은 "보인다" 로 본다.
 */
static uint HZB::selectMip( uint2 firstPixel, uint2 lastPixel, uint footprint, uint mipCount )
{
    return HZBMath::selectMip( firstPixel.x, firstPixel.y, lastPixel.x, lastPixel.y, footprint, mipCount );
}

#endif // SW_ENGINE_HZB_HLSLI
