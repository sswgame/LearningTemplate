/**
 * @file TestAutomationImageBench.cpp
 * @brief 시나리오 사진 한 장의 판정 비용입니다 — 1920×1080 · 3840×2160 의 PPM 읽기 · 골든 크기로 줄이기 · 골든 비교, 줄이지 않은 두 장의 비교.
 *        시간 문턱은 두지 않고 값을 로그(`AutomationImageBenchTest.*`)로 남긴다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=AutomationImageBenchTest.*` 5 번, 줄마다 중앙값.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Automation/Runner/AutomationTestImage.h"

SW_TEST_FILE_BEGIN( TestAutomationImageBench )

using namespace sw;

namespace
{
    struct AutomationImageBenchInternal
    {
        static constexpr AutomationImageThreshold kMeasure{ 12, 96 }; ///< 정책 데이터의 기본(`Config/Dev/DevConfig.json:_goldenImage`)과 같은 값

        /**
         * @brief @p width × @p height 사진을 파일에서 읽어 줄이고 견주는 시간을 로그로 남깁니다. 오른쪽 아래 1/4 이 깊게 다른 그림과 견줘 덩어리 찾기까지 돈다.
         * @return 모두 읽고 견줬고 깊은 덩어리를 찾았으면 true 입니다.
         */
        static bool measureImage( uint32 width, uint32 height )
        {
            AutomationImage actual = test::AutomationTestImage::makeFilled( width, height, 0 );
            for ( size_t byteIndex = 0; byteIndex < actual._listRGB.size(); ++byteIndex )
            {
                actual._listRGB[byteIndex] = static_cast<uint8>( byteIndex % 64 );
            }
            AutomationImage changed = actual;
            for ( uint32 y = height / 2; y < height; ++y )
            {
                for ( size_t byteIndex = ( static_cast<size_t>( y ) * width + width / 2 ) * 3; byteIndex < ( static_cast<size_t>( y ) + 1 ) * width * 3; ++byteIndex )
                {
                    changed._listRGB[byteIndex] = 255;
                }
            }
            StringBuilder<constant::buffer::kMax64> fileName;
            fileName.appendFormat( "bench_%#x%#.ppm", width, height );
            const AbsolutePath path = test::TestRunner::makeScratchPath( fileName.view() );
            vector<uint8>      listByte;
            AutomationImage::encodePpm( actual, listByte );
            if ( FileUtil::writeFile( path, listByte ).has_value() == false )
                return false;
            const expected<AutomationImage> golden = AutomationImage::reduce( changed, AutomationImageRegion{}, AutomationImage::kGoldenMaxWidth );

            const Stopwatch                 loadWatch;
            const expected<AutomationImage> loaded     = AutomationImage::loadPpm( path );
            const int64                     loadMicros = loadWatch.getElapsed().toMicroseconds();
            if ( loaded.has_value() == false || golden.has_value() == false )
                return false;
            const Stopwatch                 reduceWatch;
            const expected<AutomationImage> reduced      = AutomationImage::reduce( *loaded, AutomationImageRegion{}, AutomationImage::kGoldenMaxWidth );
            const int64                     reduceMicros = reduceWatch.getElapsed().toMicroseconds();
            if ( reduced.has_value() == false )
                return false;
            const Stopwatch                           goldenWatch;
            const expected<AutomationImageDifference> goldenDifference = AutomationImage::compare( *reduced, *golden, kMeasure );
            const int64                               goldenMicros     = goldenWatch.getElapsed().toMicroseconds();
            const Stopwatch                           fullWatch;
            const expected<AutomationImageDifference> fullDifference = AutomationImage::compare( *loaded, changed, kMeasure );
            SW_LOG_INFO_ID( "AutomationImageBenchTest.GoldenCheckCost", "%#x%#: load %# us / reduce %# us / golden compare %# us / full size compare %# us", width, height, loadMicros, reduceMicros,
                            goldenMicros, fullWatch.getElapsed().toMicroseconds() );
            return goldenDifference.has_value() && fullDifference.has_value() && fullDifference->_largestDeepRegionPixels > 0;
        }
    };
} // namespace

/** @brief [AutomationImageBenchTest] 1920×1080 · 3840×2160 사진 한 장의 읽기 · 줄이기 · 골든 비교 비용입니다(시나리오의 사진 단계마다 든다). */
SW_TEST_CASE( AutomationImageBenchTest, GoldenCheckCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = AutomationImageBenchInternal;
    SW_EXPECT_TRUE( Internal::measureImage( 1920, 1080 ) );
    SW_EXPECT_TRUE( Internal::measureImage( 3840, 2160 ) );
}

SW_TEST_FILE_END()
