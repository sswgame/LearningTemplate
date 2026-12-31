/**
 * @file PeriodClock.h
 * @brief 경기 구간(전후반 · 쿼터)과 연장의 시계입니다. 죽은 공에서는 멈춥니다.
 * @details 점수는 모른다. 구간이 끝났을 때 다음 구간 · 연장 · 끝내기 가운데 무엇을 할지는 종목 규칙이 점수판(`MatchState`)을 보고 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 구간의 수와 길이입니다(종목 카탈로그가 읽는다). */
    REFLECT()
    struct SW_KIT_BASE_API PeriodRules
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        int32 _periodCount{ 0 };
        PROPERTY( Required, Min = 1.0, Units = s )
        Duration _periodLength{};
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _overtimeLength{}; ///< 0 이면 시간 제한 없이 다음 득점까지다
    };

    /**
     * @class PeriodClock
     * @brief 지금 구간의 번호와 남은 시간입니다. 고정 걸음으로만 흐릅니다.
     */
    REFLECT()
    class SW_KIT_BASE_API PeriodClock
    {
    public:
        REFLECT_BODY();

        /** @brief 첫 구간을 멈춘 채로 엽니다. */
        void initialize( const PeriodRules& rules );
        /** @brief 산 공입니다. 시계가 흐른다. */
        void resume() { _bRunning = SW_TRUE; }
        /** @brief 죽은 공입니다. 시계가 멈춘다. */
        void pause() { _bRunning = SW_FALSE; }
        /** @brief 한 걸음 흘립니다. 이 걸음에 구간이 끝났으면 true 이고 시계는 멈춘다. */
        [[nodiscard]] bool update( StepSeconds step );
        /** @brief 정규 구간이 남았으면 다음 구간을 멈춘 채로 엽니다. 마지막 구간 뒤나 연장이면 false 입니다. */
        [[nodiscard]] bool tryStartNextPeriod();
        /** @brief 연장을 멈춘 채로 엽니다. */
        void startOvertime();

        int32 getPeriod() const { return _period; }
        bool  isOvertime() const { return _bOvertime == SW_TRUE; }
        bool  isRunning() const { return _bRunning == SW_TRUE; }
        /** @brief 이 구간의 남은 시간(초)입니다. 시간 제한 없는 연장이면 0 입니다. */
        float32 getRemaining() const { return _remaining.getRemaining(); }

    private:
        PROPERTY( NoSave )
        PeriodRules _rules{};
        PROPERTY( RuntimeState )
        Countdown _remaining{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _period{ 0 }; ///< 0 부터. 연장은 마지막 정규 구간의 번호를 잇는다
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bRunning{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bOvertime{ SW_FALSE };
    };
} // namespace sw
