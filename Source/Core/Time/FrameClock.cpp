#include "pch.h"

#include "Core/Time/FrameClock.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    FrameClock::FrameClock()
        : _pClock{ &SystemMonotonicClock::get() }
        , _previousTime{ 0 }
        , _params{}
        , _stepTimer{}
        , _gameStepTimer{ 1.0f, 1.0f }
        , _frameDelta{}
        , _frameScale{ 1.0f }
        , _pendingStepCount{ 0 }
        , _bStepCapped{ SW_FALSE }
    {
    }

    FrameClock::FrameClock( const FrameClockParams& params )
        : FrameClock{ params, SystemMonotonicClock::get() }
    {
    }

    FrameClock::FrameClock( const FrameClockParams& params, const IClock& clock )
        : _pClock{ &clock }
        , _previousTime{ 0 }
        , _params{}
        , _stepTimer{}
        , _gameStepTimer{ 1.0f, 1.0f }
        , _frameDelta{}
        , _frameScale{ 1.0f }
        , _pendingStepCount{ 0 }
        , _bStepCapped{ SW_FALSE }
    {
        configure( params );
    }

    void FrameClock::configure( const FrameClockParams& params )
    {
        // 설정 로드가 범위(Min)를 이미 본다. 틀린 값은 모든 구성에서 멈춘다. 단언만 두면 단언 없는 구성이 앞 정책(처음이면 0)을 남겨 델타 0 으로 시간이 멈춘다.
        // 시계 층(층 2)은 로그 아래라 아래 층 치명 오류를 쓴다(`FixedStepTimer::requireValidPolicy` 와 같다).
        const bool bValid = params._maxFrameDeltaTime > 0.0f && params._fixedDeltaTime > 0.0f && params._maxFixedStepPerFrame > 0 && params._maxGameStepPerFrame > 0;
        if ( bValid == false )
        {
            SW_LOW_LEVEL_FATAL( "FrameClock needs positive time policy values (max delta %f, fixed step %f, max fixed steps %u, max game steps %u) - EngineConfig range checks should have rejected these",
                                static_cast<float64>( params._maxFrameDeltaTime ), static_cast<float64>( params._fixedDeltaTime ), params._maxFixedStepPerFrame, params._maxGameStepPerFrame );
        }
        _params = params;
        // 한 프레임에 받는 시간을 스텝 상한만큼에서 자른다 — 넘친 시간을 남겨 다음 프레임이 더 많은 스텝을 요구하는 악순환(고정 스텝 스파이럴)을 막는다.
        _stepTimer = FixedStepTimer( params._fixedDeltaTime, params._fixedDeltaTime * static_cast<float32>( params._maxFixedStepPerFrame ) );
    }

    void FrameClock::start()
    {
        SW_LOW_LEVEL_ASSERT( isConfigured(), "FrameClock::start before configure - read EngineConfig first" );
        _stepTimer.reset();
        _gameStepTimer.reset();
        _pendingStepCount = 0;
        _previousTime     = _pClock->now();
    }

    FrameTime FrameClock::advance( float32 timeScale, RealSeconds overrideFrameTime )
    {
        const MonotonicNanoseconds now         = _pClock->now();
        const Duration             elapsed     = now - _previousTime;
        const float32              realSeconds = elapsed > Duration::zero() ? elapsed.toSecondsFloat32() : 0.0f;
        _previousTime                          = now;
        const bool    bDeterministic           = overrideFrameTime > RealSeconds{};
        const float32 elapsedSeconds           = bDeterministic ? overrideFrameTime.count() : realSeconds;
        _frameDelta                            = RealSeconds{ MathUtil::min( elapsedSeconds, _params._maxFrameDeltaTime ) };
        _frameScale                            = timeScale;

        // 배속 1 초과는 걸음 수로 낸다. 벽시계 실행은 상한에서 자르고(프레임이 길어져 걸음이 커지는 것을 막는다), 결정적 실행은 자르지 않는다(같은 입력 = 같은 결과).
        uint32 stepCount = 1;
        _bStepCapped     = ( bDeterministic == false && timeScale > static_cast<float32>( _params._maxGameStepPerFrame ) ) ? SW_TRUE : SW_FALSE;
        if ( timeScale > 1.0f )
        {
            const int32 maxStepCount = bDeterministic ? std::numeric_limits<int32>::max() : static_cast<int32>( _params._maxGameStepPerFrame );
            stepCount                = static_cast<uint32>( _gameStepTimer.consumeScaled( GameSeconds{ 1.0f }, timeScale, maxStepCount ).getCount() );
        }
        else
        {
            _gameStepTimer.reset();
        }
        _pendingStepCount = stepCount - 1;

        // 실제 경과가 게임 시간으로 바뀌는 자리는 여기와 `nextStep` 둘이다.
        FrameTime frameTime          = makeStep( GameSeconds{ _frameDelta.count() * MathUtil::clamp( timeScale, 0.0f, 1.0f ) } );
        frameTime._unscaledDeltaTime = _frameDelta;
        return frameTime;
    }

    FrameTime FrameClock::nextStep( float32 timeScale )
    {
        SW_LOW_LEVEL_ASSERT( hasPendingStep(), "FrameClock::nextStep without a pending step" );
        _pendingStepCount = timeScale == _frameScale ? _pendingStepCount - 1 : 0;
        return makeStep( GameSeconds{ _frameDelta.count() * MathUtil::clamp( timeScale, 0.0f, 1.0f ) } );
    }

    FrameTime FrameClock::makeStep( GameSeconds deltaTime )
    {
        FrameTime frameTime{};
        frameTime._deltaTime      = deltaTime;
        frameTime._fixedDeltaTime = StepSeconds{ _params._fixedDeltaTime };
        // 상한을 넘긴 시간은 누적기가 버린다 — 시뮬레이션이 실시간보다 느려지는 쪽을 택한다.
        frameTime._fixedStepCount = static_cast<uint32>( _stepTimer.consume( deltaTime ).getCount() );
        return frameTime;
    }
} // namespace sw
