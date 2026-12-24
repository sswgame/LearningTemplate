#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"
#include "Dev/Tools/Client/Capture/OverdrawMeasureSubsystem.h"

SW_TEST_FILE_BEGIN( TestOverdrawStatistics )

/** @brief [OverdrawStatisticsTest] 빨강에서 겹을 되세어 평균 · 최대 · 문턱 넘는 비율을 낸다 */
SW_TEST_CASE( OverdrawStatisticsTest, CountsLayersFromRed )
{
    sw::AutomationImage image;
    image._width  = 4;
    image._height = 1;
    // 겹 0 · 1 · 5 · 포화(255 = 12.5 겹)
    image._listRGB = { 0, 0, 0, 20, 10, 3, 102, 51, 15, 255, 128, 38 };

    const sw::OverdrawStatistics statistics = sw::OverdrawStatistics::compute( image, 4 );
    SW_EXPECT_EQUAL( 13u, statistics._maxLayers );
    SW_EXPECT_TRUE( statistics._bSaturated );
    SW_EXPECT_NEAR( 4.75, statistics._averageLayers, 0.001 );
    SW_EXPECT_NEAR( 0.5, statistics._overThresholdFraction, 0.001 );
}

/** @brief [OverdrawStatisticsTest] 빈 그림은 모두 0 이다 */
SW_TEST_CASE( OverdrawStatisticsTest, EmptyImageIsZero )
{
    const sw::OverdrawStatistics statistics = sw::OverdrawStatistics::compute( sw::AutomationImage{}, 4 );
    SW_EXPECT_EQUAL( 0u, statistics._maxLayers );
    SW_EXPECT_FALSE( statistics._bSaturated );
}

SW_TEST_FILE_END()
