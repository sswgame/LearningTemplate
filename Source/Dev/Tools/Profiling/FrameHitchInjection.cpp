#include "pch.h"

#include "Dev/Tools/Profiling/FrameHitchInjection.h"

#include "Core/Concurrency/atomic.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DevToolsHostSubsystem.h"

#include "Engine/Base/EngineSubsystems.h"

namespace sw
{
    namespace
    {
        struct FrameHitchInjectionInternal
        {
            /** @brief 한 번에 걸 수 있는 가장 긴 지연입니다. 잘못 친 값이 시나리오 시한보다 오래 창을 멈추지 않게 합니다. */
            static constexpr Duration kMaxStall = Duration::fromSeconds( 5 );

            /** @brief `profile.stall <ms>`: 다음 게임 스레드 프레임을 그만큼 붙잡습니다(프로파일러 스파이크 정지 확인). */
            static DevCommandResult runStall( const vector<string>& listArgument )
            {
                int32 milliseconds = 0;
                if ( listArgument.size() != 1 || StringUtil::parseInt( listArgument[0], milliseconds ) == false )
                    return DevCommandFailure::invalidArguments();
                const bool bInRange = 1 <= milliseconds && Duration::fromMilliseconds( milliseconds ) <= kMaxStall;
                if ( bInRange == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "stall must be 1..%# ms", kMaxStall.toMilliseconds() );
                    return DevCommandFailure::make( replyBuilder.view() ); // 성공 답이면 걸지 않은 지연을 시나리오가 건 것으로 읽는다
                }
                DevToolsHostSubsystem* const pHost = engine::findSubsystem<DevToolsHostSubsystem>();
                if ( pHost == nullptr )
                    return DevCommandFailure::make( "no dev tools host in this process" );
                pHost->getFrameHitchInjection().request( milliseconds );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "next game frame stalls %# ms", milliseconds );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    FrameHitchInjection::FrameHitchInjection()
        : _pendingStallMilliseconds{ 0 }
    {
    }

    void FrameHitchInjection::request( int32 milliseconds )
    {
        _pendingStallMilliseconds.store( milliseconds, std::memory_order_relaxed );
    }

    void FrameHitchInjection::consume()
    {
        const int32 milliseconds = _pendingStallMilliseconds.exchange( 0, std::memory_order_relaxed );
        if ( milliseconds <= 0 )
            return;
        SystemMonotonicClock::sleep( Duration::fromMilliseconds( milliseconds ) );
    }

    SW_DEV_COMMAND( ProfileStall, "profile.stall", "profile.stall <ms>", "Hold the next game thread frame for that many milliseconds (profiler spike checks)",
                    &FrameHitchInjectionInternal::runStall );
} // namespace sw
