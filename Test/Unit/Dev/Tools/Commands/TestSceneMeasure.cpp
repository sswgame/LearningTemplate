/**
 * @file TestSceneMeasure.cpp
 * @brief `SceneMeasure`(거리 · 각)와 디버그 통계 CSV · 예산 판정을 확인합니다.
 */
#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Commands/SceneMeasure.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"

SW_TEST_FILE_BEGIN( TestSceneMeasure )

SW_TEST_CASE( SceneMeasure, BetweenGivesDistanceAndAngles )
{
    const SceneMeasure measure = SceneMeasure::between( float3( 0.0f, 0.0f, 0.0f ), float3( 3.0f, 0.0f, 4.0f ) );
    SW_EXPECT_NEAR( measure._distance, 5.0f, 1e-4f );
    SW_EXPECT_NEAR( measure._horizontalDistance, 5.0f, 1e-4f );
    SW_EXPECT_NEAR( measure._pitchDegrees, 0.0f, 1e-3f );
    SW_EXPECT_NEAR( measure._headingDegrees, 36.8699f, 1e-2f );
}

SW_TEST_CASE( SceneMeasure, ViewAngle )
{
    const float3 eye( 0.0f, 0.0f, 0.0f );
    const float3 forward( 0.0f, 0.0f, 1.0f );
    SW_EXPECT_NEAR( SceneMeasure::computeViewAngleDegrees( eye, forward, float3( 0.0f, 0.0f, 9.0f ) ), 0.0f, 1e-2f );
    SW_EXPECT_NEAR( SceneMeasure::computeViewAngleDegrees( eye, forward, float3( 2.0f, 0.0f, 0.0f ) ), 90.0f, 1e-2f );
    SW_EXPECT_NEAR( SceneMeasure::computeViewAngleDegrees( eye, forward, eye ), 180.0f, 1e-2f );
}

SW_TEST_CASE( DebugStats, FilterAndFileName )
{
    SW_EXPECT_TRUE( DebugHUDSectionLines::matchesFilter( "sublevels total", "" ) );
    SW_EXPECT_TRUE( DebugHUDSectionLines::matchesFilter( "sublevels total", "LEVEL" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLines::matchesFilter( "objects", "level" ) );
    SW_EXPECT_TRUE( DebugHUDSectionLines::isPlainFileName( "levels.csv" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLines::isPlainFileName( "../levels.csv" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLines::isPlainFileName( "a/b.csv" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLines::isPlainFileName( "C:x.csv" ) );
}

SW_TEST_CASE( DebugStats, BudgetComparesFirstNumber )
{
    DebugHUDRegistrySubsystem registry;
    registry.setBudget( "fps", "frame", 16.0f );
    SW_EXPECT_TRUE( registry.isOverBudget( "fps", "frame", "20.00 ms (worst 30)" ) );
    SW_EXPECT_FALSE( registry.isOverBudget( "fps", "frame", "15.00 ms" ) );
    SW_EXPECT_FALSE( registry.isOverBudget( "fps", "FPS", "99" ) );
    SW_EXPECT_FALSE( registry.isOverBudget( "fps", "frame", "none" ) );
    registry.clearBudgets();
    SW_EXPECT_FALSE( registry.isOverBudget( "fps", "frame", "20" ) );
}

SW_TEST_FILE_END()
