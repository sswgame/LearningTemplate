#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/GlobalVariable/GlobalVariableManagerTestAccess.h"

SW_TEST_FILE_BEGIN( TestGlobalDiskPath )

// 디스크 경로 전역 변수 — 받을 때 기동 기준 폴더(명령줄과 같은 기준)로 절대화하고, 드라이브 상대 경로는 거절한다.

using namespace sw;

SW_TEST_CASE( GlobalDiskPathTest, RelativeValueBecomesAbsolute )
{
    GlobalVariableManager manager;
    GlobalDiskPath        value;
    SW_REQUIRE_TRUE( GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testDiskPath", value, string{}, "test" ) );

    // 기준은 기동 때 명령줄이 정했다(App --test 의 작업 폴더 - 테스트 중에 바뀌지 않는다).
    const optional<AbsolutePath> base = AbsolutePath::tryMake( FileUtil::getCurrentPath().str() );
    SW_REQUIRE_TRUE( base.has_value() );
    SW_REQUIRE_TRUE( manager.setValueFromString( "gv_testDiskPath", "out/dump.wav" ) );
    SW_EXPECT_EQUAL( AbsolutePath::tryResolve( "out/dump.wav", *base )->str(), value.get() );

#if defined( SW_PLATFORM_WINDOWS )
    SW_EXPECT_FALSE( manager.setValueFromString( "gv_testDiskPath", "C:dump.wav" ) ); // 드라이브 상대는 경로가 아니다
    const utf8* const pAboveRoot = "C:/../dump.wav";
#elif defined( SW_PLATFORM_POSIX )
    SW_EXPECT_TRUE( manager.setValueFromString( "gv_testDiskPath", "C:dump.wav" ) ); // POSIX 에는 드라이브가 없어 `:` 가 든 이름이다
    const utf8* const pAboveRoot = "/../dump.wav";
#else
    #error "Unsupported platform"
#endif
    // 절대 꼴이어도 뿌리 위로 나가는 `..` 는 거절하고 값을 그대로 둔다(기준 폴더를 정하기 전 갈래가 빈 경로를 역참조했다).
    const string before = value.get();
    SW_EXPECT_FALSE( manager.setValueFromString( "gv_testDiskPath", pAboveRoot ) );
    SW_EXPECT_EQUAL( before, value.get() );
    SW_REQUIRE_TRUE( manager.setValueFromString( "gv_testDiskPath", "" ) ); // 빈 값은 "끔"
    SW_EXPECT_TRUE( value.get().empty() );
}

SW_TEST_FILE_END()
