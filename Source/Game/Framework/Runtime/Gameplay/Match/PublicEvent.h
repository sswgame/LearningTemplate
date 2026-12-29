/**
 * @file PublicEvent.h
 * @brief 지역 공동 이벤트입니다(데스티니 공개 이벤트). 지나가던 사람이 함께 시한 안에 목표를 채우고, 기여에 따라 보상 등급이 갈립니다.
 * @details 숨은 조건(`_bonusGoal`, 데스티니의 영웅 등급 조건)을 시한 안에 채우면 보상 등급이 하나 오릅니다. 참가 신청은 없고 기여한 사람이 참가자입니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 공동 이벤트 하나의 규칙입니다. */
    REFLECT()
    struct SW_GAME_API PublicEventRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = s )
        Duration _duration{ Duration::fromSeconds( 120 ) };
        PROPERTY( Min = 1 )
        int32 _goal{ 100 };
        PROPERTY( Min = 0, Tooltip = "Hidden side objective; 0 means the event has no bonus tier" )
        int32 _bonusGoal{ 0 };
        PROPERTY( Tooltip = "Contribution needed for reward tier 1, 2, 3 (ascending)" )
        vector<int32> _listTierContribution{};
    };

    /** @brief 이벤트의 단계입니다. */
    ENUM()
    enum class PublicEventPhase : uint8
    {
        Idle      ENUMERATOR( Text = "idle" ) = 0,
        Running   ENUMERATOR( Text = "running" ),
        Succeeded ENUMERATOR( Text = "succeeded" ),
        Failed    ENUMERATOR( Text = "failed" ),
    };

    /** @brief 참가자 한 명의 기여입니다. */
    REFLECT()
    struct SW_GAME_API PublicEventContribution
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        int32 _participant{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _amount{ 0 };
    };

    /** @brief 이벤트 하나의 진행입니다. */
    REFLECT()
    class SW_GAME_API PublicEvent
    {
    public:
        REFLECT_BODY();

        /** @brief 앞 판을 버리고 시작합니다. */
        void start( const PublicEventRules& rules );
        /** @brief 시간을 흘립니다. 시한이 지나면 실패합니다. */
        void update( GameSeconds frameTime );
        /** @brief 목표에 @p amount 를 더합니다. 도는 중이 아니면 아무것도 하지 않습니다. */
        void contribute( const PublicEventRules& rules, int32 participant, int32 amount );
        /** @brief 숨은 조건에 @p amount 를 더합니다. */
        void advanceBonus( const PublicEventRules& rules, int32 amount );

        PublicEventPhase getPhase() const { return _phase; }
        int32            getProgress() const { return _progress; }
        bool             isBonusEarned() const { return _bBonus; }
        float32          getRemainingSeconds() const { return _timeLeft.getRemaining(); }
        int32            getContribution( int32 participant ) const;
        /** @brief 성공한 이벤트에서 참가자의 보상 등급(0 = 없음)입니다. 숨은 조건을 채웠으면 하나 오릅니다. */
        int32 computeRewardTier( const PublicEventRules& rules, int32 participant ) const;

    private:
        PROPERTY( RuntimeState )
        vector<PublicEventContribution> _listContribution{};
        PROPERTY( RuntimeState )
        Countdown _timeLeft{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _progress{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _bonusProgress{ 0 };
        PROPERTY( RuntimeState )
        PublicEventPhase _phase{ PublicEventPhase::Idle };
        PROPERTY( RuntimeState )
        bool _bBonus{ false };
    };
} // namespace sw
