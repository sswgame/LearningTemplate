/**
 * @file SurvivorsGameModeComponent.h
 * @brief 서바이버 키트(`Game_Survivors`)의 디렉터 — 한 판(`SurvivorsRun`)을 진행합니다.
 * @details 명령은 `choose(자리)` · `reroll()` · `banish(자리)` · `setMoveInput` 넷이다. 죽으면 준비 화면으로 돌아가 영구 강화를 사고 다시 시작하며(미니게임은 계속),
 *          마지막 구간을 버티면 `win` 으로 끝낸다. 영구 강화 · 조건 · 인연 · 금화 · 죽은 횟수는 계정 진행 파일(`RunAccountProgress`)에 남아 다음에 이어진다.
 *          시나리오: `dev/game/automation/survivors/night_swarm.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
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
        /** @brief 저장한 계정 진행을 지우고 준비 화면을 새로 엽니다. */
        FUNCTION( DevCommand = "survivors.reset_progress", Tooltip = "Forget permanent upgrades, conditions, gold and deaths" )
        void resetProgress();
        /** @brief 지금 판을 버리고 저장한 계정 진행을 다시 읽어 준비 화면을 엽니다. */
        FUNCTION( DevCommand = "survivors.reload_progress", Tooltip = "Reopen the preparation from the saved account progress" )
        void reloadProgress();
        /** @brief 금화를 더해 저장합니다(시나리오 · 확인용). */
        FUNCTION( DevCommand = "survivors.grant_gold", Tooltip = "Add gold to the account progress" )
        void grantGold( int32 amount );
        [[nodiscard]] FUNCTION( DevCommand = "survivors.seed", Tooltip = "Reopen the preparation with another run seed (picks the branching map)" ) bool devSetSeed( int32 seed );
        [[nodiscard]] FUNCTION( DevCommand = "survivors.take", Tooltip = "Take an upgrade a number of times without a level up" ) bool devTake( const hashed_string& upgradeID, int32 rankCount );
        [[nodiscard]] FUNCTION( DevCommand = "survivors.end_segment", Tooltip = "Fill the time of the current segment" ) bool devEndSegment();
        [[nodiscard]] FUNCTION( DevCommand = "survivors.hurt", Tooltip = "Take health from the player" ) bool devHurt( float32 damage );
        [[nodiscard]] FUNCTION( DevCommand = "survivors.spawn", Tooltip = "Put a ring of enemies around the player at a distance (m)" ) bool devSpawn( int32 count, float32 distance );

        // ---- 읽기 ----
        bool isAwaitingCommand() const { return isStarted() && isMatchEnded() == false && isAutoPlayOn() == false; }
        bool isAcceptingInput() const override { return isAwaitingCommand(); }
        /** @brief 판이 열렸으면 true 입니다. */
        bool                hasRun() const { return _bReady == SW_TRUE; }
        const SurvivorsRun& getRun() const { return _run; }
        int32               getMaxEnemyCount() const { return _rules._maxEnemyCount; }
        /** @brief 지금 @p slot 자리의 이름입니다(정의가 없으면 그 자리의 id — 시작 · 갈림길 종류 · 계속). 자리 밖이면 빈 글입니다. */
        string findSlotLabel( int32 slot ) const;
        /** @brief 쓰러진 동안 보일 대사입니다. 그 밖이면 빈 글입니다. */
        string findDialogueLine() const;
        /** @brief 지금 @p slot 자리의 선택지 정의입니다. 정의가 없는 자리(시작 · 갈림길 · 계속)는 nullptr 입니다. */
        const RunUpgradeDef* findChoiceDef( int32 slot ) const;

        FUNCTION( Watch = "Survivors.Phase", Tooltip = "SurvivorsPhase name of the run" )
        optional<SurvivorsPhase> findPhase() const;
        FUNCTION( Watch = "Survivors.Level", Tooltip = "Level in this run" )
        optional<int32> findLevel() const;
        FUNCTION( Watch = "Survivors.Kills", Tooltip = "Kills in this run" )
        optional<int32> findKillCount() const;
        FUNCTION( Watch = "Survivors.Enemies", Tooltip = "Enemies alive" )
        optional<int32> findEnemyCount() const;
        FUNCTION( Watch = "Survivors.Deaths", Tooltip = "Deaths since the director started" )
        optional<int32> findDeathCount() const;
        FUNCTION( Watch = "Survivors.Keepsake", Tooltip = "Rank of the equipped keepsake, 0 when none" )
        optional<int32> findKeepsakeRank() const;
        FUNCTION( Watch = "Survivors.Gold", Tooltip = "Gold of the account" )
        optional<int32> findGold() const;
        FUNCTION( Watch = "Survivors.Heat", Tooltip = "Heat of the difficulty conditions that are on" )
        optional<int32> findHeat() const;
        FUNCTION( Watch = "Survivors.Choices", Tooltip = "Choices in the current phase" )
        optional<int32> findChoiceCount() const;
        FUNCTION( Watch = "Survivors.PlayerHealth", Tooltip = "Health of the player" )
        optional<float32> findPlayerHealth() const;
        FUNCTION( Watch = "Survivors.EnemyHealth", Tooltip = "Health of the oldest enemy alive, none without enemies" )
        optional<float32> findEnemyHealth() const;
        FUNCTION( Watch = "Survivors.Floor", Tooltip = "Floor of the current segment (0 = first)" )
        optional<int32> findFloor() const;
        FUNCTION( Watch = "Survivors.NodeType", Tooltip = "Branch kind of the current segment" )
        optional<hashed_string> findNodeType() const;
        FUNCTION( Watch = "Survivors.Rerolls", Tooltip = "Rerolls left in this run" )
        optional<int32> findRerollCount() const;
        FUNCTION( Watch = "Survivors.Banishes", Tooltip = "Banishes left in this run" )
        optional<int32> findBanishCount() const;
        FUNCTION( Watch = "Survivors.Rank", Tooltip = "Rank in this run of the upgrade given as key" )
        optional<int32> findRank( const hashed_string& upgradeID ) const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 단계가 바뀐 뒤의 일(소리 · 죽음 대사 · 승리 종료)을 합니다. */
        void settle( SurvivorsPhase before );
        /** @brief 저장한 계정 진행을 지금 판에 얹습니다. */
        void openProgress();
        /** @brief 계정 진행을 파일에 씁니다(읽기를 거절한 파일은 덮지 않는다). */
        void saveProgress() const;
        void stepAutoPlay( GameSeconds frameTime );

    private:
        PROPERTY( Required, Category = "Run", DisplayName = "Rules" )
        SurvivorsRules _rules{};
        PROPERTY( Category = "Run", DisplayName = "Seed" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Category = "Match", DisplayName = "Auto Play Interval", Tooltip = "Time between two auto play picks", Min = 0.01, Units = s )
        Duration _autoPlayInterval{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Required, Category = "Sound", DisplayName = "Choose Sound" )
        hashed_string _chooseSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Level Up Sound" )
        hashed_string _levelUpSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Refused Sound" )
        hashed_string _refusedSound;

        BoundAssetRef<RunUpgradeCatalog> _pCatalog;
        PROPERTY( CustomState )
        SurvivorsRun _run;
        PROPERTY( RuntimeState )
        Countdown _autoPlayTimer{};
        PROPERTY( Transient )
        float2 _move;
        PROPERTY( Transient )
        uint8 _bReady : 1;
        PROPERTY( Transient )
        uint8                  _bKeepProgress : 1;
        [[maybe_unused]] uint8 _reserved      : 6;
    };
} // namespace sw
