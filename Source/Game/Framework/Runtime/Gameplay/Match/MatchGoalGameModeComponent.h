/**
 * @file MatchGoalGameModeComponent.h
 * @brief 씬 데이터가 적은 승 · 패 조건으로 판을 끝내는 디렉터입니다. 끝이 없는 디렉터(농장 · 서부)의 씬에 붙이면 목표가 있는 미니게임이 됩니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MatchGoalGameModeComponent
     * @brief 조건식 둘을 걸음마다 보고 `finishMatch` 를 부릅니다. 판 상태(`GameStateComponent`)와 같은 오브젝트의 맨 뒤에 붙입니다(판 상태를 여는 디렉터보다 뒤).
     * @details 조건은 월드 플래그 · 달력(`season` · `date` · `dayOfSeason` · `phase`) · 날씨(`weather`)와 플레이어의 상태(`money` · `wanted` · `reputation` · `questDone`)를 읽는다.
     *          지난 판의 깃발로 바로 이기지 않는다 — 판 상태가 새로 열릴 때 플래그를 비우고(`GameStateComponent::initialize`), 저장한 판을 이을 때만 되돌린다. 디렉터는 깃발을 지우지 않는다.
     */
    REFLECT( Category = "Match", DisplayName = "Match Goal Game Mode", Tooltip = "Finishes the minigame when the win or the lose condition becomes true; place it last on the game state object" )
    class SW_GAME_API MatchGoalGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit MatchGoalGameModeComponent( GameObject& owner );
        ~MatchGoalGameModeComponent() override = default;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        PROPERTY( Required, Category = "Match Goal", DisplayName = "Win When", Tooltip = "Condition that wins the match (flags, money >= n, wanted == 0, date(...))", Meta = "NotLocalizable" )
        string _winWhen{};
        PROPERTY( Category = "Match Goal", DisplayName = "Lose When", Tooltip = "Condition that loses the match (date(fromSeason=..., fromDay=n)); empty never loses", Meta = "NotLocalizable" )
        string _loseWhen{};

        PROPERTY( NoSave )
        ConditionExpr _winCondition{};
        PROPERTY( NoSave )
        ConditionExpr _loseCondition{};
    };
} // namespace sw
