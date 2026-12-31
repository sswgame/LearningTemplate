/**
 * @file SportsGameModeComponent.h
 * @brief 두 팀이 겨루는 스포츠 디렉터의 바탕입니다. 팀 표에서 두 팀을 고르고, 점수판에 보일 값을 한 형식으로 냅니다.
 * @details 규칙 한 판(`<종목>Match`)과 그 저장은 종목 디렉터가 든다. 종목마다 다른 것은 규칙이고, 팀 고르기와 점수판 모양은 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/array.h"
#include "Core/Container/span.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsSide.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 점수판에 보일 값입니다. */
    struct SportsBoard
    {
        array<int32, SportsSide::kCount> _arrScore{};
        float32                          _remaining{ 0.0f }; ///< 이 구간의 남은 초(시간 제한이 없으면 0)
        int32                            _period{ 0 };       ///< 0 부터
        uint8                            _bOvertime{ SW_FALSE };
    };

    /**
     * @class SportsGameModeComponent
     * @brief 팀 표에서 고른 두 팀을 쥔 한 판입니다. 자동 플레이면 안방 팀의 사람 자리도 봇이 몹니다.
     */
    REFLECT( Abstract, Category = "Sports", DisplayName = "Sports Game Mode", Tooltip = "Base of the sports game modes: picks the two teams from the team catalog and reports the scoreboard" )
    class SW_KIT_BASE_API SportsGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        ~SportsGameModeComponent() override;

        bool isAcceptingInput() const override { return isAwaitingPlayerCommand(); }
        /** @brief 점수판에 보일 지금 값입니다. */
        virtual SportsBoard computeBoard() const = 0;
        /** @brief 쪽 @p side(`SportsSide`)의 팀 정의입니다. 열린 판에서만 부른다. */
        const SportsTeamDef& getTeam( int32 side ) const;

        FUNCTION( Watch = "Sports.HomeScore", Tooltip = "Score of the home team (the local player's side)" )
        int32 getHomeScore() const { return computeBoard()._arrScore[SportsSide::kHome]; }
        FUNCTION( Watch = "Sports.AwayScore", Tooltip = "Score of the away team" )
        int32 getAwayScore() const { return computeBoard()._arrScore[SportsSide::kAway]; }

    protected:
        explicit SportsGameModeComponent( GameObject& owner );

        /** @brief 팀 표를 받아 두 팀이 @p playerCount 명을 내보낼 수 있는지 봅니다(`SportsTeamCatalog::validateTeam`). 못 하면 까닭을 로그에 남기고 false 입니다. */
        [[nodiscard]] bool bindTeams( int32 playerCount, vector_reference<const utf8* const> listStatName );

    private:
        PROPERTY( Required, Category = "Teams", DisplayName = "Home Team", Tooltip = "Team id in the sports team catalog played by the local player" )
        hashed_string _homeTeam{};
        PROPERTY( Required, Category = "Teams", DisplayName = "Away Team", Tooltip = "Team id in the sports team catalog played by bots" )
        hashed_string _awayTeam{};

        BoundAssetRef<SportsTeamCatalog> _pTeams;
    };
} // namespace sw
