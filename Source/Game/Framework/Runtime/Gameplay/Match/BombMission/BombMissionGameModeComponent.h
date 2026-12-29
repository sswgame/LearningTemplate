/**
 * @file BombMissionGameModeComponent.h
 * @brief 폭파 미션의 디렉터입니다. 같은 오브젝트의 지점(`BombSiteComponent`)이 승부를 내면 미니게임을 끝냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BombMissionGameModeComponent
     * @brief 지점의 매치 승자를 플레이어 팀의 승패로 옮깁니다. 라운드 규칙은 지점이 갖습니다.
     */
    REFLECT( Category = "Match", DisplayName = "Bomb Mission Game Mode", Tooltip = "Finishes the minigame when the bomb site on this object has a match winner" )
    class SW_GAME_API BombMissionGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit BombMissionGameModeComponent( GameObject& owner );
        ~BombMissionGameModeComponent() override = default;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        friend struct BombMissionGameModeComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 매치 승자 @p matchWinner 를 @p playerTeam 의 결과로 옮깁니다. 승자가 없으면 `Ongoing` 입니다. */
        static MatchResult toTeamResult( int32 matchWinner, int32 playerTeam )
        {
            if ( matchWinner == kNoTeam )
                return MatchResult::Ongoing;
            return matchWinner == playerTeam ? MatchResult::Win : MatchResult::Lose;
        }

    private:
        PROPERTY( Category = "Bomb Mission", DisplayName = "Player Team", Tooltip = "Team of the person playing (0 attacks first)", Min = 0, Max = 1 )
        int32 _playerTeam{ 0 };
    };
} // namespace sw
