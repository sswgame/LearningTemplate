/**
 * @file SurvivorsGameModeComponent.h
 * @brief 서바이버 키트(`Game_Survivors`)의 디렉터 — 한 판(`SurvivorsRun`)을 진행합니다.
 * @details 명령은 `choose(자리)` · `reroll()` · `banish(자리)` · `setMoveInput` 넷이다. 죽으면 준비 화면으로 돌아가 영구 강화를 사고 다시 시작하며(미니게임은 계속),
 *          마지막 구간을 버티면 `win` 으로 끝낸다. 영구 강화 · 조건 · 인연 · 금화 · 죽은 횟수는 계정 진행 파일(`RunAccountProgress`)에 남아 다음에 이어진다.
 *          시나리오: `dev/game/automation/survivors/night_swarm.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/Survivors/SurvivorsRun.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SurvivorsGameModeComponent
     * @brief 준비 → 몰려오는 적 → 레벨 업 · 갈림길 → 죽음(대사) 또는 승리를 진행합니다.
     */
    REFLECT( Category = "Survivors", DisplayName = "Survivors Game Mode", Tooltip = "Runs a survivor roguelite run: auto attacking weapons, thousands of enemies, level up picks, branching segments and permanent upgrades" )
    class SW_KIT_API SurvivorsGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit SurvivorsGameModeComponent( GameObject& owner );
        ~SurvivorsGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 지금 단계의 @p slot 번째 자리를 고릅니다. */
        [[nodiscard]] bool choose( int32 slot );
        [[nodiscard]] bool reroll();
        [[nodiscard]] bool banish( int32 slot );
        /** @brief 이동 방향입니다(길이 1 이하). 다음 갱신까지 유지합니다. */
        void setMoveInput( const float2& move ) { _move = move; }

        // ---- 읽기 ----
        bool                isAcceptingInput() const override { return isAwaitingPlayerCommand(); }
        const SurvivorsRun& getRun() const { return _run; }
        int32               getMaxEnemyCount() const { return _rules._maxEnemyCount; }
        /** @brief 지금 @p slot 자리의 이름입니다(정의가 없으면 그 자리의 id — 시작 · 갈림길 종류 · 계속). 자리 밖이면 빈 글입니다. */
        string findSlotLabel( int32 slot ) const;
        /** @brief 쓰러진 동안 보일 대사입니다. 그 밖이면 빈 글입니다. */
        string findDialogueLine() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 단계가 바뀐 뒤의 일(소리 · 죽음 대사 · 승리 종료)을 합니다. */
        void settle( SurvivorsPhase before );
        /** @brief 저장한 계정 진행을 지금 판에 얹습니다. 진행 파일 이름이 틀렸으면 false 입니다. */
        FUNCTION( TestCallable )
        [[nodiscard]] bool openProgress();
        /** @brief 계정 진행을 파일에 씁니다(이 실행이 거절한 파일은 `PlayerStatsSubsystem` 이 막아 덮지 않는다). */
        FUNCTION( TestCallable )
        void saveProgress() const;
        void stepAutoPlay( GameSeconds frameTime );
        /** @brief 지금 @p slot 자리의 선택지 정의입니다. 정의가 없는 자리(시작 · 갈림길 · 계속)는 nullptr 입니다. */
        const RunUpgradeDef* findChoiceDef( int32 slot ) const;

    private:
        PROPERTY( Required, Category = "Run", DisplayName = "Rules" )
        SurvivorsRules _rules{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Choose Sound" )
        hashed_string _chooseSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Level Up Sound" )
        hashed_string _levelUpSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Refused Sound" )
        hashed_string _refusedSound;

        BoundAssetRef<RunUpgradeCatalog> _pCatalog;
        PROPERTY( CustomSave )
        SurvivorsRun _run;
        PROPERTY( NoSave )
        float2 _move;
    };
} // namespace sw
