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

        explicit LaneBattleGameModeComponent( GameObject& owner );
        ~LaneBattleGameModeComponent() override;

        /** @brief 이 화면이 모는 챔피언 번호입니다. 혼자 하면 0 번입니다. */
        virtual int32 getLocalPlayer() const { return 0; }
        /** @brief 플레이어의 명령입니다. 판이 거절하면 false 입니다. */
        [[nodiscard]] virtual bool submitPlayerCommand( LaneCommand command );
        /** @brief 열린 판입니다. */
        const LaneBattleMatch& getMatch() const { return _match; }
        FUNCTION( Watch = "LaneBattle.Bans", Tooltip = "Champions banned in the draft" )
        int32 getBanCount() const { return static_cast<int32>( _match.getDraft().getBans().size() ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;
        /** @brief 판을 @p frameTime 만큼 흘립니다. 결과 처리는 `updateMatch` 가 합니다. 넷 클라이언트는 서버가 알린 걸음까지만 흘립니다. */
        virtual void advanceMatch( GameSeconds frameTime );
        /** @brief 넷 디렉터가 서버 명령을 다시 넣는 판입니다. */
        LaneBattleMatch& getMutableMatch() { return _match; }

    private:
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
    };
} // namespace sw
