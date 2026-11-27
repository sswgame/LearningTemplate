#include "pch.h"

#include "DevTools/Profiling/FrameHitchInjection.h"

#include "Core/Concurrency/atomic.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "DevTools/DevToolsHostSubsystem.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Foundation/EngineSubsystems.h"

namespace sw
{
    namespace
    {
        struct FrameHitchInjectionInternal
        {
            /** @brief 한 번에 걸 수 있는 가장 긴 지연(밀리초)입니다. 잘못 친 값이 시나리오 시한보다 오래 창을 멈추지 않게 합니다. */
            static constexpr int32 kMaxStallMilliseconds = 5000;

            /** @brief `profile.stall <ms>`: 다음 게임 스레드 프레임을 그만큼 붙잡습니다(프로파일러 스파이크 정지 확인). */
            static bool runStall( const vector<string>& listArgument, string& outReply )
            {
                int32 milliseconds = 0;
                if ( listArgument.size() != 1 || StringUtil::parseInt( listArgument[0], milliseconds ) == false )
                    return false;
                const bool bInRange = 1 <= milliseconds && milliseconds <= kMaxStallMilliseconds;
                if ( bInRange == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "stall must be 1..%# ms", kMaxStallMilliseconds );
                    outReply = string( replyBuilder.view() );
                    return true;
                }
                DevToolsHostSubsystem* const pHost = engine::findSubsystem<DevToolsHostSubsystem>();
                if ( pHost == nullptr )
                {
                    outReply = "no dev tools host in this process";
                    return true;
                }
                pHost->getFrameHitchInjection().request( milliseconds );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "next game frame stalls %# ms", milliseconds );
                outReply = string( replyBuilder.view() );
                return true;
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
        MonotonicClock::sleepUntilNanoseconds( MonotonicClock::nowNanoseconds() + static_cast<int64>( milliseconds ) * constant::time::kNanosecondsPerMillisecond );
    }

    SW_DEV_COMMAND( ProfileStall, "profile.stall", "profile.stall <ms>", "Hold the next game thread frame for that many milliseconds (profiler spike checks)",
                    &FrameHitchInjectionInternal::runStall );
} // namespace sw
