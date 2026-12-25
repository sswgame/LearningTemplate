/**
 * @file BossRaidGameModeComponent.h
 * @brief 레이드 키트(`Game_BossRaid`)의 디렉터 — 출정 준비(직업 · 트라이포드 · 각인 · 보석)와 관문 한 판(`BossRaidEncounter`)을 진행합니다.
 * @details 준비 화면에서 위아래로 칸을 고르고 좌우로 바꾸며, 출정 칸에서 확인하면 판이 열립니다. 토벌하면 `Win`, 전멸하면 `Lose` 로 끝냅니다.
 *          시나리오: `dev/game/automation/boss_raid/`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidBuild.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidEncounter.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidProgress.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/SkillTreeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 준비 화면의 칸 종류입니다. */
    ENUM()
    enum class BossRaidRowKind : uint8
    {
        Gate = 0,
        Class,
        Tripod,
        Engraving,
        Gem,
        Start
    };

    /** @brief 준비 화면의 칸 하나입니다. */
    struct BossRaidRow
    {
        hashed_string   _group{};    ///< 트라이포드 묶음
        int32           _index{ 0 }; ///< 스킬 · 각인 번호
        BossRaidRowKind _kind{ BossRaidRowKind::Gate };
    };

    /**
     * @class BossRaidGameModeComponent
     * @brief 준비 → 관문 → 결과(순위 · 최우수 선수)를 진행합니다.
     */
    REFLECT( Category = "BossRaid", DisplayName = "Boss Raid Game Mode", Tooltip = "Runs a four person raid: pick class, skill branches, engravings and gems, then stagger, counter and survive the boss gimmicks" )
    class SW_KIT_API BossRaidGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit BossRaidGameModeComponent( GameObject& owner );
        ~BossRaidGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 준비 화면의 칸을 @p step 만큼 옮깁니다. */
        void moveRow( int32 step );
        /** @brief 고른 칸의 값을 @p step 방향으로 넘깁니다. */
        void changeRow( int32 step );
        /** @brief 출정 칸에서 판을 엽니다. 다른 칸에서는 아무것도 하지 않습니다. */
        void confirm();
        /** @brief 이동 방향입니다(길이 1 이하). 다음 갱신까지 유지합니다. */
        void setMoveInput( const float2& move ) { _command._move = move; }
        void pressSkill( int32 slot ) { _command._skillSlot = slot; }
        void pressItem( int32 slot ) { _command._itemSlot = slot; }
        void pressIdentity() { _command._bIdentity = true; }
        void pressSummon() { _command._bSummon = true; }

        // ---- 읽기 ----
        bool isAwaitingCommand() const { return isStarted() && isMatchEnded() == false && isAutoPlayOn() == false; }
        bool isAcceptingInput() const override { return isAwaitingCommand(); }
        /** @brief 판이 열렸거나 준비 중이면 true 입니다. */
        bool                     hasRun() const { return _bReady == SW_TRUE; }
        bool                     isPreparing() const { return _bPreparing == SW_TRUE; }
        bool                     isEncounterOpen() const { return hasRun() && _bPreparing == SW_FALSE; }
        const BossRaidEncounter& getEncounter() const { return _encounter; }
        const BossRaidCatalog*   findCatalog() const { return _pCatalog.get(); }
        int32                    getRow() const { return _row; }
        /** @brief 준비 화면의 칸들입니다. */
        vector<BossRaidRow> collectRows() const;
        /** @brief 칸 @p row 의 보일 글입니다. 자리 밖이면 빈 글입니다. */
        string findRowLabel( int32 row ) const;
        /** @brief 끝난 판의 순위 · 최우수 선수 글입니다. 끝나지 않았으면 빈 글입니다. */
        string findResultLine() const;

        FUNCTION( Watch = "BossRaid.Preparing", Tooltip = "1 while the party is choosing its build" )
        optional<int32> findPreparing() const;
        FUNCTION( Watch = "BossRaid.Stage", Tooltip = "BossRaidPhase name of the raid" )
        optional<BossRaidPhase> findStage() const;
        FUNCTION( Watch = "BossRaid.Row", Tooltip = "Selected row of the preparation screen" )
        optional<int32> findRow() const;
        FUNCTION( Watch = "BossRaid.BossHealth", Tooltip = "Boss health ratio, 0 to 1" )
        optional<float32> findBossHealth() const;
        FUNCTION( Watch = "BossRaid.Counters", Tooltip = "Successful counters" )
        optional<int32> findCounterCount() const;
        FUNCTION( Watch = "BossRaid.Staggers", Tooltip = "Times the stagger gauge broke" )
        optional<int32> findStaggerCount() const;
        FUNCTION( Watch = "BossRaid.Gimmicks", Tooltip = "Gimmicks passed" )
        optional<int32> findGimmickCount() const;
        FUNCTION( Watch = "BossRaid.PartsBroken", Tooltip = "Broken or severed boss parts" )
        optional<int32> findBrokenPartCount() const;
        FUNCTION( Watch = "BossRaid.Enraged", Tooltip = "1 after the enrage time" )
        optional<int32> findEnraged() const;
        FUNCTION( Watch = "BossRaid.Rank", Tooltip = "Damage rank of the player, 1 is the highest" )
        optional<int32> findPlayerRank() const;
        FUNCTION( Watch = "BossRaid.Tripods", Tooltip = "Skill branch nodes picked" )
        optional<int32> findTripodCount() const;
        FUNCTION( Watch = "BossRaid.Gold", Tooltip = "Gold earned from weekly gate rewards" )
        optional<int32> findGold() const;
        FUNCTION( Watch = "BossRaid.ItemLevel", Tooltip = "Party item level that gates require" )
        optional<int32> findItemLevel() const;
        FUNCTION( Watch = "BossRaid.Entry", Tooltip = "Whether the selected gate can be entered this week" )
        optional<BossRaidEntryResult> findEntry() const;
        FUNCTION( Watch = "BossRaid.Refusals", Tooltip = "Times a gate refused entry" )
        optional<int32> findRefusalCount() const;

        FUNCTION( DevCommand = "bossraid.reset", Tooltip = "Forget weekly clears, gold and item level" )
        void resetProgress();
        /** @brief 고른 관문을 깬 것으로 적습니다(보상 포함). 시나리오 · 확인이 뒤 관문을 바로 열 때 씁니다. */
        FUNCTION( DevCommand = "bossraid.clear_gate", Tooltip = "Settle the selected gate as cleared this week" )
        void clearSelectedGate();

        FUNCTION( Watch = "BossRaid.Resurrects", Tooltip = "Party revives left in this raid" )
        optional<int32> findRevivesLeft() const;
        FUNCTION( Watch = "BossRaid.Alive", Tooltip = "Living party members" )
        optional<int32> findAliveCount() const;
        FUNCTION( Watch = "BossRaid.PlayerHealth", Tooltip = "Player health ratio, 0 to 1" )
        optional<float32> findPlayerHealth() const;
        FUNCTION( Watch = "BossRaid.Shield", Tooltip = "Share of damage the active identities keep off the party" )
        optional<float32> findShield() const;
        FUNCTION( Watch = "BossRaid.Identity", Tooltip = "Player identity gauge, 0 to 1" )
        optional<float32> findIdentityFill() const;
        FUNCTION( Watch = "BossRaid.SummonGauge", Tooltip = "Summon gauge, 0 to 1" )
        optional<float32> findSummonGauge() const;
        FUNCTION( Watch = "BossRaid.StaggerGauge", Tooltip = "Boss stagger gauge left, 0 to 1" )
        optional<float32> findStaggerGauge() const;
        FUNCTION( Watch = "BossRaid.PartDamage", Tooltip = "Damage piled up on the boss parts" )
        optional<float32> findPartDamage() const;
        FUNCTION( Watch = "BossRaid.AttackScale", Tooltip = "First skill damage of the player over its data value (engravings, branches, gems)" )
        optional<float32> findAttackScale() const;
        FUNCTION( DevCommand = "bossraid.time", Tooltip = "Set the seconds since the raid began" )
        [[nodiscard]] bool setRaidTime( float32 seconds );
        FUNCTION( DevCommand = "bossraid.gimmick", Tooltip = "Cut the boss down to the line of this gimmick id" )
        [[nodiscard]] bool openGimmick( const hashed_string& gimmickID );
        FUNCTION( DevCommand = "bossraid.hurt", Tooltip = "Hit a party member: index damage" )
        [[nodiscard]] bool hurtMember( int32 index, float32 damage );
        FUNCTION( DevCommand = "bossraid.fill_summon", Tooltip = "Fill the summon gauge" )
        [[nodiscard]] bool fillSummonGauge();

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 저장한 진행을 읽고 이번 주로 넘깁니다. */
        void openProgress();
        void saveProgress() const;
        void startRaid();
        /** @brief 걸음 뒤의 일(소리 · 결과 로그 · 끝내기)을 합니다. */
        void settle( BossRaidPhase before, int32 counterCount, int32 staggerCount );

    private:
        PROPERTY( Category = "Run", DisplayName = "Seed" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Required, Category = "Run", DisplayName = "Skill Trees", Tooltip = "Skill tree catalog whose trees hold the tripod nodes" )
        AssetRef<SkillTreeCatalog> _tripodTreePath{};
        PROPERTY( Category = "Match", DisplayName = "Auto Play Interval", Tooltip = "Time before auto play leaves the preparation screen", Min = 0.01, Units = s )
        Duration _autoPlayInterval{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Required, Category = "Sound", DisplayName = "Choose Sound" )
        hashed_string _chooseSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Counter Sound" )
        hashed_string _counterSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Stagger Sound" )
        hashed_string _staggerSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Gimmick Sound" )
        hashed_string _gimmickSound{};

        BoundAssetRef<BossRaidCatalog>     _pCatalog;
        shared_ptr<const SkillTreeCatalog> _pTrees;
        PROPERTY( CustomState )
        BossRaidEncounter _encounter;
        PROPERTY( CustomState )
        BossRaidBuild _build;
        PROPERTY( RuntimeState )
        Countdown _autoPlayTimer{};
        PROPERTY( Transient )
        BossRaidProgress _progress{}; ///< 판 상태가 아니라 저장 파일에 남는 누적 진행
        PROPERTY( RuntimeState )
        int32 _refusalCount{ 0 };
        PROPERTY( CustomState )
        int32 _row;
        PROPERTY( CustomState )
        int32 _gateIndex;
        PROPERTY( Transient )
        BossRaidCommand _command;
        PROPERTY( Transient )
        uint8 _bReady : 1;
        PROPERTY( CustomState )
        uint8                  _bPreparing : 1;
        [[maybe_unused]] uint8 _reserved   : 6;
    };
} // namespace sw
