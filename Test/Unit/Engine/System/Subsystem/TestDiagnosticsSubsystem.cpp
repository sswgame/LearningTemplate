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

/**
 * @brief [DiagnosticsSubsystemTest] `-memory-tracking` 이면 사라질 때 기준선 뒤로 남은 바이트를 걸린 칸에 적는다. 추적하지 않았으면 적지 않고, 창이 없었으면 비운다
 */
SW_TEST_CASE( DiagnosticsSubsystemTest, ShutdownReportsBytesLeftSinceTheBaseline )
{
    if ( build::kDiagnosticArguments == false )
        return;
    optional<uint64>                               leakedBytes{ nullopt };
    const MemoryProfiler::ShutdownLeakSubscription subscription = MemoryProfiler::registerShutdownLeakReceiver( &leakedBytes );
    SW_REQUIRE_TRUE( subscription.isActive() );
    {
        DiagnosticsSubsystem tracked{ false, false, true };
        SW_REQUIRE_TRUE( tracked.initializeSubsystem() == SubsystemInitResult::Succeeded );
        MemoryProfiler& profiler = *tracked.findMemoryProfiler();
        profiler.getLeakSpan().open( LeakSpanDetail::TagTotals );
        (void)profiler.recordAllocation( reinterpret_cast<void*>( 0x7000 ), 640, MemoryTag::Script ); // 주소는 읽지 않는다
        tracked.shutdownSubsystem();
    }
    SW_REQUIRE_TRUE( leakedBytes.has_value() );
    SW_EXPECT_EQUAL( uint64{ 640 }, *leakedBytes );
    {
        DiagnosticsSubsystem untracked{ false, false, false };
        SW_REQUIRE_TRUE( untracked.initializeSubsystem() == SubsystemInitResult::Succeeded );
        untracked.shutdownSubsystem();
    }
    SW_EXPECT_TRUE( leakedBytes.has_value() );
    {
        DiagnosticsSubsystem withoutWindow{ false, false, true };
        SW_REQUIRE_TRUE( withoutWindow.initializeSubsystem() == SubsystemInitResult::Succeeded );
        withoutWindow.shutdownSubsystem();
    }
    SW_EXPECT_FALSE( leakedBytes.has_value() );
}

SW_TEST_FILE_END()
