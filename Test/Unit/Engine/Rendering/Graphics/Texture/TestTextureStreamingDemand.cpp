// TextureStreamingDemandTest — 씬 스트리밍 (라) 우선순위 공유: 텍스처 요구는 큰 화면 크기와 급한 스트리밍 우선순위를 남긴다. 우선순위는 셀 읽기와 같은 값 그대로 IO 우선순위다.
#include "pch.h"

#include "Core/Base/AsyncLoadState.h"

#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTextureStreamingDemand )

using namespace sw;

/** @brief [TextureStreamingDemandTest] 합치면 화면 크기는 큰 값, 우선순위는 급한 값이 남는다 — 둘은 따로 고른다 */
SW_TEST_CASE( TextureStreamingDemandTest, MergeKeepsLargestSizeAndMostUrgentPriority )
{
    TextureStreamingDemand demand{ 0.25f, Priority::Normal };
    demand.merge( TextureStreamingDemand{ 0.1f, Priority::High } );
    SW_EXPECT_EQUAL( 0.25f, demand._screenSize );
    SW_EXPECT_TRUE( demand._priority == Priority::High );
    demand.merge( TextureStreamingDemand{ 0.5f, Priority::Lowest } );
    SW_EXPECT_EQUAL( 0.5f, demand._screenSize );
    SW_EXPECT_TRUE( demand._priority == Priority::High );
}

/** @brief [TextureStreamingDemandTest] 몫은 올림 나누기라 네 프레임에 한 바퀴를 돌고, 상한을 넘지 않는다. 첫 바퀴는 상한까지 잰다 */
SW_TEST_CASE( TextureStreamingDemandTest, SliceCountFinishesRoundInFourFramesUpToTheCap )
{
    constexpr uint32 kCap = TextureStreamingDemand::kMaxPrimitivesPerFrame;
    SW_EXPECT_EQUAL( 0u, TextureStreamingDemand::computeSliceCount( 0, false ) );
    SW_EXPECT_EQUAL( 1u, TextureStreamingDemand::computeSliceCount( 1, false ) );
    SW_EXPECT_EQUAL( 1u, TextureStreamingDemand::computeSliceCount( 4, false ) );
    SW_EXPECT_EQUAL( 2u, TextureStreamingDemand::computeSliceCount( 5, false ) );
    SW_EXPECT_EQUAL( kCap, TextureStreamingDemand::computeSliceCount( kCap * 4, false ) );
    SW_EXPECT_EQUAL( kCap, TextureStreamingDemand::computeSliceCount( kCap * 4 + 1, false ) );
    SW_EXPECT_EQUAL( 5u, TextureStreamingDemand::computeSliceCount( 5, true ) );
    SW_EXPECT_EQUAL( kCap, TextureStreamingDemand::computeSliceCount( kCap + 1, true ) );
}

SW_TEST_FILE_END()
