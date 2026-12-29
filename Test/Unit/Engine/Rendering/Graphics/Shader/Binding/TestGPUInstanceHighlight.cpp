#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPUInstanceHighlight.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGPUInstanceHighlight )

// GPUInstanceHighlightTest — 강조 칸(색 RGB8 · 방식 3 비트 · 불투명도 5 비트)이 셰이더 instance_data.hlsli 의 읽기(`getHighlightStyle` · `getHighlightOpacity`)와 같은 자리에 담긴다. nogpu.

using namespace sw;

namespace
{
    /** @brief 담긴 불투명도(0~1)입니다(셰이더 `getHighlightOpacity` 와 같은 식). */
    float32 readHighlightOpacity( uint32 packed )
    {
        return static_cast<float32>( packed >> GPUInstanceHighlight::kOpacityShift ) / static_cast<float32>( GPUInstanceHighlight::kOpacityMax );
    }
} // namespace

/** @brief [GPUInstanceHighlightTest] 방식마다 담은 값에서 같은 방식이 나오고, 불투명도는 색 · 방식 칸을 덮지 않는다 */
SW_TEST_CASE( GPUInstanceHighlightTest, StyleAndOpacityRoundTripWithoutTouchingTheColor )
{
    const float3 color{ 1.0f, 0.5f, 0.0f };
    for ( const InstanceHighlightStyle style : { InstanceHighlightStyle::Outline, InstanceHighlightStyle::Sense, InstanceHighlightStyle::OccludedFill, InstanceHighlightStyle::OccludedOutline } )
    {
        const uint32 packed = GPUInstanceHighlight::pack( InstanceHighlight{ style, color, 0.5f } );
        SW_EXPECT_EQUAL( static_cast<uint32>( style ), static_cast<uint32>( GPUInstanceHighlight::getStyle( packed ) ) );
        SW_EXPECT_NEAR( 0.5f, readHighlightOpacity( packed ), 0.5f / static_cast<float32>( GPUInstanceHighlight::kOpacityMax ) );
        SW_EXPECT_EQUAL( 0xFFu, packed & 0xFFu );        // r
        SW_EXPECT_EQUAL( 0u, ( packed >> 16 ) & 0xFFu ); // b
    }
}

/** @brief [GPUInstanceHighlightTest] 불투명도는 0~1 로 자르고(NaN 은 0), 기본값은 불투명이며, 방식이 None 이면 칸 전체가 0 이다 */
SW_TEST_CASE( GPUInstanceHighlightTest, OpacityClampsAndNoneIsZero )
{
    const float3 white{ 1.0f, 1.0f, 1.0f };
    SW_EXPECT_NEAR( 1.0f, readHighlightOpacity( GPUInstanceHighlight::pack( InstanceHighlight{ InstanceHighlightStyle::OccludedFill, white } ) ), 0.0f );
    SW_EXPECT_NEAR( 1.0f, readHighlightOpacity( GPUInstanceHighlight::pack( InstanceHighlight{ InstanceHighlightStyle::OccludedFill, white, 4.0f } ) ), 0.0f );
    SW_EXPECT_NEAR( 0.0f, readHighlightOpacity( GPUInstanceHighlight::pack( InstanceHighlight{ InstanceHighlightStyle::OccludedFill, white, -1.0f } ) ), 0.0f );
    SW_EXPECT_NEAR( 0.0f, readHighlightOpacity( GPUInstanceHighlight::pack( InstanceHighlight{ InstanceHighlightStyle::OccludedFill, white, std::numeric_limits<float32>::quiet_NaN() } ) ), 0.0f );
    SW_EXPECT_EQUAL( 0u, GPUInstanceHighlight::pack( InstanceHighlight{ InstanceHighlightStyle::None, white, 1.0f } ) );

    InstanceHighlight highlight{ InstanceHighlightStyle::OccludedOutline, white };
    highlight._opacity = 0.25f;
    SW_EXPECT_NEAR( 0.25f, readHighlightOpacity( GPUInstanceHighlight::pack( highlight ) ), 0.5f / static_cast<float32>( GPUInstanceHighlight::kOpacityMax ) );
    const InstanceHighlight opaque{ InstanceHighlightStyle::OccludedOutline, white };
    SW_EXPECT_TRUE( highlight != opaque ); // 불투명도만 달라도 다시 올린다
}

SW_TEST_FILE_END()
