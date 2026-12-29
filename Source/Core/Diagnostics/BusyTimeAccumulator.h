/**
 * @file BusyTimeAccumulator.h
 * @brief 일이 하나라도 진행 중이던 벽시계 시간을 쌓아 셉니다.
 * @details 여러 스레드가 겹쳐 일해도 겹친 구간은 한 번만 센다(구간의 합집합). 일의 시간 합을 세면 병렬 컴파일 넷이 1 초를 4 초로 센다.
 *          자동화의 시나리오 시한이 셰이더 컴파일 시간을 빼는 데 쓴다 — 빈 캐시의 첫 실행이 일하는 중에 시한으로 지지 않게
 *          (언리얼 자동화도 셰이더 컴파일을 기다리는 동안을 테스트 시간으로 보지 않는다: `FShaderCompilingManager::FinishAllCompilation`).
 *          시각은 부르는 쪽이 넘긴다(`MonotonicClock::now()`). 테스트가 시각을 고정한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Time/Duration.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /**
     * @class BusyTimeAccumulator
     * @brief `begin` ~ `end` 구간의 합집합 길이를 셉니다(스레드 안전). 파일 머리말 참고.
     */
    class BusyTimeAccumulator
    {
    public:
        BusyTimeAccumulator()
            : _mutex{}
            , _activeCount{ 0 }
            , _busySince{ 0 }
            , _busy{}
        {
        }

        /** @brief 일 하나를 시작합니다. 진행 중인 일이 없었으면 바쁜 구간이 이때 시작합니다. */
        void begin( MonotonicNanoseconds now )
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( _activeCount++ == 0 )
                _busySince = now;
        }

        /** @brief 일 하나를 끝냅니다. 마지막 일이었으면 바쁜 구간을 닫아 더합니다. */
        void end( MonotonicNanoseconds now )
        {
            scoped_lock<mutex> lock{ _mutex };
            SW_ASSERT( _activeCount > 0 ); // begin 없는 end
            if ( --_activeCount == 0 )
                _busy += now - _busySince;
        }

        /** @brief 지금까지 바빴던 길이입니다. 진행 중인 구간은 @p now 까지 셉니다. 어느 표시 뒤의 길이는 두 값의 차이다. */
        [[nodiscard]] Duration getBusy( MonotonicNanoseconds now ) const
        {
            scoped_lock<mutex> lock{ _mutex };
            return _activeCount > 0 ? _busy + ( now - _busySince ) : _busy;
        }

    private:
        mutable mutex                   _mutex;
        uint32 _activeCount             SW_GUARDED_BY( _mutex ); ///< 진행 중인 일 수
        MonotonicNanoseconds _busySince SW_GUARDED_BY( _mutex ); ///< 지금 바쁜 구간이 시작한 시각(진행 중일 때만 뜻이 있다)
        Duration _busy                  SW_GUARDED_BY( _mutex ); ///< 닫힌 바쁜 구간의 합
    };

    /**
     * @class ScopedBusyTime
     * @brief 범위 동안 일 하나를 `BusyTimeAccumulator` 에 셉니다. 끝을 잊는 길이 없게 begin · end 를 짝짓는다.
     */
    class ScopedBusyTime
    {
    public:
        explicit ScopedBusyTime( BusyTimeAccumulator& clock )
            : _clock{ clock }
        {
            _clock.begin( MonotonicClock::now() );
        }
        ~ScopedBusyTime() { _clock.end( MonotonicClock::now() ); }
        ScopedBusyTime( const ScopedBusyTime& )            = delete;
        ScopedBusyTime& operator=( const ScopedBusyTime& ) = delete;

    private:
        BusyTimeAccumulator& _clock;
    };
} // namespace sw
