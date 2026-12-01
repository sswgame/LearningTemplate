#include "pch.h"

#include "GameFramework/Runtime/Foundation/GameMode/MatchGameModeComponent.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Time/Countdown.h"

#include "GameFramework/Runtime/Foundation/Minigame/MinigameSubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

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
        : _resultHoldSeconds{ resultHoldSeconds }
        , _matchResult{ MatchResult::Ongoing }
        , _resultHoldLeft{ 0.0f }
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

    void MatchGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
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

    void MatchGameModeComponent::endMatch( MatchResult result )
    {
        SW_ASSERT( result != MatchResult::Ongoing && isMatchEnded() == false );
        _matchResult    = result;
        _resultHoldLeft = static_cast<float32>( _resultHoldSeconds.toSeconds() );
        if ( _resultHoldSeconds <= Duration::zero() )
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
