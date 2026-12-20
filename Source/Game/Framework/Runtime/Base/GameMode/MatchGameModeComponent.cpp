#include "pch.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Time/Countdown.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct MatchGameModeComponentInternal
        {
            static constexpr Duration kDefaultResultHoldSeconds = Duration::fromSeconds( 3 );
        };
    } // namespace
} // namespace sw

namespace sw
{
    MatchGameModeComponent::MatchGameModeComponent()
        : MatchGameModeComponent( MatchGameModeComponentInternal::kDefaultResultHoldSeconds )
    {
    }

    MatchGameModeComponent::MatchGameModeComponent( Duration resultHoldSeconds )
        : _resultHold{ resultHoldSeconds }
        , _minigameResultPort{}
    {
    }

    MatchGameModeComponent::~MatchGameModeComponent() = default;

    const utf8* MatchGameModeComponent::findResultName( MatchResult result )
    {
        switch ( result )
        {
            case MatchResult::Win:
                return kWinResult;
            case MatchResult::Lose:
                return kLoseResult;
            case MatchResult::Draw:
                return kDrawResult;
            case MatchResult::Fled:
                return kFledResult;
            case MatchResult::Ongoing:
                break;
        }
        return "";
    }

    void MatchGameModeComponent::collectMinigameResult( vector<MinigameResultValue>& outListValue ) const
    {
        if ( _matchResult == MatchResult::Win )
            MinigameResultValue::addMoney( outListValue, _winReward );
        collectExtraResult( outListValue );
    }

    void MatchGameModeComponent::MinigameResultPort::collectMinigameResult( vector<MinigameResultValue>& outListValue ) const
    {
        getPortOwner<const MatchGameModeComponent>( *this, offsetof( MatchGameModeComponent, _minigameResultPort ) ).collectMinigameResult( outListValue );
    }

    void MatchGameModeComponent::updateGame( GameSeconds frameTime )
    {
        if ( isMatchEnded() == false )
        {
            updateMatch( frameTime );
            return;
        }
        Countdown resultHold;
        resultHold._remaining = _resultHoldLeft;                // 남은 시간 누적을 이어 받는다(늦음까지)
        const bool bHeld      = resultHold.update( frameTime ); // 다 된 걸음에 한 번만 true 다
        _resultHoldLeft       = resultHold._remaining;
        if ( bHeld )
            finishMinigame();
    }

    void MatchGameModeComponent::finishMatch( MatchResult result )
    {
        SW_ASSERT( result != MatchResult::Ongoing && isMatchEnded() == false );
        _matchResult    = result;
        _resultHoldLeft = _resultHold.toSecondsFloat32();
        getSoundQueue().queueEvent( result == MatchResult::Win ? _wonSound : _lostSound );
        if ( _resultHold <= Duration::zero() )
            finishMinigame();
    }

    void MatchGameModeComponent::finishMinigame()
    {
        MinigameSubsystem* const pFlow = game::findSubsystem<MinigameSubsystem>();
        if ( pFlow != nullptr && pFlow->isObserving() )
            return; // 서버의 판을 보는 클라이언트다 — 끝내는 것은 서버가 정한다
        if ( pFlow == nullptr || pFlow->findActiveDefinition() == nullptr )
        {
            SW_LOG_ERROR_ID( "GameMode.FinishWithoutMinigame", "GameMode '%#' finishes with result '%#' but no minigame is active - only a minigame director ends a minigame",
                             getTypeName().c_str(), findResultName( _matchResult ) );
            return;
        }
        vector<MinigameResultValue> listValue;
        collectMinigameResult( listValue );
        pFlow->requestLeave( hashed_string( findResultName( _matchResult ) ), std::move( listValue ) );
    }
} // namespace sw
