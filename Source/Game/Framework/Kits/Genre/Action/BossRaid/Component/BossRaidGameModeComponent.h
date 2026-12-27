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
#include "Core/Container/array.h"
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
#include "Game/Framework/Runtime/Base/Network/NetPoseTrack.h"
#include "Game/Framework/Runtime/Base/Network/NetSelfPose.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct BossRaidMemberInput;
    struct BossRaidSnapshot;

    /** @brief 준비 화면의 칸 종류입니다. */
    ENUM()
    enum class BossRaidRowKind : uint8
    {
        Gate = 0,
        Class,
        Tripod,
        Engraving,
        Gem,
        Start,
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

        // ---- 여러 사람(호스트의 판이 정본, `BossRaidSnapshot.h`) ----
        /** @brief 호스트: 지금 판을 @p outSnapshot 의 상태 바이트로 씁니다. 판이 열리지 않았거나 바이트가 상한을 넘으면 false 입니다. */
        [[nodiscard]] bool tryMakeHostSnapshot( BossRaidSnapshot& outSnapshot );
        /** @brief 호스트: 공격대원마다 그 자리가 치른 예측 틱(`NetInputAck::computeTick`)입니다. 0 은 원격 입력을 받지 않은 자리입니다. */
        vector<uint32> makeInputAcks() const;
        /**
         * @brief 클라이언트: 호스트의 판 @p snapshot 을 이 판에 덮고, 넘어간 단계의 소리 · 결과 · 이번 주 보상을 이쪽에서 치릅니다.
         * @details 데이터와 맞지 않는 판은 버리고 false 입니다. 받아들인 뒤로 이 판은 호스트를 따른다 — 준비 화면 조작(`moveRow` · `changeRow` · `confirm`)을 받지 않는다.
         *          들어왔을 때 이미 끝나 있던 판은 결과만 보이고 보상을 치르지 않는다(끝나는 걸음을 함께 본 사람만 받는다). 자리를 못 받아 구경하는 사람도 받지 않는다.
         *          규칙 상태는 받은 그대로이고, 공격대 · 보스의 자리는 표본으로 모아 이어 그린다(`followServerClock`). @p sendInterval 은 호스트가 보내는 간격이다.
         */
        [[nodiscard]] bool applyHostSnapshot( const BossRaidSnapshot& snapshot, Duration sendInterval );
        /** @brief 클라이언트: 그리는 시각을 월드 서버 시계에 맞춥니다. 새 판이 오지 않은 프레임에도 부릅니다. */
        void followServerClock();
        /** @brief 클라이언트: 호스트에 마지막으로 보낸 조작 @p sent 를 내 공격대원의 그리는 자리에 바로 적용합니다. 보낸 뒤 프레임마다 부릅니다. 규칙 상태는 받은 판 그대로입니다. */
        void predictLocalMember( GameSeconds frameTime, const BossRaidMemberInput& sent );
        /** @brief 호스트: 원격 사람의 조작 @p input 을 공격대원 @p memberIndex 에 겁니다. 자동 플레이면 동료 판단에 돌려줍니다. 0 번과 범위 밖은 받지 않습니다. */
        void applyMemberInput( int32 memberIndex, const BossRaidMemberInput& input );
        /** @brief 호스트: 원격 사람이 떠난 공격대원을 동료 판단에 돌려줍니다. */
        void releaseMember( int32 memberIndex );
        /** @brief 클라이언트: 지금까지 모인 이쪽 조작입니다. 누름은 남아 있으므로 보낸 뒤 `clearMemberPresses` 로 비웁니다. */
        BossRaidMemberInput makeMemberInput() const;
        /** @brief 클라이언트: 호스트에 보낸 누름을 비웁니다(이동은 다음 입력까지 남는다). */
        void clearMemberPresses() { _command.clearPresses(); }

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
        /** @brief 이 기계의 사람이 맡은 공격대원입니다. 혼자 하는 판과 호스트는 0 이고, 호스트를 따르는 판은 호스트가 준 자리입니다(자리를 못 받았으면 0 번을 본다). */
        int32 getLocalMember() const { return _localMember; }
        /** @brief 공격대원 @p index 를 그릴 자리입니다. 호스트를 따르는 판은 받은 표본 사이를 이은 자리이고(내 공격대원은 예측한 자리), 스스로 돌리는 판은 규칙의 자리입니다. 아래 둘도 같습니다. */
        float2 computeShownMemberPosition( int32 index ) const;
        float2 computeShownBossPosition() const;
        float2 computeShownBossFacing() const;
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
        FUNCTION( Watch = "BossRaid.RemoteMembers", Tooltip = "Party members driven by remote people instead of the ally AI" )
        optional<int32> findRemoteMemberCount() const;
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
        /** @brief 받은 표본 사이를 이은 공격대원 @p index 의 자리입니다. 표본이 없으면 규칙의 자리입니다. */
        float2 computeTrackedMemberPosition( int32 index ) const;
        /** @brief 저장한 진행을 읽고 이번 주로 넘깁니다. */
        void openProgress();
        void saveProgress() const;
        void startRaid();
        /** @brief 걸음 뒤의 일(소리 · 결과 로그 · 끝내기)을 합니다. */
        void settle( BossRaidPhase before, int32 counterCount, int32 staggerCount );
        /** @brief `serializeGameState` 의 몸통입니다. 쓰기는 `io.isOk()`, 읽기는 읽은 판을 받아들였을 때만 true 입니다(데이터와 맞지 않으면 버리고 그대로 둔다). */
        bool serializeRaid( StateIO& io );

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
        NetPoseTrack _hostTrack{}; ///< 클라이언트: 호스트가 보낸 공격대 · 보스 자세
        PROPERTY( Transient )
        NetSelfPose _selfPose{}; ///< 클라이언트: 내 공격대원의 예측 자리
        PROPERTY( Transient )
        array<NetInputAck, BossRaidEncounter::kPartySize> _arrInputAck{}; ///< 호스트: 원격 공격대원의 입력을 어디까지 치렀는가
        PROPERTY( Transient )
        int32 _localMember; ///< `getLocalMember`
        PROPERTY( Transient )
        uint8 _bReady : 1;
        PROPERTY( CustomState )
        uint8 _bPreparing : 1;
        PROPERTY( Transient )
        uint8 _bFollowingHost : 1; ///< 호스트의 판을 받았다(`applyHostSnapshot`) — 준비 화면 조작을 받지 않는다
        PROPERTY( Transient )
        uint8 _bSpectator : 1; ///< 호스트가 자리를 주지 않아 구경만 한다 — 보상을 받지 않는다
        PROPERTY( Transient )
        uint8                  _bInputServed : 1; ///< 클라이언트: 마지막 표본에서 호스트가 내 입력으로 내 공격대원을 몰았다. 아니면 동료 판단이 몬다
        [[maybe_unused]] uint8 _reserved     : 3;
    };
} // namespace sw
