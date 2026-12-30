#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Time/WallClock.h"

#include "Dev/Tools/Client/Capture/ScreenshotPath.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestScreenshotPath )
using namespace sw;

/**
 * @brief [ScreenshotPathTest] 기본 경로는 `<작업 폴더>/Screenshots/<yyyyMMdd-HHmmss>.png`(절대 경로)다 — 자리마다 0 을 채운다
 */
SW_TEST_CASE( ScreenshotPathTest, DefaultPathIsTimestampPNGUnderSaved )
{
    sw::LocalCalendarTime localTime{};
    localTime._year   = 2026;
    localTime._month  = 3;
    localTime._day    = 7;
    localTime._hour   = 9;
    localTime._minute = 5;
    localTime._second = 1;
    SW_EXPECT_TRUE( ScreenshotPath::make( localTime ) == sw::ProcessRoots::get()._output.join( "Screenshots/20260307-090501.png" ) );
}

/**
 * @brief [ScreenshotPathTest] 지금 시각의 경로도 같은 폴더 · 같은 길이 · `.png` 로 끝난다
 */
SW_TEST_CASE( ScreenshotPathTest, NowPathHasTheSameShape )
{
    const sw::string path     = ScreenshotPath::reserve().str();
    const sw::string expected = sw::ProcessRoots::get()._output.join( "Screenshots/20260307-090501.png" ).str();
    SW_EXPECT_EQUAL( path.size(), expected.size() );
    SW_EXPECT_TRUE( sw::StringUtil::endsWith( path, ".png", sw::TextCase::Exact ) );
    SW_EXPECT_TRUE( sw::StringUtil::startsWith( path, sw::ProcessRoots::get()._output.join( "Screenshots" ).str(), sw::TextCase::Exact ) );
}

SW_TEST_FILE_END()
