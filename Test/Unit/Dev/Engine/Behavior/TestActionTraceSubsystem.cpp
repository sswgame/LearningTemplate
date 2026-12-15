#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Engine/Behavior/ActionTraceSubsystem.h"

#include "Engine/Base/EngineSubsystems.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestActionTraceSubsystem )

using namespace sw;

/**
 * @brief [ActionTraceSubsystemTest] 엔진 창구로 받은 호출은 꺼져 있으면 남지 않고, 켜면 이름 · 결과 · 시작 표시가 고정 용량 고리에 남는다(넘으면 오래된 것이 밀린다)
 * @details 켜짐은 테스트 전역 변수 `gv_actionTrace` 라 케이스가 어떻게 끝나도 앞 값으로 되돌린다.
 */
SW_TEST_CASE( ActionTraceSubsystemTest, RecordsCallsWhileEnabled )
{
    GlobalVariableInfo* pInfo = engine::getSubsystem<GlobalVariableManager>().findVariable( "gv_actionTrace" );
    SW_REQUIRE_NOT_NULL( pInfo );
    test::ScopedGlobalVariableValue traceValue{ *pInfo, "0" };
    SW_REQUIRE_TRUE( traceValue.isApplied() );

    const ActionEntry    entry{ "test.count", nullptr, nullptr };
    ActionContext        context;
    ActionTraceSubsystem trace;
    IActionCallObserver& observer = trace.getEngineView();

    observer.onActionCalled( entry, context, ActionResult::Succeeded );
    vector<ActionTraceEntry> listEntry;
    trace.collect( listEntry );
    SW_EXPECT_TRUE( listEntry.empty() );

    trace.setEnabled( true );
    context._bJustStarted = SW_TRUE;
    for ( uint32 index = 0; index < ActionTraceSubsystem::kCapacity + 3; ++index )
    {
        observer.onActionCalled( entry, context, ActionResult::Succeeded );
    }
    trace.setEnabled( false );
    trace.collect( listEntry );
    SW_REQUIRE_EQUAL( size_t( ActionTraceSubsystem::kCapacity ), listEntry.size() );
    SW_EXPECT_EQUAL( string( "test.count" ), string( listEntry.back()._arrName ) );
    SW_EXPECT_TRUE( listEntry.back()._result == ActionResult::Succeeded );
    SW_EXPECT_TRUE( listEntry.back()._bJustStarted == SW_TRUE );
    SW_EXPECT_EQUAL( uint64( ActionTraceSubsystem::kCapacity + 3 ), listEntry.back()._sequence );
    SW_EXPECT_EQUAL( uint64( 4 ), listEntry.front()._sequence );

    trace.resetGameInstanceState( GameInstanceBoundary::Starting ); // 새 게임이 기록을 비운다
    trace.collect( listEntry );
    SW_EXPECT_TRUE( listEntry.empty() );
}

SW_TEST_FILE_END()
