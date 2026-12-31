// FogOfWarTest — 팀 시야를 다시 칠하기: 원 · 격자 밖 자르기 · 지난 시야의 탐험 표시, 그리고 워커로 나눈 판이 한 스레드 판과 같다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/FogOfWar.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"

SW_TEST_FILE_BEGIN( TestFogOfWar )

using namespace sw;

/** @brief [FogOfWarTest] 원 안만 보이고, 원이 옮겨 가면 지난 자리는 본 적 있는 칸으로 남으며, 다른 팀 칸은 그대로다 */
SW_TEST_CASE( FogOfWarTest, RepaintLowersTheOldSightAndPaintsTheNew )
{
    FogOfWar fog;
    fog.reset( 8, 8 );
    fog.ensureTeamCount( 2 );
    fog.repaint( { FogOfWar::Sight{ int2{ 0, 0 }, 2.0f, 1 } } ); // 모서리라 원의 일부는 격자 밖이다
    SW_EXPECT_TRUE( fog.get( 1, int2{ 0, 0 } ) == FogVisibility::Visible );
    SW_EXPECT_TRUE( fog.get( 1, int2{ 2, 0 } ) == FogVisibility::Visible );
    SW_EXPECT_TRUE( fog.get( 1, int2{ 2, 2 } ) == FogVisibility::Unexplored ); // 사각형 안이지만 원 밖
    SW_EXPECT_TRUE( fog.get( 0, int2{ 0, 0 } ) == FogVisibility::Unexplored );

    fog.repaint( { FogOfWar::Sight{ int2{ 7, 7 }, 1.0f, 1 } } );
    SW_EXPECT_TRUE( fog.get( 1, int2{ 0, 0 } ) == FogVisibility::Explored );
    SW_EXPECT_TRUE( fog.get( 1, int2{ 7, 6 } ) == FogVisibility::Visible );
    SW_EXPECT_TRUE( fog.get( 0, int2{ 7, 7 } ) == FogVisibility::Unexplored );
}

/** @brief [FogOfWarTest] 팀 셋의 겹친 시야원은 한 스레드로 돌든 워커로 나누든 상태 바이트가 같다 */
SW_TEST_CASE( FogOfWarTest, WorkersGiveTheSameStateBytes )
{
    constexpr int32 kSize = 40;
    FogOfWar        serial;
    FogOfWar        worker;
    for ( FogOfWar* pFog : { &serial, &worker } )
    {
        pFog->reset( kSize, kSize );
        pFog->ensureTeamCount( 3 );
    }
    for ( int32 round = 0; round < 4; ++round )
    {
        vector<FogOfWar::Sight> listSight;
        for ( int32 index = 0; index < 30; ++index )
        {
            listSight.push_back( FogOfWar::Sight{ int2{ ( index * 7 + round * 5 ) % kSize, ( index * 11 + round * 3 ) % kSize }, 1.5f + static_cast<float32>( index % 5 ), index % 3 } );
        }
        serial.repaint( listSight );
        {
            const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runOnWorkers };
            worker.repaint( listSight );
        }
        SW_REQUIRE_TRUE( StateBytesTestUtil::hasSameState( serial, worker ) );
    }
}

SW_TEST_FILE_END()
