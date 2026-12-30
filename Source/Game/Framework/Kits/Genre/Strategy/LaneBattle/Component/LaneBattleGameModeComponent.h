/**
 * @file LaneBattleGameModeComponent.h
 * @brief 공격로 대전 키트의 디렉터입니다. 판(`LaneBattleMatch`)을 고정 걸음으로 흘리고, 0 번 챔피언의 입력을 명령으로 넘기고, 본진이 무너지면 결과를 냅니다.
 * @details 넷 세션이 열려 있으면 서버(리슨 호스트)가 판의 정본이다(가드 · 패리 판정 포함). 호스트는 0 번, 원격 클라이언트는 서버가 앉힌 자리(`findSeat`)를 몬다. 클라이언트의 명령은
 *          서버가 검사해 받아들인 것만 양쪽 판에 들어가고, 클라이언트는 받은 기록을 그 걸음에 다시 넣는다(`LaneBattleNetSession`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Time/FixedStepTimer.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleMatch.h"
#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleNetSession.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class LaneBattleGameModeComponent
     * @brief 0 번 챔피언이 플레이어이고 나머지는 봇입니다. 저장 · 복원은 씨앗 · 걸음 수 · 명령 기록을 다시 흘려 합니다.
     */
    REFLECT( Category = "LaneBattle", DisplayName = "Lane Battle Game Mode", Tooltip = "Runs one lane battle match: ban and pick, then the fight until a nexus falls; champion 0 from input commands, the rest by bots. With an open net session the host is the authority and each client controls one champion, seated on alternating teams" )
    class SW_KIT_API LaneBattleGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit LaneBattleGameModeComponent( GameObject& owner );
        ~LaneBattleGameModeComponent() override;

        /** @brief 넷 처리기를 닫고 판을 끝냅니다. */
        void onEndPlay() override;

        /** @brief 이 화면이 모는 챔피언 번호입니다. 혼자 하거나 호스트면 0 번이고, 넷 클라이언트면 서버가 앉힌 자리입니다. */
        int32 getLocalPlayer() const { return _session.isClient() ? _session.getLocalSlot() : 0; }
        /** @brief 플레이어의 명령입니다. 판이 거절하면 false 입니다. 넷 클라이언트의 명령은 서버로 가고, 서버가 받아들인 뒤에 판에 들어온다. */
        [[nodiscard]] bool submitPlayerCommand( LaneCommand command );
        /** @brief 열린 판입니다. */
        const LaneBattleMatch& getMatch() const { return _match; }
        FUNCTION( Watch = "LaneBattle.Bans", Tooltip = "Champions banned in the draft" )
        int32 getBanCount() const { return static_cast<int32>( _match.getDraft().getBans().size() ); }
        /** @brief 넷 판에서 원격 플레이어의 명령이 판에 들어간 수입니다(서버 · 클라이언트 같다). */
        FUNCTION( Watch = "LaneBattleNet.RemoteCommands", Tooltip = "Commands of the remote player the match accepted" )
        int32 countRemoteCommands() const { return LaneBattleNetSession::countRemoteCommands( _match ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 판을 @p frameTime 만큼 흘립니다. 결과 처리는 `updateMatch` 가 합니다. 넷 클라이언트는 서버가 알린 걸음까지만 흘립니다. */
        void advanceMatch( GameSeconds frameTime );
        /** @brief 플레이어 챔피언을 봇이 모는지를 설정 · 자동 플레이에 맞춥니다. 판이 거절하면 false 입니다. */
        [[nodiscard]] bool applyPlayerBot();

    private:
        PROPERTY( Required, Category = "Data", DisplayName = "Lane Battle Data", Tooltip = "Champions, abilities, items, units and map placement" )
        AssetRef<LaneBattleCatalog> _dataPath{};
        PROPERTY( Category = "Match", DisplayName = "Player Bot", Tooltip = "The computer also plays champion 0" )
        uint8 _bPlayerBot{ 0 };

        PROPERTY( RuntimeState )
        FixedStepTimer                   _timer{ LaneBattleMatch::kStep, 0.5f };
        BoundAssetRef<LaneBattleCatalog> _pCatalog{};
        PROPERTY( NoSave )
        LaneBattleMatch _match{};
        PROPERTY( NoSave )
        LaneBattleNetSession _session{}; ///< 넷 세션이 열렸을 때의 처리기. 판 상태가 아니라 세이브에 싣지 않는다
    };
} // namespace sw
