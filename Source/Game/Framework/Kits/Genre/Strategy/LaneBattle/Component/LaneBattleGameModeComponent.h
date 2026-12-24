/**
 * @file LaneBattleGameModeComponent.h
 * @brief 공격로 대전 키트의 디렉터입니다. 판(`LaneBattleMatch`)을 고정 걸음으로 흘리고, 0 번 챔피언의 입력을 명령으로 넘기고, 본진이 무너지면 결과를 냅니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Time/FixedStepTimer.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleMatch.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class LaneBattleGameModeComponent
     * @brief 0 번 챔피언이 플레이어이고 나머지는 봇입니다. 저장 · 복원은 씨앗 · 걸음 수 · 명령 기록을 다시 흘려 합니다.
     */
    REFLECT( Category = "LaneBattle", DisplayName = "Lane Battle Game Mode", Tooltip = "Runs one lane battle match: ban and pick, then the fight until a nexus falls; champion 0 from input commands, the rest by bots" )
    class SW_KIT_API LaneBattleGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kPlayer = 0;

        explicit LaneBattleGameModeComponent( GameObject& owner );
        ~LaneBattleGameModeComponent() override;

        /** @brief 플레이어의 명령입니다. 판이 거절하면 false 입니다. */
        [[nodiscard]] bool submitPlayerCommand( LaneCommand command );
        bool               isAcceptingInput() const override { return isStarted() && _match.getPhase() != LanePhase::Ended; }
        /** @brief 열린 판입니다. */
        const LaneBattleMatch& getMatch() const { return _match; }

        FUNCTION( Watch = "LaneBattle.Phase", Tooltip = "LanePhase of the lane battle" )
        int32 getPhaseIndex() const { return static_cast<int32>( _match.getPhase() ); }
        FUNCTION( Watch = "LaneBattle.Bans", Tooltip = "Champions banned in the draft" )
        int32 getBanCount() const { return static_cast<int32>( _match.getDraft().getBans().size() ); }
        FUNCTION( Watch = "LaneBattle.Units", Tooltip = "Living units on the field" )
        int32 countLivingUnits() const;
        FUNCTION( Watch = "LaneBattle.PlayerLevel", Tooltip = "Level of the player champion" )
        int32 getPlayerLevel() const { return _match.getChampions().empty() ? 0 : _match.getChampions()[kPlayer]._level; }
        FUNCTION( Watch = "LaneBattle.PlayerItems", Tooltip = "Items the player champion holds" )
        int32 getPlayerItemCount() const { return _match.getChampions().empty() ? 0 : _match.getChampions()[kPlayer]._items.getTotalCount(); }
        FUNCTION( Watch = "LaneBattle.Kills", Tooltip = "Champion kills of both teams" )
        int32 countKills() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        PROPERTY( Required, Category = "Data", DisplayName = "Lane Battle Data", Tooltip = "Champions, abilities, items, units and map placement" )
        AssetRef<LaneBattleCatalog> _dataPath{};
        PROPERTY( Category = "Match", DisplayName = "Seed", Tooltip = "Seed of the draft timeouts and the bots (not 0)", Min = 1 )
        uint32 _seed{ 7 };
        PROPERTY( Category = "Match", DisplayName = "Player Bot", Tooltip = "The computer also plays champion 0" )
        uint8 _bPlayerBot{ 0 };

        BoundAssetRef<LaneBattleCatalog> _pCatalog{};
        PROPERTY( Transient )
        LaneBattleMatch _match{};
        PROPERTY( RuntimeState )
        FixedStepTimer _timer{ LaneBattleMatch::kStep, 0.5f };
    };
} // namespace sw
