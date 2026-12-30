// TextureStreamingDemandTest — 씬 스트리밍 (라) 우선순위 공유: 텍스처 요구는 큰 화면 크기와 급한 스트리밍 우선순위를 남긴다. 우선순위는 셀 읽기와 같은 값 그대로 IO 우선순위다.
#include "pch.h"

#include "Core/Base/AsyncLoadState.h"

#include "Engine/Rendering/Graphics/Texture/TextureStreamingPolicy.h"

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

/**
 * @brief [TextureStreamingDemandTest] 나눠 재는 바퀴에서 올라가는 요구는 잰 프레임에 알리고, 내려가는 요구는 바퀴 끝에 반영한다
 * @details 칸 8 개, 프레임당 2 칸. 0번 칸을 잰 직후 보이게 되면 네 번째 몫에서 알려야 한다. 변이: 바퀴 끝에만 알리면 일곱 번째다.
 */
SW_TEST_CASE( TextureStreamingDemandTest, RoundPublishesRaisedDemandWhenMeasuredAndLoweredDemandAtRoundEnd )
{
    TextureStreamingRound round;
    bool                  bVisible = false; // 0번 칸의 메시가 보이는가
    const auto            runFrame = [&round, &bVisible]( bool bFinishEachFrame )
    {
        const TextureStreamingRound::Slice slice = round.beginSlice( 8, bFinishEachFrame );
        if ( slice._begin == 0 && bVisible )
            round.record( "wall", TextureStreamingDemand{ 0.5f, Priority::Normal } );
        round.endSlice();
        const auto it = round._mapPublished.find( "wall" );
        return it != round._mapPublished.end() ? it->second._screenSize : 0.0f;
    };

    SW_EXPECT_EQUAL( 0.0f, runFrame( false ) ); // 첫 바퀴 — 한 번에 잰다
    SW_EXPECT_EQUAL( 0.0f, runFrame( false ) ); // 0 · 1번 칸을 쟀다
    bVisible = true;
    for ( uint32 frame = 0; frame < 3; ++frame )
    {
        SW_EXPECT_EQUAL( 0.0f, runFrame( false ) ); // 2 ~ 7번 칸
    }
    SW_EXPECT_EQUAL( 0.5f, runFrame( false ) ); // 0번 칸을 다시 잰 프레임

    bVisible = false;
    for ( uint32 frame = 0; frame < 6; ++frame )
    {
        SW_EXPECT_EQUAL( 0.5f, runFrame( false ) );
    }
    SW_EXPECT_EQUAL( 0.0f, runFrame( false ) ); // 안 보이는 것으로 잰 바퀴가 끝났다

    bVisible = true; // 결정적 실행은 다음 프레임에 전부 잰다
    SW_EXPECT_EQUAL( 0.5f, runFrame( true ) );
    bVisible = false;
    SW_EXPECT_EQUAL( 0.0f, runFrame( true ) );
}

/** @brief [TextureStreamingDemandTest] 뷰 컷의 `restart` 는 도는 바퀴를 버리고 다음 몫에서 모든 칸을 잰다. 알리는 요구는 남는다 */
SW_TEST_CASE( TextureStreamingDemandTest, RestartMeasuresEveryCellInTheNextSlice )
{
    TextureStreamingRound round;
    (void)round.beginSlice( 8, false ); // 첫 바퀴
    round.record( "wall", TextureStreamingDemand{ 0.5f, Priority::Normal } );
    round.endSlice();
    SW_EXPECT_EQUAL( 2u, round.beginSlice( 8, false )._count ); // 나눠 도는 중
    round.endSlice();

    round.restart();
    const TextureStreamingRound::Slice slice = round.beginSlice( 8, false );
    SW_EXPECT_EQUAL( 0u, slice._begin );
    SW_EXPECT_EQUAL( 8u, slice._count );
    SW_EXPECT_TRUE( ContainerUtil::contains( round._mapPublished, "wall" ) );
}

SW_TEST_FILE_END()
