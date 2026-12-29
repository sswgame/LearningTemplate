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

    MatchGameModeComponent::MatchGameModeComponent( GameObject& owner )
        : MatchGameModeComponent( owner, MatchGameModeComponentInternal::kDefaultResultHoldSeconds )
    {
    }

    MatchGameModeComponent::MatchGameModeComponent( GameObject& owner, Duration resultHoldSeconds )
        : GameModeComponent{ owner }
        , _resultHold{ resultHoldSeconds }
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

    MatchResult MatchGameModeComponent::computeTeamResult( const optional<int32>& winningTeam, int32 localTeam )
    {
        if ( winningTeam.has_value() == false )
            return MatchResult::Draw;
        return *winningTeam == localTeam ? MatchResult::Win : MatchResult::Lose;
    }

    void MatchGameModeComponent::collectMinigameResult( vector<MinigameResultValue>& outListValue ) const
    {
        if ( _matchResult == MatchResult::Win )
            MinigameResultValue::addMoney( outListValue, _winReward );
        collectExtraResult( outListValue );
    }

    void MatchGameModeComponent::updateGame( GameSeconds frameTime )
    {
        if ( isMatchEnded() == false )
        {
            applyAutoPlay( isAutoPlayOn() );
            updateMatch( frameTime );
            return;
        }
        if ( _resultHoldLeft.update( frameTime ) ) // 다 된 걸음에 한 번만 true 다
            finishMinigame();
    }

    void MatchGameModeComponent::finishMatch( MatchResult result )
    {
        SW_ASSERT( result != MatchResult::Ongoing && isMatchEnded() == false );
        _matchResult = result;
        _resultHoldLeft.start( _resultHold );
        getSoundQueue().queueEvent( result == MatchResult::Win ? _wonSound : _lostSound );
        if ( _resultHold <= Duration::zero() )
            finishMinigame();
    }

    void MatchGameModeComponent::finishMinigame()
    {
        MinigameSubsystem* const pFlow = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
        if ( pFlow != nullptr && pFlow->isObserving() )
            return; // 서버의 판을 보는 클라이언트다 — 끝내는 것은 서버가 정한다
        if ( pFlow == nullptr || pFlow->findActiveDefinition() == nullptr )
        {
            SW_LOG_ERROR_ID( "GameMode.FinishWithoutMinigame", "GameMode '%#' finishes with result '%#' but no minigame is active - only a minigame director ends a minigame",
                             getTypeName().c_str(), findResultName( _matchResult ) );
            return;
        }
        // 바탕 디렉터의 결과로 그 위에 얹힌 미니게임을 끝내지 않는다.
        if ( MinigameSubsystem::isInMinigame( pFlow->getStack().findTop()->_returnPoint, getOwner() ) == false )
        {
            SW_LOG_ERROR_ID( "GameMode.FinishUnderAnotherMinigame", "GameMode '%#' 의 판이 결과 '%#' 로 끝났지만 맨 위 미니게임 '%#' 의 디렉터가 아니다 - 그 미니게임을 끝내지 않는다", getTypeName().c_str(),
                             findResultName( _matchResult ), pFlow->findActiveDefinition()->_name.c_str() );
            return;
        }
        pFlow->requestLeave( hashed_string( findResultName( _matchResult ) ) );
    }
} // namespace sw
