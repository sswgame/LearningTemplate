// ModuleCallGuardTest — 지키는 호출 안의 접근 위반이 프로세스 대신 그 호출만 실패시키는지 본다(nogpu). 결함을 실제로 내므로 자식 역할로 돈다 —
// 잡지 못하면 자식이 크래시 보고로 끝나고 부모 케이스가 종료 코드로 진다.
#include "pch.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Diagnostics/CrashInjector.h"
#include "Dev/Tools/Module/HotReload/ModuleCallGuard.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestModuleCallGuard )

using namespace sw;

// 새니타이저는 치명 시그널을 제가 쥐고 보고한다 — 그 구성에서는 짓지 않는다(`TestCrashInjector.cpp` 와 같다).
#if !defined( SW_SANITIZER_ADDRESS ) && !defined( SW_SANITIZER_THREAD )
namespace
{
    /** @brief 자식 시한 — Debug 의 자식 App 기동(몇 초)을 넉넉히 덮는다. 케이스 시한은 이보다 길게 둔다. */
    constexpr Duration kGuardChildTimeout = Duration::fromSeconds( 120 );

    /** @brief 널 포인터에 씁니다(접근 위반). 지키는 호출 안에서만 부른다. */
    void writeThroughNull()
    {
        CrashInjector::crash( CrashInjectionType::AccessViolation );
    }
} // namespace

/**
 * @brief 자식 역할: 정상 호출 · 결함 호출 · 겹친 호출 · 결함 뒤 다시 부르기를 차례로 본다. 통과하면 종료 코드 0 이다.
 */
SW_TEST_CHILD_ROLE( ModuleCallGuardTest, ChildFaultsInsideTheGuard )
{
    #if defined( SW_PLATFORM_WINDOWS )
    // 잡지 못했을 때 오류 보고 창(WER)이 떠서 부모가 시한까지 기다리지 않게 한다.
    ::SetErrorMode( SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX );
    #endif

    SW_EXPECT_LOG( "CrashInjection.WritingThroughNullPointer" ); // 주입기가 결함마다 남긴다
    uint32 faultCode = 1;
    bool   bRan      = false;
    SW_EXPECT_TRUE( ModuleCallGuard::run( SW_DELEGATE_LAMBDA( Delegate<void()>, [&bRan]()
    { bRan = true; } ),
                                          faultCode ) );
    SW_EXPECT_TRUE( bRan );
    SW_EXPECT_EQUAL( uint32( 0 ), faultCode ); // 결함이 없으면 코드를 0 으로 되돌린다

    SW_EXPECT_FALSE( ModuleCallGuard::run( SW_DELEGATE_FUNCTION( Delegate<void()>, &writeThroughNull ), faultCode ) );
    const uint32 firstFaultCode = faultCode;
    SW_EXPECT_TRUE( firstFaultCode != 0 );

    // 겹친 호출: 안쪽의 결함은 안쪽만 실패시키고 바깥은 이어서 끝난다.
    uint32     innerFaultCode  = 0;
    bool       bInnerCompleted = true;
    bool       bOuterContinued = false;
    const bool bOuterCompleted = ModuleCallGuard::run( SW_DELEGATE_LAMBDA( Delegate<void()>, [&innerFaultCode, &bInnerCompleted, &bOuterContinued]()
    {
        bInnerCompleted = ModuleCallGuard::run( SW_DELEGATE_FUNCTION( Delegate<void()>, &writeThroughNull ), innerFaultCode );
        bOuterContinued = true;
    } ),
                                                       faultCode );
    SW_EXPECT_TRUE( bOuterCompleted );
    SW_EXPECT_EQUAL( uint32( 0 ), faultCode );
    SW_EXPECT_FALSE( bInnerCompleted );
    SW_EXPECT_TRUE( bOuterContinued );
    SW_EXPECT_EQUAL( firstFaultCode, innerFaultCode );

    // 결함 뒤에도 같은 답이다(리눅스는 처리기를 걸고 되돌리기를 되풀이한다).
    SW_EXPECT_FALSE( ModuleCallGuard::run( SW_DELEGATE_FUNCTION( Delegate<void()>, &writeThroughNull ), faultCode ) );
    SW_EXPECT_EQUAL( firstFaultCode, faultCode );
    SW_EXPECT_TRUE( ModuleCallGuard::run( SW_DELEGATE_LAMBDA( Delegate<void()>, []() {} ), faultCode ) );
    SW_EXPECT_EQUAL( uint32( 0 ), faultCode );
}

/** @brief [ModuleCallGuardTest] 지키는 호출 안의 접근 위반은 그 호출만 실패시키고 프로세스는 이어 간다 — 새 모듈이 리로드 직후 죽어도 에디터가 산다 */
SW_TEST_CASE( ModuleCallGuardTest, FaultInsideTheGuardFailsOnlyThatCall, ._pTags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    const test::ChildRunResult child = test::ChildRunResult::runChildRole( "ModuleCallGuardTest.ChildFaultsInsideTheGuard", "", kGuardChildTimeout );
    SW_REQUIRE_TRUE( child._bLaunched && child._bTimedOut == false );
    StringBuilder<constant::buffer::kMax1024> message;
    message.appendFormat( "the guarded child did not pass - last output:%#", child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( ( child._exitCode.has_value() && *child._exitCode == 0 ), message.view() );
}
#endif

SW_TEST_FILE_END()
