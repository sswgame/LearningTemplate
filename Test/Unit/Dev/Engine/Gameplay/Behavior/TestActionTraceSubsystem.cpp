#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Gameplay/Behavior/ActionTraceSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestActionTraceSubsystem )

using namespace sw;

namespace
{
    ActionResult runTraceTestAction( ActionContext& /*context*/, const EmptyParams& /*params*/ )
    {
        return ActionResult::Succeeded;
    }

    SW_GAME_ACTION( TraceTestAction, "test.traceTestAction", EmptyParams, &runTraceTestAction );
} // namespace

/**
 * @brief [ActionTraceSubsystemTest] `GameActionCall::invoke` 가 엔진 창구 칸을 거쳐 개발 도구의 추적에 닿는다 — 등록 줄이 창구를 칸에 걸었는지 본다.
 * @details 칸이 비면(등록 줄이 `exposeMember` 로 걸지 못함) 켜도 기록이 남지 않는다.
 */
SW_TEST_CASE( ActionTraceSubsystemTest, InvokeReachesTheRegisteredTrace )
{
    ActionTraceSubsystem* const pTrace = engine::EngineScopeUtil::findSubsystem<ActionTraceSubsystem>();
    SW_REQUIRE_NOT_NULL( pTrace );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::findSubsystem<IActionCallListener>() == &pTrace->getActionCallListener() );
    GlobalVariableInfo* pInfo = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_actionTrace" );
    SW_REQUIRE_NOT_NULL( pInfo );
    test::ScopedGlobalVariableValue traceValue{ *pInfo, "1" };
    SW_REQUIRE_TRUE( traceValue.isApplied() );

    GameActionCall call;
    SW_REQUIRE_TRUE( GameActionCall::compileText( "test.traceTestAction", "test", call ) );
    pTrace->clear();
    ActionContext context;
    SW_EXPECT_TRUE( call.invoke( context ) == ActionResult::Succeeded );
    vector<ActionTraceSubsystem::Entry> listEntry;
    pTrace->collect( listEntry );
    pTrace->clear();
    SW_REQUIRE_EQUAL( size_t( 1 ), listEntry.size() );
    SW_EXPECT_EQUAL( string( "test.traceTestAction" ), listEntry.front()._name.toString() );
}

/**
 * @brief [ActionTraceSubsystemTest] 엔진 창구로 받은 호출은 꺼져 있으면 남지 않고, 켜면 이름 · 결과 · 시작 표시가 고정 용량 고리에 남는다(넘으면 오래된 것이 밀린다)
 * @details 켜짐은 테스트 전역 변수 `gv_actionTrace` 라 케이스가 어떻게 끝나도 앞 값으로 되돌린다.
 */
SW_TEST_CASE( ActionTraceSubsystemTest, RecordsCallsWhileEnabled )
{
    GlobalVariableInfo* pInfo = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_actionTrace" );
    SW_REQUIRE_NOT_NULL( pInfo );
    test::ScopedGlobalVariableValue traceValue{ *pInfo, "0" };
    SW_REQUIRE_TRUE( traceValue.isApplied() );

    const ActionEntry    entry{ "test.count", nullptr, nullptr };
    ActionContext        context;
    ActionTraceSubsystem trace;
    IActionCallListener& listener = trace.getActionCallListener();

    listener.onActionCalled( entry, context, ActionResult::Succeeded );
    vector<ActionTraceSubsystem::Entry> listEntry;
    trace.collect( listEntry );
    SW_EXPECT_TRUE( listEntry.empty() );

    trace.setEnabled( true );
    context._bJustStarted = SW_TRUE;
    for ( uint32 index = 0; index < ActionTraceSubsystem::kCapacity + 3; ++index )
    {
        listener.onActionCalled( entry, context, ActionResult::Succeeded );
    }
    trace.setEnabled( false );
    trace.collect( listEntry );
    SW_REQUIRE_EQUAL( size_t( ActionTraceSubsystem::kCapacity ), listEntry.size() );
    SW_EXPECT_EQUAL( string( "test.count" ), listEntry.back()._name.toString() );
    SW_EXPECT_TRUE( listEntry.back()._result == ActionResult::Succeeded );
    SW_EXPECT_TRUE( listEntry.back()._bJustStarted == SW_TRUE );
    SW_EXPECT_EQUAL( uint64( ActionTraceSubsystem::kCapacity + 3 ), listEntry.back()._sequence );
    SW_EXPECT_EQUAL( uint64( 4 ), listEntry.front()._sequence );

    trace.resetGameInstanceState( GameInstanceBoundary::Starting ); // 새 게임이 기록을 비운다
    trace.collect( listEntry );
    SW_EXPECT_TRUE( listEntry.empty() );
}

SW_TEST_FILE_END()
