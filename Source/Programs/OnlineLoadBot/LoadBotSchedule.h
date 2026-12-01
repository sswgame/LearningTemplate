/**
 * @file LoadBotSchedule.h
 * @brief 봇 하나의 보낼 시각표입니다. 단계의 지연을 어느 시각부터 잴지와, 기다림(`wait`)이 끝나는 시각을 정합니다(감사 O-12).
 * @details - 닫힌 루프(`closed`): 기다림은 앞 응답을 받은 뒤부터 센다. 지연은 실제로 보낸 시각부터 잰다. 서버가 느려지면 봇도 덜 보내 지연이 숨는다(coordinated omission).
 *          - 열린 루프(`open`): 기다림은 앞 단계를 보내려던 시각부터 센다 — 보내는 간격이 서버 속도와 무관하다. 늦게 보낸 단계의 지연은 보내려던 시각부터 잰다.
 *            기다림 없이 이어지는 단계(로그인 뒤 채널 들기)는 앞 단계의 응답이 있어야 보낼 수 있으므로 실제로 보낸 시각부터 잰다.
 *          k6 의 `constant-arrival-rate` 실행기 · Gatling 의 열린 모델 · wrk2 의 보내려던 시각 기준 지연과 같다.
 *          - 봇 하나 안의 보내기 방식과 따로, 봇을 띄우는 시각표(도착률 실행기)는 `LoadBotArrivalSchedule` 이다.
 */
#pragma once
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /** @brief 시나리오의 보내기 방식입니다. 시나리오 `_pacing` 칸(`closed` · `open`, 필수). */
    enum class LoadBotPacing : uint8
    {
        Closed = 0, ///< 응답을 받은 뒤부터 기다림을 센다
        Open        ///< 보내려던 시각부터 기다림을 센다 — 지연은 보내려던 시각 기준
    };

    /**
     * @class LoadBotSchedule
     * @brief 봇 하나의 시각표입니다. 시각은 실행기 시계(`LoadBotRunner::getNow`)입니다.
     */
    class LoadBotSchedule
    {
    public:
        explicit LoadBotSchedule( LoadBotPacing pacing )
            : _target{}
            , _pacing{ pacing }
            , _bWaited{ SW_FALSE }
        {
        }

        /** @brief 봇이 시작하는 시각입니다. */
        void start( MonotonicNanoseconds now )
        {
            _target  = now;
            _bWaited = SW_FALSE;
        }

        /** @brief 기다림 @p wait 를 넣고 깨어날 시각을 돌려줍니다. 열린 루프는 보내려던 시각부터 세므로 이미 지난 시각일 수 있다(바로 보낸다). */
        MonotonicNanoseconds addWait( Duration wait, MonotonicNanoseconds now )
        {
            if ( _pacing == LoadBotPacing::Closed )
                return now + wait;
            _target += wait;
            _bWaited = SW_TRUE;
            return _target;
        }

        /** @brief 요청 단계를 시작합니다. 지연을 잴 기준 시각을 돌려줍니다. */
        MonotonicNanoseconds beginStep( MonotonicNanoseconds now )
        {
            if ( _pacing == LoadBotPacing::Closed )
                return now;
            const MonotonicNanoseconds anchor = _bWaited == SW_TRUE && _target < now ? _target : now;
            _target                           = anchor;
            _bWaited                          = SW_FALSE;
            return anchor;
        }

    private:
        MonotonicNanoseconds _target; ///< 마지막 단계를 보내려던 시각이다
        LoadBotPacing        _pacing;
        uint8                _bWaited; ///< 마지막 단계 뒤에 기다림이 있었다 — 다음 단계는 시각표의 시각에 보내려던 것이다
    };
} // namespace sw

namespace sw
{
    /**
     * @class LoadBotArrivalSchedule
     * @brief 도착률 실행기(`constant_arrival_rate`)의 도착 시각표입니다. 0 에 첫 도착, 그 뒤 `1 / 속도` 초마다 하나, 길이 안에서만 — 서버 속도와 무관하다(열린 모델).
     * @details k6 `constant-arrival-rate` 의 `rate` · `duration` 과 같다. 실행기가 틱마다 `computeDueCount` 만큼 봇을 띄우고, 풀(`<Load clients>`)이 모자라면 그 도착을 버린 수로 센다.
     *          받는 값은 실행 시작부터 지난 길이다(가짜 시계 테스트가 같은 값을 준다).
     */
    class LoadBotArrivalSchedule
    {
    public:
        LoadBotArrivalSchedule( int32 ratePerSecond, Duration duration )
            : _ratePerSecond{ ratePerSecond }
            , _totalCount{ static_cast<int64>( ratePerSecond ) * duration.toMilliseconds() / constant::time::kMillisecondsPerSecond }
        {
        }

        /** @brief 길이 동안 도착할 수입니다. */
        int64 getTotalCount() const { return _totalCount; }

        /** @brief 시작부터 @p elapsed 까지 도착했어야 할 수입니다(길이 안의 수를 넘지 않는다). */
        int64 computeDueCount( Duration elapsed ) const
        {
            if ( elapsed < Duration::zero() || _totalCount <= 0 )
                return 0;
            const int64 dueCount = elapsed.toMicroseconds() * _ratePerSecond / constant::time::kMicrosecondsPerSecond + 1; // 나노초로 곱하면 속도가 클 때 int64 를 일찍 넘는다
            return dueCount < _totalCount ? dueCount : _totalCount;
        }

    private:
        int32 _ratePerSecond;
        int64 _totalCount;
    };
} // namespace sw
