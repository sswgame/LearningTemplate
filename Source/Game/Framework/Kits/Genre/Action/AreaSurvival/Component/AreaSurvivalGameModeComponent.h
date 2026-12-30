/**
 * @file AreaSurvivalGameModeComponent.h
 * @brief 구역 생존 키트의 디렉터입니다. 판(`AreaSurvivalMatch`)을 고정 걸음으로 흘리고, 0 번 생존자의 입력을 명령으로 넘기고, 순위가 나면 결과를 냅니다.
 * @details 넷 세션이 열려 있으면 서버(리슨 호스트)가 판의 정본이다. 호스트는 생존자 0, 원격 클라이언트는 서버가 앉힌 자리(`findSeat`)를 몬다. 클라이언트의 명령은 서버가 검사해
 *          받아들인 것만 양쪽 판에 들어가고, 클라이언트는 받은 기록을 그 걸음에 다시 넣는다(`AreaSurvivalNetSession`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Time/FixedStepTimer.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalMatch.h"
#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalNetSession.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AreaSurvivalGameModeComponent
     * @brief 0 번 생존자가 플레이어이고 나머지는 봇입니다. 저장 · 복원은 씨앗 · 걸음 수 · 명령 기록을 다시 흘려 합니다.
     */
    REFLECT( Category = "AreaSurvival", DisplayName = "Area Survival Game Mode", Tooltip = "Runs one area survival match: loot, craft and fight while areas become restricted; survivor 0 from input commands, the rest by bots. With an open net session the host is the authority and each client controls one survivor" )
    class SW_KIT_API AreaSurvivalGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kPlayer = 0;

        explicit AreaSurvivalGameModeComponent( GameObject& owner );
        ~AreaSurvivalGameModeComponent() override;

        /** @brief 넷 처리기를 닫고 판을 끝냅니다. */
        void onEndPlay() override;

        /** @brief 이 화면이 모는 생존자 번호입니다. 혼자 하거나 호스트면 0 번이고, 넷 클라이언트면 서버가 앉힌 자리입니다. */
        int32 getLocalPlayer() const { return _session.isClient() ? _session.getLocalSlot() : kPlayer; }
        /** @brief 플레이어의 명령입니다. 판이 거절하면 false 입니다. 넷 클라이언트의 명령은 서버로 가고, 서버가 받아들인 뒤에 판에 들어온다. */
        [[nodiscard]] bool submitPlayerCommand( SurvivalCommand command );
        /** @brief 열린 판입니다. */
        const AreaSurvivalMatch& getMatch() const { return _match; }

        FUNCTION( Watch = "AreaSurvival.PlayerRank", Tooltip = "Final rank of the player team, 0 while it still stands" )
        int32 getPlayerRank() const { return _match.getSurvivors().empty() ? 0 : _match.getTeamRank( _match.getSurvivors()[static_cast<size_t>( getLocalPlayer() )]._team ); }
        /** @brief 넷 판에서 원격 플레이어의 명령이 판에 들어간 수입니다(서버 · 클라이언트 같다). */
        FUNCTION( Watch = "AreaSurvivalNet.RemoteCommands", Tooltip = "Commands of the remote players the match accepted" )
        int32 countRemoteCommands() const { return AreaSurvivalNetSession::countRemoteCommands( _match ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 판을 @p frameTime 만큼 흘립니다. 결과 처리는 `updateMatch` 가 합니다. 넷 클라이언트는 서버가 알린 걸음까지만 흘립니다. */
        void advanceMatch( GameSeconds frameTime );
        /** @brief 같은 카탈로그 · 씨앗으로 판을 처음부터 다시 엽니다. */
        [[nodiscard]] bool restartMatch() { return _match.initialize( *_pCatalog, *_pRecipes, *_pLoot, getSeed() ); }
        /** @brief 플레이어 생존자를 봇이 모는지를 설정 · 자동 플레이에 맞춥니다. 판이 거절하면 false 입니다. */
        [[nodiscard]] bool applyPlayerBot();

    private:
        PROPERTY( Required, Category = "Data", DisplayName = "Area Survival Data", Tooltip = "Areas, wild animals, gear and the restriction schedule" )
        AssetRef<AreaSurvivalCatalog> _dataPath{};
        PROPERTY( Required, Category = "Data", DisplayName = "Recipes", Tooltip = "Recipes that turn gathered materials into gear" )
        AssetRef<RecipeCatalog> _recipePath{};
        PROPERTY( Required, Category = "Data", DisplayName = "Loot Tables", Tooltip = "Loot tables of the chests and wild animals" )
        AssetRef<LootCatalog> _lootPath{};
        PROPERTY( Category = "Match", DisplayName = "Player Bot", Tooltip = "The computer also plays survivor 0" )
        uint8 _bPlayerBot{ 0 };

        PROPERTY( RuntimeState )
        FixedStepTimer                     _timer{ AreaSurvivalMatch::kStep, 0.5f };
        BoundAssetRef<AreaSurvivalCatalog> _pCatalog{};
        BoundAssetRef<RecipeCatalog>       _pRecipes{};
        BoundAssetRef<LootCatalog>         _pLoot{};
        PROPERTY( NoSave )
        AreaSurvivalMatch _match{};
        PROPERTY( NoSave )
        AreaSurvivalNetSession _session{}; ///< 넷 세션이 열렸을 때의 처리기. 판 상태가 아니라 세이브에 싣지 않는다
    };
} // namespace sw
