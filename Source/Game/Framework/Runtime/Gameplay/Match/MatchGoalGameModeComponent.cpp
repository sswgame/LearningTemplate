#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/MatchGoalGameModeComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCondition.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

namespace sw
{
    namespace
    {
        struct MatchGoalGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "MGOL" };
        };
    } // namespace

    MatchGoalGameModeComponent::MatchGoalGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
    {
    }

    bool MatchGoalGameModeComponent::startGame()
    {
        if ( requirePlayerState() == nullptr )
            return false;
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr || pState->isInitialized() == false )
        {
            SW_LOG_ERROR_ID( "MatchGoal.NeedsGameState", "'%#' 의 목표 디렉터 앞에 열린 GameStateComponent 가 없다 - 판 상태와 그것을 여는 디렉터 뒤에 붙인다", getOwnerName().c_str() );
            return false;
        }
        const bool bWinRead  = ConditionExpr::compile( _winWhen, getOwnerName().c_str(), _winCondition, GameFlags::makeNameResolver() );
        const bool bLoseRead = ConditionExpr::compile( _loseWhen, getOwnerName().c_str(), _loseCondition, GameFlags::makeNameResolver() );
        if ( bWinRead == false || bLoseRead == false )
            return false; // 까닭은 `compile` 이 남겼다
        if ( _winCondition.isEmpty() == false )
            return true;
        SW_LOG_ERROR_ID( "MatchGoal.NoWinCondition", "'%#' 의 목표 디렉터에 이기는 조건(_winWhen)이 없다", getOwnerName().c_str() );
        return false;
    }

    void MatchGoalGameModeComponent::updateMatch( GameSeconds /*frameTime*/ )
    {
        const GameStateComponent* const pState  = GameStateComponent::findOnOwner( *this );
        const GameObject* const         pPlayer = findPlayerState();
        if ( pState == nullptr || pPlayer == nullptr )
            return;
        ScheduleConditionContext calendar;
        calendar.fillFromClock( pState->getClock() );
        GameplayContext context;
        calendar.fillGameplayContext( context ); // 플래그 칸도 쓴다(빈 값) — 플레이어 문맥보다 먼저 채운다
        PlayerConditions::fill( *pPlayer, findManager(), context );
        // 같은 걸음에 둘 다 참이면 이긴다 — 기한 날에 목표를 채운 플레이어를 지게 하지 않는다. 빈 식은 참이라 지는 조건은 있을 때만 본다.
        if ( _winCondition.evaluate( context ) )
            finishMatch( MatchResult::Win );
        else if ( _loseCondition.isEmpty() == false && _loseCondition.evaluate( context ) )
            finishMatch( MatchResult::Lose );
    }

    void MatchGoalGameModeComponent::serializeGameState( StateIO& io )
    {
        // 디렉터가 따로 쥔 판 상태는 없다(조건이 읽는 값은 판 상태 · 플레이어의 것이다).
        io.header( MatchGoalGameModeComponentInternal::kStateFormat );
        if ( io.isOk() )
            io.end();
    }
} // namespace sw
