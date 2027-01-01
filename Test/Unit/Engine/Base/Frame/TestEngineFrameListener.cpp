#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/FrameTimestep.h"

#include "Engine/Base/Frame/EngineFrameListener.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEngineFrameListener )

using namespace sw;

namespace
{
    struct EngineFrameListenerTestUtil
    {
        static EngineFrameExit returnFailed( const EngineFrameContext& /*context*/ ) { return ProcessExitCode::Failed; }
        static EngineFrameExit returnPassed( const EngineFrameContext& /*context*/ ) { return ProcessExitCode::Passed; }
    };

    /** @brief 단계마다 그때의 할당 태그를 적는 프레임입니다. */
    struct RecordingTagFrame
    {
        vector<MemoryTag> _listTag;
        GameStepFlow      _flow{ GameStepFlow::Continue };

        void         record() { _listTag.push_back( Memory::getCurrentMemoryTag() ); }
        GameStepFlow recordAndDecide()
        {
            record();
            return _flow;
        }
    };

    // 단계는 용도를 적는 `of` 로만 만든다 — 용도를 뺀 단계 · 값으로 넘긴 용도는 표에 넣을 수 없다.
    static_assert( std::is_default_constructible_v<FrameStep<RecordingTagFrame>> == false );
    static_assert( std::is_constructible_v<FrameStep<RecordingTagFrame>, FrameStep<RecordingTagFrame>::Function> == false );
    static_assert( std::is_constructible_v<FrameStep<RecordingTagFrame>, FrameStep<RecordingTagFrame>::FlowFunction> == false );
    static_assert( std::is_constructible_v<FrameStep<RecordingTagFrame>, MemoryTag, FrameStep<RecordingTagFrame>::Function, FrameStep<RecordingTagFrame>::FlowFunction> == false );
} // namespace

/**
 * @brief [EngineFrameListenerTest] 종료 코드는 먼저 낸 쪽이 이긴다 — 뒤의 정상 종료(표준 입력 종료 낱말)가 앞의 실패(측정 실패)를 덮지 않는다
 * @details 개발 도구 프레임 끝(`DevToolsHostSubsystem::onFrameEnd`)이 종료 낱말을 받으면 앞서 모은 코드를 보지 않고 `Passed` 를 돌려 실패한 측정이 통과로 끝났다.
 *          이 테스트는 그 자리와 훅 목록이 같이 쓰는 규칙(`keepFirstExit` · `notifyFrameEnd`)만 본다. 호출 자리를 옛 `return` 으로 되돌리는 것은 잡지 못한다(엔진 프레임 루프가 필요하다).
 */
SW_TEST_CASE( EngineFrameListenerTest, FirstExitCodeWins )
{
    SW_EXPECT_TRUE( EngineFrameListenerList::keepFirstExit( ProcessExitCode::Failed, ProcessExitCode::Passed ) == EngineFrameExit{ ProcessExitCode::Failed } );
    SW_EXPECT_TRUE( EngineFrameListenerList::keepFirstExit( kEngineFrameRunning, ProcessExitCode::Passed ) == EngineFrameExit{ ProcessExitCode::Passed } );
    SW_EXPECT_TRUE( EngineFrameListenerList::keepFirstExit( kEngineFrameRunning, kEngineFrameRunning ) == kEngineFrameRunning );

    EngineFrameListenerList list;
    EngineFrameListener    failedListener{};
    failedListener._onFrameEnd = SW_DELEGATE_FUNCTION( EngineFrameExitDelegate, &EngineFrameListenerTestUtil::returnFailed );
    EngineFrameListener passedListener{};
    passedListener._onFrameEnd           = SW_DELEGATE_FUNCTION( EngineFrameExitDelegate, &EngineFrameListenerTestUtil::returnPassed );
    const Subscription    failedSubscription  = list.add( failedListener );
    const Subscription    passedSubscription  = list.add( passedListener );
    const EngineFrameExit frameExit   = list.notifyFrameEnd( EngineFrameContext{} );
    SW_EXPECT_TRUE( frameExit == EngineFrameExit{ ProcessExitCode::Failed } );
}

/**
 * @brief [FrameStepTest] 단계는 표에 적힌 순서대로 제 용도 구간 안에서 돌고, 끝나면 앞의 태그로 돌아온다
 * @details 변이: `FrameStep::run` 이 구간을 표 바깥에서 한 번만 열면 둘째 단계가 첫 단계의 용도로 센다.
 */
SW_TEST_CASE( FrameStepTest, EachStepRunsUnderItsOwnMemoryTag )
{
    if constexpr ( kMemoryTagScopesEnabled )
    {
        static constexpr FrameStep<RecordingTagFrame> kArrStep[] = {
            FrameStep<RecordingTagFrame>::of<MemoryTag::Audio>( &RecordingTagFrame::record ),
            FrameStep<RecordingTagFrame>::of<MemoryTag::Scene>( &RecordingTagFrame::recordAndDecide ),
            FrameStep<RecordingTagFrame>::of<MemoryTag::UI>( &RecordingTagFrame::record ),
        };
        const MemoryTag previousTag = Memory::getCurrentMemoryTag();
        RecordingTagFrame   frame;
        SW_EXPECT_TRUE( FrameStep<RecordingTagFrame>::run( frame, kArrStep ) == GameStepFlow::Continue );
        SW_REQUIRE_TRUE( frame._listTag.size() == 3 );
        SW_EXPECT_TRUE( frame._listTag[0] == MemoryTag::Audio );
        SW_EXPECT_TRUE( frame._listTag[1] == MemoryTag::Scene );
        SW_EXPECT_TRUE( frame._listTag[2] == MemoryTag::UI );
        SW_EXPECT_TRUE( Memory::getCurrentMemoryTag() == previousTag );
    }
}

/**
 * @brief [FrameStepTest] 단계가 프레임을 닫으면 남은 단계를 돌지 않고, 부른 쪽이 닫힌 것을 안다
 * @details 앱의 멈춘 표면 · 서버의 일시정지 · 프레임 장벽이 이 길로 뒤 단계(게임 · 렌더)를 건너뛴다.
 */
SW_TEST_CASE( FrameStepTest, EndFrameSkipsRemainingSteps )
{
    static constexpr FrameStep<RecordingTagFrame> kArrStep[] = {
        FrameStep<RecordingTagFrame>::of<MemoryTag::Scene>( &RecordingTagFrame::recordAndDecide ),
        FrameStep<RecordingTagFrame>::of<MemoryTag::UI>( &RecordingTagFrame::record ),
    };
    const MemoryTag previousTag = Memory::getCurrentMemoryTag();
    RecordingTagFrame   frame;
    frame._flow = GameStepFlow::EndFrame;
    SW_EXPECT_TRUE( FrameStep<RecordingTagFrame>::run( frame, kArrStep ) == GameStepFlow::EndFrame );
    SW_EXPECT_TRUE( frame._listTag.size() == 1 );
    SW_EXPECT_TRUE( Memory::getCurrentMemoryTag() == previousTag );
}

SW_TEST_FILE_END()
