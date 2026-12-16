#include "pch.h"

#include "Core/Delegate/Subscription.h"

#include "Engine/Base/EngineFrameHooks.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEngineFrameHooks )

using namespace sw;

namespace
{
    struct EngineFrameHooksTestUtil
    {
        static EngineFrameExit returnFailed( const EngineFrameContext& /*context*/ ) { return ProcessExitCode::Failed; }
        static EngineFrameExit returnPassed( const EngineFrameContext& /*context*/ ) { return ProcessExitCode::Passed; }
    };
} // namespace

/**
 * @brief [EngineFrameHooksTest] 종료 코드는 먼저 낸 쪽이 이긴다 — 뒤의 정상 종료(표준 입력 종료 낱말)가 앞의 실패(측정 실패)를 덮지 않는다
 * @details 변이: 개발 도구 프레임 끝이 종료 낱말을 받으면 앞서 모은 코드를 보지 않고 `Passed` 를 돌려 실패한 측정이 통과로 끝났다. 훅 목록과 훅 안의 합치기가 이 한 규칙을 쓴다.
 */
SW_TEST_CASE( EngineFrameHooksTest, FirstExitCodeWins )
{
    SW_EXPECT_TRUE( EngineFrameHookList::keepFirstExit( ProcessExitCode::Failed, ProcessExitCode::Passed ) == EngineFrameExit{ ProcessExitCode::Failed } );
    SW_EXPECT_TRUE( EngineFrameHookList::keepFirstExit( kEngineFrameRunning, ProcessExitCode::Passed ) == EngineFrameExit{ ProcessExitCode::Passed } );
    SW_EXPECT_TRUE( EngineFrameHookList::keepFirstExit( kEngineFrameRunning, kEngineFrameRunning ) == kEngineFrameRunning );

    EngineFrameHookList list;
    EngineFrameHooks    failedHooks{};
    failedHooks._onFrameEnd = SW_DELEGATE_FUNCTION( EngineFrameExitDelegate, &EngineFrameHooksTestUtil::returnFailed );
    EngineFrameHooks passedHooks{};
    passedHooks._onFrameEnd           = SW_DELEGATE_FUNCTION( EngineFrameExitDelegate, &EngineFrameHooksTestUtil::returnPassed );
    const Subscription    failedHook  = list.add( failedHooks );
    const Subscription    passedHook  = list.add( passedHooks );
    const EngineFrameExit frameExit   = list.notifyFrameEnd( EngineFrameContext{} );
    SW_EXPECT_TRUE( frameExit == EngineFrameExit{ ProcessExitCode::Failed } );
}

SW_TEST_FILE_END()
