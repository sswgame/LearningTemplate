// TestCaseStateSnapshotTest — 단위 케이스가 흘린 프로세스 상태(되돌리지 않은 전역 변수 · 남은 태스크)를 이름으로 내고, 흘린 것이 다음 케이스의 기준이 되는지(nogpu).
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Diagnostics/TestCaseStateSnapshot.h"

#include "Engine/Base/EngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTestCaseStateSnapshot )

using namespace sw;

/** @brief [TestCaseStateSnapshotTest] 되돌리지 않은 전역 변수는 그 이름으로 한 번 나오고, 되돌린 것 · 이미 알린 것은 나오지 않는다 */
SW_TEST_CASE( TestCaseStateSnapshotTest, UnrestoredVariableIsNamedOnce )
{
    GlobalVariableInfo* pInfo = engine::getSubsystem<GlobalVariableManager>().findVariable( "gv_standardInputCommands" );
    SW_REQUIRE_NOT_NULL( pInfo );
    const int32           kept = pInfo->getValue<int32>();
    TestCaseStateSnapshot probe;
    vector<string>        listLeak;
    probe.beginCase();
    probe.endCase( listLeak );
    SW_EXPECT_TRUE( listLeak.empty() );

    probe.beginCase();
    pInfo->setValue<int32>( kept + 1 );
    pInfo->setValue<int32>( kept );
    probe.endCase( listLeak );
    SW_EXPECT_TRUE( listLeak.empty() ); // 되돌렸다

    probe.beginCase();
    pInfo->setValue<int32>( kept + 1 );
    probe.endCase( listLeak );
    SW_EXPECT_EQUAL( size_t{ 1 }, listLeak.size() );
    SW_EXPECT_TRUE( listLeak.empty() == false && StringUtil::contains( listLeak[0], "gv_standardInputCommands" ) );

    listLeak.clear();
    probe.beginCase();
    probe.endCase( listLeak );
    SW_EXPECT_TRUE( listLeak.empty() ); // 흘린 값이 기준이 됐다
    pInfo->setValue<int32>( kept );
}

namespace
{
    /** @brief 엔진 전역 변수 관리자에 테스트 변수를 하나 올리고 내립니다(단언이 일찍 끝나도 내린다). */
    struct ScopedTestVariable
    {
        static constexpr string_view kModuleName = "TestCaseStateSnapshotTest";

        GlobalValue<int32> _value{ 0 }; // 관리자는 맨 `int32` 칸을 받지 않는다(원자 칸)

        ~ScopedTestVariable() { engine::getSubsystem<GlobalVariableManager>().unregisterVariablesByModule( kModuleName ); }
    };
} // namespace

/**
 * @brief [TestCaseStateSnapshotTest] 케이스 도중 변수 등록이 바뀌어도(모듈 올림) 되돌리지 않은 값은 나온다
 * @details 등록 세대가 바뀌면 목록을 다시 채우며 기준 글도 지금 값으로 덮어, 같은 케이스가 바꾼 값을 놓쳤다(거짓 통과).
 */
SW_TEST_CASE( TestCaseStateSnapshotTest, UnrestoredVariableIsNamedAcrossRegistrationChange )
{
    GlobalVariableManager& manager = engine::getSubsystem<GlobalVariableManager>();
    GlobalVariableInfo*    pInfo   = manager.findVariable( "gv_standardInputCommands" );
    SW_REQUIRE_NOT_NULL( pInfo );
    const int32           kept = pInfo->getValue<int32>();
    TestCaseStateSnapshot probe;
    vector<string>        listLeak;
    probe.beginCase();
    pInfo->setValue<int32>( kept + 1 );
    {
        ScopedTestVariable added;
        SW_REQUIRE_TRUE( manager.registerVariable( "gv_testCaseSnapshotAdded", added._value, int32{ 0 }, "test", "", ScopedTestVariable::kModuleName ) );
        probe.endCase( listLeak );
    }
    pInfo->setValue<int32>( kept );
    SW_EXPECT_EQUAL( size_t{ 1 }, listLeak.size() );
    SW_EXPECT_TRUE( listLeak.empty() == false && StringUtil::contains( listLeak[0], "gv_standardInputCommands" ) );
}

SW_TEST_FILE_END()
