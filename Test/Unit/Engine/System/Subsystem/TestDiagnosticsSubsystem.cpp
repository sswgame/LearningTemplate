// DiagnosticsSubsystem — 시작 인자 `-memory-tracking` 이 할당 추적을 기동부터 켠다.
// 지역 서브시스템의 프로파일러는 할당기에 걸리지 않는다(엔진의 것이 먼저 걸려 있다).
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Diagnostics/MemoryProfiler.h"

#include "Engine/System/Subsystem/DiagnosticsSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDiagnosticsSubsystem )

using namespace sw;

/**
 * @brief [DiagnosticsSubsystemTest] 진단 구성이 아니면 추적은 꺼진 채 서고, `-memory-tracking` 을 받으면 세울 때부터 켜져 있다
 */
SW_TEST_CASE( DiagnosticsSubsystemTest, MemoryTrackingArgumentEnablesTrackingFromTheStart )
{
    if ( build::kDiagnosticArguments == false ) // 배포 구성에는 메모리 프로파일러가 없다
        return;
    DiagnosticsSubsystem untracked{ false, false, false };
    SW_REQUIRE_TRUE( untracked.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_NOT_NULL( untracked.findMemoryProfiler() );
    SW_EXPECT_FALSE( untracked.findMemoryProfiler()->isTrackingEnabled() );

    DiagnosticsSubsystem tracked{ false, false, true };
    SW_REQUIRE_TRUE( tracked.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_NOT_NULL( tracked.findMemoryProfiler() );
    SW_EXPECT_TRUE( tracked.findMemoryProfiler()->isTrackingEnabled() );

    tracked.shutdownSubsystem();
    untracked.shutdownSubsystem();
}

SW_TEST_FILE_END()
