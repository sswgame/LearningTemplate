#include "pch.h"

#include "Game/Samples/Hub/Client/Dev/StressTestPrefabField.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStressTestGridLayout )

using namespace sw;

// 열을 안 주면(0) · 개수보다 많이 주면 한 줄이다 - 원점을 가운데로 X 에 펼치고 깊이는 0 이다(카메라가 정면에서 본다).
SW_TEST_CASE( StressTestGridLayoutTest, OneRowIsCenteredAndFlat )
{
    for ( const uint32 columns : { 0u, 9u } )
    {
        const StressTestGridLayout layout = StressTestGridLayout::make( 5, columns, 2.0f );
        SW_EXPECT_EQUAL( 5u, layout._columns );
        SW_EXPECT_NEAR( -4.0f, layout.computePosition( 0 )._x, 0.001f );
        SW_EXPECT_NEAR( 4.0f, layout.computePosition( 4 )._x, 0.001f );
        SW_EXPECT_NEAR( 0.0f, layout.computeDepth(), 0.001f );
        SW_EXPECT_NEAR( 5.0f, layout.computeHalfExtent( 1.0f ), 0.001f );
    }
}

// 격자는 열을 채우고 다음 행을 +Z 로 민다 - 깊이는 마지막 개체가 선 행까지다(꽉 찬 행 뒤에 빈 행을 세면 카메라가 먼 데를 본다).
SW_TEST_CASE( StressTestGridLayoutTest, RowsRecedeAndDepthReachesTheLastObject )
{
    const StressTestGridLayout full = StressTestGridLayout::make( 12, 4, 3.0f );
    SW_EXPECT_NEAR( 6.0f, full.computeDepth(), 0.001f );
    SW_EXPECT_NEAR( full.computeDepth(), full.computePosition( 11 )._z, 0.001f );
    SW_EXPECT_NEAR( full.computePosition( 0 )._x, full.computePosition( 4 )._x, 0.001f );
    const StressTestGridLayout partial = StressTestGridLayout::make( 13, 4, 3.0f );
    SW_EXPECT_NEAR( 9.0f, partial.computeDepth(), 0.001f );
}

// 하나 · 0 개도 나눗셈에 걸리지 않고, 반폭은 하한을 지킨다.
SW_TEST_CASE( StressTestGridLayoutTest, SmallCountsKeepTheMinimumExtent )
{
    for ( const uint32 count : { 0u, 1u } )
    {
        const StressTestGridLayout layout = StressTestGridLayout::make( count, 0, 2.0f );
        SW_EXPECT_NEAR( 0.0f, layout.computePosition( 0 )._x, 0.001f );
        SW_EXPECT_NEAR( 0.0f, layout.computeDepth(), 0.001f );
        SW_EXPECT_NEAR( 6.0f, layout.computeHalfExtent( 6.0f ), 0.001f );
    }
}

SW_TEST_FILE_END()
