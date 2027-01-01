/**
 * @file GolfGameModeComponent.h
 * @brief 골프 키트(`Game_Golf`)의 디렉터 — 한 판(`GolfMatch`)을 열고, 안방 팀의 첫 선수는 사람이, 원정 팀의 첫 선수는 봇이 칩니다.
 * @details 입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_Golf` 의 `GolfViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다. 자동 플레이면 안방 팀도 봇이 친다.
 *          홀 좌표는 절대 자리(홀마다의 원점)다. 이기면 `win`(상금), 아니면 `lose` · `draw` 로 미니게임을 끝낸다.
 *          점수판의 점수는 타수의 합이라 적은 쪽이 앞선 것이다.
 *          시나리오: `dev/automation/golf/golf_win.scenario.xml` · `golf_loss.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/GolfCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/Golf/GolfMatch.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/Component/SportsGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class GolfGameModeComponent
     * @brief 판 열기 → 걸음 → 사건 소리 → 결과를 진행합니다. 사람은 안방 팀 하나를 친다.
     */
    REFLECT( Category = "Golf", DisplayName = "Golf Game Mode", Tooltip = "Runs one stroke play golf match: the home player from input commands, the away player by a bot; the lower stroke total wins" )
    class SW_KIT_API GolfGameModeComponent : public SportsGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit GolfGameModeComponent( GameObject& owner );
        ~GolfGameModeComponent() override;

        /** @brief 쪽 @p side(`SportsSide`)의 이번 프레임 입력입니다. 입력을 받지 않는 때이거나 사람이 치지 않는 쪽이면 false 입니다. */
        [[nodiscard]] bool submitPlayerInput( int32 side, const GolfInput& input );

        /** @brief 열린 판입니다. 클라이언트 뷰는 열린 판에서만 돈다. */
        const GolfMatch&   getMatch() const { return _match; }
        const GolfCatalog& getCatalog() const { return *_pCatalog; }
        SportsBoard        computeBoard() const override;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               applyAutoPlay( bool bAutoPlay ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 카탈로그와 두 팀으로 판을 준비합니다(시작은 하지 않는다). 난이도 이름이 표에 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool initializeMatch( GolfMatch& outMatch ) const;
        /** @brief 판의 사건을 소리와 로그로 냅니다. */
        void reportEvents();

    private:
        PROPERTY( Required, Category = "Match", DisplayName = "Difficulty", Tooltip = "Bot id in the golf catalog used by the bot of this match" )
        hashed_string _difficulty{};
        PROPERTY( Required, Category = "Sound", DisplayName = "GolfEventType Sounds", Tooltip = "Sound event per GolfEventType; an empty value is silent (every key must be written)" )
        EnumArray<GolfEventType, hashed_string> _arrEventSound;

        BoundAssetRef<GolfCatalog> _pCatalog;
        PROPERTY( CustomSave )
        GolfMatch _match; ///< 같은 카탈로그와 팀으로 준비한 새 판에 읽는다(valueInitialized)
        PROPERTY( NoSave )
        vector<GolfEvent> _listEvent;
        PROPERTY( NoSave )
        EnumArray<GolfEventType, int32> _arrHomeEventCount{}; ///< 안방 팀의 사건을 종류마다 센 수
    };
} // namespace sw
