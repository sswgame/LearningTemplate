/**
 * @file BasketballGameModeComponent.h
 * @brief 농구 3대3 키트(`Game_Basketball`)의 디렉터 — 한 판(`BasketballMatch`)을 열고, 안방 팀의 조작 선수는 사람이, 나머지는 봇이 몹니다.
 * @details 입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_Basketball` 의 `BasketballViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다. 자동 플레이면 안방 팀도 봇이 몬다.
 *          코트 좌표는 절대 자리(가운데가 원점)다. 이기면 `win`(상금), 아니면 `lose` · `draw` 로 미니게임을 끝낸다.
 *          시나리오: `dev/automation/basketball/basketball_win.scenario.xml` · `basketball_loss.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Sports/Basketball/BasketballCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/Basketball/BasketballMatch.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/Component/SportsGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BasketballGameModeComponent
     * @brief 판 열기 → 걸음 → 사건 소리 → 결과를 진행합니다. 사람은 안방 팀 하나를 몬다.
     */
    REFLECT( Category = "Basketball", DisplayName = "Basketball Game Mode", Tooltip = "Runs one 3 on 3 half court basketball match: the home team's active player from input commands, everyone else by bots" )
    class SW_KIT_API BasketballGameModeComponent : public SportsGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit BasketballGameModeComponent( GameObject& owner );
        ~BasketballGameModeComponent() override;

        /** @brief 쪽 @p side(`SportsSide`)를 모는 참가자의 이번 프레임 입력입니다. 입력을 받지 않는 때이거나 사람이 몰지 않는 쪽이면 false 입니다. */
        [[nodiscard]] bool submitPlayerInput( int32 side, const BasketballInput& input );

        /** @brief 열린 판입니다. 클라이언트 뷰는 열린 판에서만 돈다. */
        const BasketballMatch&   getMatch() const { return _match; }
        const BasketballCatalog& getCatalog() const { return *_pCatalog; }
        SportsBoard              computeBoard() const override;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               applyAutoPlay( bool bAutoPlay ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 카탈로그와 두 팀으로 판을 준비합니다(시작은 하지 않는다). 난이도 이름이 표에 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool initializeMatch( BasketballMatch& outMatch ) const;
        /** @brief 판의 사건을 소리와 로그로 냅니다. */
        void reportEvents();

    private:
        PROPERTY( Required, Category = "Match", DisplayName = "Difficulty", Tooltip = "Bot id in the basketball catalog used by every bot of this match" )
        hashed_string _difficulty{};
        PROPERTY( Required, Category = "Sound", DisplayName = "BasketballEventType Sounds", Tooltip = "Sound event per BasketballEventType; an empty value is silent (every key must be written)" )
        EnumArray<BasketballEventType, hashed_string> _arrEventSound;

        BoundAssetRef<BasketballCatalog> _pCatalog;
        PROPERTY( CustomSave )
        BasketballMatch _match; ///< 같은 카탈로그와 팀으로 준비한 새 판에 읽는다(valueInitialized)
        PROPERTY( NoSave )
        vector<BasketballEvent> _listEvent;
        PROPERTY( NoSave )
        EnumArray<BasketballEventType, int32> _arrHomeEventCount{}; ///< 안방 팀의 사건을 종류마다 센 수
    };
} // namespace sw
