/**
 * @file TestSceneMeasure.cpp
 * @brief `SceneMeasure`(거리 · 각)를 확인합니다.
 */
#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "Dev/Tools/Commands/SceneMeasure.h"

SW_TEST_FILE_BEGIN( TestSceneMeasure )

using namespace sw;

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

SW_TEST_CASE( SceneMeasure, FreeMoveFollowsViewAxes )
{
    const float3 ahead = SceneMeasure::computeFreeMove( float3( 0.0f, 0.0f, 1.0f ), float3( 1.0f, 1.0f, 1.0f ), 2.0f );
    SW_EXPECT_NEAR( ahead._x, 2.0f, 1e-4f );
    SW_EXPECT_NEAR( ahead._y, 2.0f, 1e-4f );
    SW_EXPECT_NEAR( ahead._z, 2.0f, 1e-4f );
    const float3 turned = SceneMeasure::computeFreeMove( float3( 1.0f, 0.0f, 0.0f ), float3( 1.0f, 0.0f, 0.0f ), 3.0f );
    SW_EXPECT_NEAR( turned._x, 0.0f, 1e-4f );
    SW_EXPECT_NEAR( turned._z, -3.0f, 1e-4f );
}

SW_TEST_FILE_END()
