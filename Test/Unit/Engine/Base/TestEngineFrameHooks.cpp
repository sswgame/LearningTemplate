#include "pch.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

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

    // 프레임 단계는 용도 없이 부를 수 없다 — 단계가 태그 인자를 잃으면 여기서 컴파일이 멈춘다.
    static_assert( std::is_invocable_v<decltype( &EngineFrameHookList::notifyFrameBegin ), EngineFrameHookList&, const EngineFrameContext&> == false );
    static_assert( std::is_invocable_v<decltype( &EngineFrameHookList::notifyFrameBegin ), EngineFrameHookList&, MemoryTag, const EngineFrameContext&> == false );
    static_assert( std::is_invocable_v<decltype( &EngineFrameHookList::notifyFrameBegin ), EngineFrameHookList&, ScopedMemoryTag, const EngineFrameContext&> );
} // namespace

/**
 * @brief [EngineFrameHooksTest] 종료 코드는 먼저 낸 쪽이 이긴다 — 뒤의 정상 종료(표준 입력 종료 낱말)가 앞의 실패(측정 실패)를 덮지 않는다
 * @details 개발 도구 프레임 끝(`DevToolsHostSubsystem::onFrameEnd`)이 종료 낱말을 받으면 앞서 모은 코드를 보지 않고 `Passed` 를 돌려 실패한 측정이 통과로 끝났다.
 *          이 테스트는 그 자리와 훅 목록이 같이 쓰는 규칙(`keepFirstExit` · `notifyFrameEnd`)만 본다. 호출 자리를 옛 `return` 으로 되돌리는 것은 잡지 못한다(엔진 프레임 루프가 필요하다).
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
    const EngineFrameExit frameExit   = list.notifyFrameEnd( ScopedMemoryTag{ MemoryTag::EngineMisc }, EngineFrameContext{} );
    SW_EXPECT_TRUE( frameExit == EngineFrameExit{ ProcessExitCode::Failed } );
}

/**
 * @brief [EngineFrameHooksTest] 부르는 줄이 연 용도 구간은 그 호출에만 걸리고, 끝나면 앞의 태그로 돌아온다
 */
SW_TEST_CASE( EngineFrameHooksTest, StepRunsUnderCallerMemoryTag )
{
    if constexpr ( kMemoryTagScopesEnabled )
    {
        const MemoryTag     previousTag = Memory::getCurrentMemoryTag();
        MemoryTag           hookTag     = MemoryTag::Unknown;
        EngineFrameHookList list;
        EngineFrameHooks    hooks{};
        hooks._onFrameBegin     = SW_DELEGATE_LAMBDA( EngineFrameDelegate, [&hookTag]( const EngineFrameContext& /*context*/ ) { hookTag = Memory::getCurrentMemoryTag(); } );
        const Subscription hook = [&]()
        {
            const ScopedMemoryTag subscribeScope{ MemoryTag::Unknown };
            return list.add( hooks );
        }();
        list.notifyFrameBegin( ScopedMemoryTag{ MemoryTag::Audio }, EngineFrameContext{} );
        SW_EXPECT_TRUE( hookTag == MemoryTag::Audio );
        SW_EXPECT_TRUE( Memory::getCurrentMemoryTag() == previousTag );
    }
}

SW_TEST_FILE_END()
