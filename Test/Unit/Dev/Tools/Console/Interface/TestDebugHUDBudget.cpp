/**
 * @file TestDebugHUDBudget.cpp
 * @brief `DebugHUDRegistrySubsystem` 의 줄 예산과 프레임 · 끊김 기록을 확인합니다.
 */
#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"

SW_TEST_FILE_BEGIN( TestDebugHUDBudget )

using namespace sw;

SW_TEST_CASE( DebugHUDBudgetTest, BudgetComparesFirstNumber )
{
    DebugHUDRegistrySubsystem registry;
    registry.setBudget( "fps", "frame", 16.0f );
    SW_EXPECT_TRUE( registry.isOverBudget( "fps", "frame", "20.00 ms (worst 30)" ) );
    SW_EXPECT_TRUE( registry.isOverBudget( "fps", "Frame", "20" ) );
    SW_EXPECT_FALSE( registry.isOverBudget( "fps", "frame", "15.00 ms" ) );
    SW_EXPECT_FALSE( registry.isOverBudget( "fps", "FPS", "99" ) );
    SW_EXPECT_FALSE( registry.isOverBudget( "fps", "frame", "none" ) );
    registry.clearBudgets();
    SW_EXPECT_FALSE( registry.isOverBudget( "fps", "frame", "20" ) );
}

SW_TEST_CASE( DebugHUDBudgetTest, SlowFramesAreKeptAsHitches )
{
    DebugHUDRegistrySubsystem registry;
    for ( uint32 index = 0; index < DebugHUDRegistrySubsystem::kFrameHistoryCount + 3; ++index )
    {
        registry.recordFrameSeconds( 0.016f );
    }
    registry.recordFrameSeconds( 0.1f );

    float32 arrSecond[DebugHUDRegistrySubsystem::kFrameHistoryCount];
    SW_EXPECT_EQUAL( registry.copyFrameHistory( arrSecond ), DebugHUDRegistrySubsystem::kFrameHistoryCount );
    SW_EXPECT_NEAR( arrSecond[DebugHUDRegistrySubsystem::kFrameHistoryCount - 1], 0.1f, 1e-6f );
    const vector<DebugHUDRegistrySubsystem::FrameHitch> listHitch = registry.getHitches();
    SW_EXPECT_EQUAL( listHitch.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( listHitch[0]._frameNumber, uint64{ DebugHUDRegistrySubsystem::kFrameHistoryCount + 4 } );
}

SW_TEST_FILE_END()
