/**
 * @file AreaSurvivalGameModeComponent.h
 * @brief 구역 생존 키트의 디렉터입니다. 판(`AreaSurvivalMatch`)을 고정 걸음으로 흘리고, 0 번 생존자의 입력을 명령으로 넘기고, 순위가 나면 결과를 냅니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Time/FixedStepTimer.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalMatch.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AreaSurvivalGameModeComponent
     * @brief 0 번 생존자가 플레이어이고 나머지는 봇입니다. 저장 · 복원은 씨앗 · 걸음 수 · 명령 기록을 다시 흘려 합니다.
     */
    REFLECT( Category = "AreaSurvival", DisplayName = "Area Survival Game Mode", Tooltip = "Runs one area survival match: loot, craft and fight while areas become restricted; survivor 0 from input commands, the rest by bots" )
    class SW_KIT_API AreaSurvivalGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kPlayer = 0;

        explicit AreaSurvivalGameModeComponent( GameObject& owner );
        ~AreaSurvivalGameModeComponent() override;

        /** @brief 이 화면이 모는 생존자 번호입니다. 혼자 하면 0 번입니다. */
        virtual int32 getLocalPlayer() const { return kPlayer; }
        /** @brief 플레이어의 명령입니다. 판이 거절하면 false 입니다. */
        [[nodiscard]] virtual bool submitPlayerCommand( SurvivalCommand command );
        bool                       isAcceptingInput() const override { return isStarted() && _match.isEnded() == false; }
        /** @brief 열린 판입니다. */
        const AreaSurvivalMatch& getMatch() const { return _match; }

        FUNCTION( Watch = "AreaSurvival.Alive", Tooltip = "Living survivors" )
        int32 getAliveCount() const { return _match.countLiving(); }
        FUNCTION( Watch = "AreaSurvival.Restricted", Tooltip = "Areas that are restricted now" )
        int32 getRestrictedCount() const { return _match.countRestricted(); }
        FUNCTION( Watch = "AreaSurvival.PlayerItems", Tooltip = "Items in the player survivor's bag" )
        int32 getPlayerItemCount() const { return _match.getSurvivors().empty() ? 0 : _match.getSurvivors()[static_cast<size_t>( getLocalPlayer() )]._bag.getTotalCount(); }
        FUNCTION( Watch = "AreaSurvival.PlayerRank", Tooltip = "Final rank of the player team, 0 while it still stands" )
        int32 getPlayerRank() const { return _match.getSurvivors().empty() ? 0 : _match.getTeamRank( _match.getSurvivors()[static_cast<size_t>( getLocalPlayer() )]._team ); }
        FUNCTION( Watch = "AreaSurvival.PlayerHealth", Tooltip = "Health of the player survivor" )
        float32 getPlayerHealth() const { return _match.getSurvivors().empty() ? 0.0f : _match.getSurvivors()[static_cast<size_t>( getLocalPlayer() )]._health; }
        FUNCTION( Watch = "AreaSurvival.PlayerAttack", Tooltip = "Damage of one player hit with the worn weapon and its mastery" )
        float32 getPlayerAttack() const { return _match.getSurvivors().empty() ? 0.0f : _match.computeAttack( getLocalPlayer() ); }
        FUNCTION( Watch = "AreaSurvival.WildHealth", Tooltip = "Health of the wild animal given as key, 0 while it is down" )
        optional<float32> findWildHealth( const hashed_string& wildID ) const;

        // ---- 개발 명령(자동화 시나리오가 상황을 만든다) ----
        [[nodiscard]] FUNCTION( DevCommand = "areasurvival.give", Tooltip = "Put items in the player survivor's bag" ) bool devGive( const hashed_string& itemID, int32 count );
        [[nodiscard]] FUNCTION( DevCommand = "areasurvival.place", Tooltip = "Move a survivor to a map position" ) bool devPlace( int32 survivor, float32 x, float32 y );
        [[nodiscard]] FUNCTION( DevCommand = "areasurvival.hurt", Tooltip = "Take health from a survivor" ) bool devHurt( int32 survivor, float32 damage );
        [[nodiscard]] FUNCTION( DevCommand = "areasurvival.bots", Tooltip = "Let the computer play the other survivors (1) or leave them standing (0)" ) bool devSetBots( int32 enabled );

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

        /** @brief 판을 @p frameTime 만큼 흘립니다. 결과 처리는 `updateMatch` 가 합니다. 넷 클라이언트는 서버가 알린 걸음까지만 흘립니다. */
        virtual void advanceMatch( GameSeconds frameTime );
        /** @brief 넷 디렉터가 서버 명령을 다시 넣는 판입니다. */
        AreaSurvivalMatch& getMutableMatch() { return _match; }
        /** @brief 같은 카탈로그 · 씨앗으로 판을 처음부터 다시 엽니다. */
        [[nodiscard]] bool restartMatch() { return _match.initialize( *_pCatalog, *_pRecipes, *_pLoot, _seed ); }

    private:
        /** @brief 플레이어 생존자를 봇이 모는지를 설정 · 자동 플레이에 맞춥니다. 판이 거절하면 false 입니다. */
        [[nodiscard]] bool applyPlayerBot();

    private:
        PROPERTY( Required, Category = "Data", DisplayName = "Area Survival Data", Tooltip = "Areas, wild animals, gear and the restriction schedule" )
        AssetRef<AreaSurvivalCatalog> _dataPath{};
        PROPERTY( Required, Category = "Data", DisplayName = "Recipes", Tooltip = "Recipes that turn gathered materials into gear" )
        AssetRef<RecipeCatalog> _recipePath{};
        PROPERTY( Required, Category = "Data", DisplayName = "Loot Tables", Tooltip = "Loot tables of the chests and wild animals" )
        AssetRef<LootCatalog> _lootPath{};
        PROPERTY( Category = "Match", DisplayName = "Seed", Tooltip = "Seed of the chest placement and the loot (not 0)", Min = 1 )
        uint32 _seed{ 11 };
        PROPERTY( Category = "Match", DisplayName = "Player Bot", Tooltip = "The computer also plays survivor 0" )
        uint8 _bPlayerBot{ 0 };

        BoundAssetRef<AreaSurvivalCatalog> _pCatalog{};
        BoundAssetRef<RecipeCatalog>       _pRecipes{};
        BoundAssetRef<LootCatalog>         _pLoot{};
        PROPERTY( Transient )
        AreaSurvivalMatch _match{};
        PROPERTY( RuntimeState )
        FixedStepTimer _timer{ AreaSurvivalMatch::kStep, 0.5f };
    };
} // namespace sw
