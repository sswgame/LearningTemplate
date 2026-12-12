/**
 * @file JRPGGameModeComponent.h
 * @brief 클래식 JRPG 키트(`Game_ClassicJRPG`)의 디렉터 — 길 하나를 걸어 걸음 조우 전투를 넘고 길 끝의 보스를 이기는 한 판을 진행합니다.
 *        키트의 파티(`JRPGParty`) · 걸음 조우(`JRPGEncounterWalker`) · 전투(`JRPGBattle`)를 씬 데이터로 열고 명령으로 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈
 *          (`Game_Client_ClassicJRPG` 의 `JRPGAvatarComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          전투는 살아 있는 멤버마다 명령을 하나씩 받는다(`submitCommand`). 판정 창(`_listTimingWindow`)을 적은 판은 마지막 명령 뒤에 타이밍 단계가 열려 공격하는 멤버마다 한 번,
 *          적의 공격에 한 번 누를 때를 받고(`submitTiming`) 라운드를 돌린다. 창이 없는 판은 마지막 명령이 바로 라운드를 돌린다.
 *          쉼터에서는 돈을 내고 쉬며 쓰러진 멤버를 일으키고 전직한다(`submitClassChange`). 장비는 걷는 동안 가방에서 낀다(`submitEquip`). 자동 플레이(`isAutoPlayOn`)도 같은 명령을 쓴다.
 *          보스를 이기면 승리, 파티가 모두 쓰러지면 패배다. 판이 끝나면 `_resultHoldSeconds` 뒤 미니게임을 끝내고(디렉터 계약 ③) 번 돈을 결과 값으로 낸다.
 *          장르 완결 루프 시나리오: `game/classicjrpg/automation/classicjrpg_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGBattle.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGParty.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 클래식 JRPG 판의 진행 단계입니다(감시 값 `JRPG.Phase` 의 수). 승패는 베이스의 결과(`getMatchResult`, 감시 값 `JRPG.Result`)다. */
    ENUM()
    enum class JRPGGamePhase : uint8
    {
        Explore = 0, ///< 길을 걷는다
        Battle,      ///< 전투 명령을 기다린다
        Timing       ///< 전투 중 — 타이밍 공격 · 방어의 누름을 받는다
    };
} // namespace sw

namespace sw
{
    /**
     * @class JRPGGameModeComponent
     * @brief 걷기(걸음 조우) ↔ 전투(멤버마다 명령 하나) → 길 끝의 보스 → 승리 · 패배를 명령으로 진행합니다.
     */
    REFLECT( Category = "ClassicJRPG", DisplayName = "JRPG Game Mode", Tooltip = "Runs one ClassicJRPG trail: step encounters, round battles from commands and the boss at the end" )
    class SW_KIT_API JRPGGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        JRPGGameModeComponent();
        ~JRPGGameModeComponent() override;

        void serializeGameState( StateIO& io ) override;

        // ---- 명령(게임 스레드) ----
        /** @brief 걷는 축을 넘깁니다. 다음 걸음이 쓰고 마지막 값으로 덮습니다. 걷는 단계가 아니면 받지 않고 false 입니다. */
        [[nodiscard]] bool submitMove( float2 move );
        /**
         * @brief 명령을 기다리는 멤버(`findCommandMember`)의 이번 라운드 명령을 정합니다. 살아 있는 마지막 멤버의 명령이면 라운드를 돌립니다.
         * @return 명령을 기다리지 않거나 쓸 수 없는 명령(MP 부족, 모르는 주문, 없는 대상)이면 아무것도 바꾸지 않고 false 입니다.
         */
        [[nodiscard]] bool submitCommand( const JRPGCommand& command );
        /** @brief 이번 전투에서 도망칩니다. 전투 중이 아니거나 보스전이면 false 입니다. 도망에 실패하면 적만 움직이고 true 입니다(명령은 썼다). */
        [[nodiscard]] bool submitFlee();
        /** @brief 쉼터에서 쉽니다 — 쓰러진 멤버를 일으키고(멤버마다 교회 값) 모두 회복합니다(여관 값). 쉼터 밖이거나 돈이 모자라면 false 입니다. */
        [[nodiscard]] bool submitRest();
        /** @brief 타이밍 단계의 지금 누를 때에 누릅니다. 공격 차례면 추가 타격, 막기 차례면 피해 줄이기를 노린다. 타이밍 단계가 아니면 false 입니다. */
        [[nodiscard]] bool submitTiming();
        /** @brief 걷는 동안 가방의 장비 하나를 그것을 받는 빈 칸이 있는 첫 멤버에게 낍니다. 낄 것이 없거나 걷는 단계가 아니면 false 입니다. */
        [[nodiscard]] bool submitEquip();
        /** @brief 쉼터에서 @p memberIndex 를 쉼터의 직업(`_restClass`)으로 바꿉니다. 쉼터 밖이거나 레벨 · 아이템이 모자라면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool submitClassChange( int32 memberIndex );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 이 판의 카탈로그입니다. 열기 전이면 nullptr 입니다. */
        const JRPGCatalog* findCatalog() const { return _pCatalog.get(); }
        const JRPGParty&   getParty() const { return _party; }
        const JRPGBattle&  getBattle() const { return _battle; }
        JRPGGamePhase      getGamePhase() const { return _phase; }
        /** @brief 전투 중(명령 · 타이밍)이면 true 입니다. */
        bool isInBattle() const { return _phase == JRPGGamePhase::Battle || _phase == JRPGGamePhase::Timing; }
        /** @brief 판이 열렸고 자동 플레이가 아니라 플레이어의 명령을 받으면 true 입니다. */
        bool isAcceptingInput() const override { return isMatchInProgress() && isAutoPlayOn() == false; }
        FUNCTION( Watch = "JRPG.Phase", Tooltip = "JRPGGamePhase name of the JRPG game" )
        JRPGGamePhase getPhase() const { return _phase; }
        /** @brief 판의 결과입니다(베이스 `getMatchResult`). 감시 값 이름이 키트마다 달라 키트 형식에 다시 단다. */
        FUNCTION( Watch = "JRPG.Result", Tooltip = "MatchResult name of the JRPG game" )
        MatchResult getResult() const { return getMatchResult(); }
        /** @brief 명령을 기다리는 멤버 번호입니다. 전투 중이 아니면 비어 있습니다. */
        [[nodiscard]] optional<int32> findCommandMember() const;
        /** @brief 명령을 기다리는 멤버 번호입니다(감시 값). 기다리지 않으면 -1 입니다. */
        FUNCTION( Watch = "JRPG.CommandMember", Tooltip = "Party member whose battle command is awaited (-1 = none)" )
        int32 getCommandMember() const;
        /** @brief 지금 전투에서 살아 있는 적 수입니다. 전투 중이 아니면 0 입니다. */
        FUNCTION( Watch = "JRPG.EnemiesAlive", Tooltip = "Living enemies of the current battle (0 outside a battle)" )
        int32 getEnemiesAlive() const;
        FUNCTION( Watch = "JRPG.BattleRound", Tooltip = "Rounds resolved in the current or last battle" )
        int32 getBattleRound() const { return _battle.getRound(); }
        /** @brief 타이밍 단계의 차례(멤버 번호, 멤버 수와 같으면 막기)입니다(감시 값). 타이밍 단계가 아니면 -1 입니다. */
        FUNCTION( Watch = "JRPG.TimingStep", Tooltip = "Timed swing awaited (member index, member count = block, -1 = none)" )
        int32 getTimingStep() const;
        /** @brief 누를 때까지의 비율입니다(1 이면 지금 누른다). */
        float32 computeTimingRatio() const;
        /** @brief 이 판에서 맞힌 타이밍 공격 · 방어 수입니다. */
        int32 getTimedCount() const { return _timedCount; }
        /** @brief 맨 앞 멤버의 공격력(힘 + 장비)입니다(감시 값). */
        FUNCTION( Watch = "JRPG.LeaderAttack", Tooltip = "Attack of the first party member (strength and gear)" )
        int32 getLeaderAttack() const { return _party.computeAttack( 0 ); }
        /** @brief 이 판에서 전직한 수입니다. */
        int32 getClassChangeCount() const { return _classChangeCount; }
        FUNCTION( Watch = "JRPG.Gold", Tooltip = "Gold held by the party" )
        int32 getGold() const;
        /** @brief 파티 맨 앞 멤버의 HP · 경험치입니다(감시 값). 판이 열리기 전이면 0 입니다. */
        FUNCTION( Watch = "JRPG.LeaderHP", Tooltip = "HP of the first party member" )
        int32 getLeaderHP() const;
        FUNCTION( Watch = "JRPG.LeaderXP", Tooltip = "Experience of the first party member" )
        int32            getLeaderXP() const;
        AbsolutePosition getPlayerPosition() const { return toAbsolute( _playerPosition ); }
        AbsolutePosition getGoalPosition() const { return toAbsolute( _goalPosition ); }
        AbsolutePosition getRestPosition() const { return toAbsolute( _restPosition ); }
        FUNCTION( Watch = "JRPG.PlayerX", Tooltip = "Absolute ground-plane X (m) of the party" )
        float32 getPlayerX() const { return _playerPosition._x; }
        /** @brief 쉼터를 쓸 수 있는 거리 안이면 true 입니다. */
        bool isNearRest() const { return isNear( _restPosition ); }

        [[nodiscard]] bool readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const override;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        /** @brief 번 돈(지갑 - 시작 돈)을 냅니다. 패배한 판은 내지 않습니다. */
        void collectMinigameResult( vector<MinigameResultValue>& outListValue ) const override;

    private:
        /** @brief 타이밍 단계에서 받은 누름을 전투에 답합니다(라운드를 돌리는 동안만 산다). */
        class TimingInput;

        /** @brief 땅 평면 자리를 절대 자리로 바꿉니다(시뮬레이션은 높이를 모른다). */
        static AbsolutePosition toAbsolute( const float2& position ) { return AbsolutePosition{
            float3{ position._x, 0.0f, position._y }
 }; }
        /** @brief 씬 데이터(영웅 · 지역 · 보스)를 카탈로그로 봅니다. 모르는 id 가 있거나 비었으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateSetup() const;
        /** @brief 씬 데이터의 영웅으로 파티를 엽니다. */
        [[nodiscard]] bool initializeParty();
        bool               isNear( const float2& target ) const;
        void               updateExplore( float32 deltaTime );
        /** @brief 자동 플레이 — 장비를 끼고, 쉼터를 지나며 쉬고, 길 끝으로 걷고, 첫 산 적을 공격하고, 누를 때에 누릅니다. */
        void updateAutoPlay();
        /** @brief 가방에서 지금 낄 수 있는 첫 장비(가방 칸)와 낄 멤버입니다. 없으면 false 입니다. */
        [[nodiscard]] bool findNextGear( int32& outMemberIndex, int32& outBagSlot ) const;
        /** @brief 멤버의 이번 라운드 명령이 타이밍 공격이면 true 입니다. 멤버 수와 같은 차례(막기)는 늘 true 입니다. */
        bool isTimingStep( int32 step ) const;
        /** @brief @p firstStep 부터 다음 누를 때로 갑니다. 남지 않았으면 라운드를 돌립니다. */
        void advanceTiming( int32 firstStep );
        void updateTiming( float32 deltaTime );
        void resolveRound();
        /** @brief 적 무리로 전투를 열고 첫 멤버의 명령을 기다립니다. */
        void startBattle( const vector<hashed_string>& listEnemyID, bool bBoss );
        /** @brief @p firstMember 부터 살아 있는 첫 멤버입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findLivingMember( int32 firstMember ) const;
        /** @brief 전투 알림의 소리를 쌓습니다 — 멤버의 공격 · 주문은 직업 · 주문 표의 소리, 나머지는 이 판의 이벤트다. */
        void queueBattleSound( const JRPGBattleEvent& event );
        /** @brief 라운드 뒤: 알림을 로그로 내고 승패를 정합니다. */
        void settleBattle();
        /** @brief 파티가 낸 알림(레벨 · 배움 · 전직 · 휴식)을 소리와 로그로 알립니다. 파티를 바꾼 명령과 전투 뒤에 부릅니다. */
        void reportPartyEvents();
        /** @brief 판을 @p result(`Win` · `Lose`)로 끝내고 결과를 보여 주는 시간을 셉니다. */
        void finishGame( MatchResult result );

    private:
        PROPERTY( Category = "Party", DisplayName = "Heroes", Tooltip = "Class ids (catalog) of the party, one member each" )
        vector<CatalogKey<JRPGClassDef>> _listHero{};
        PROPERTY( Category = "Trail", DisplayName = "Area", Tooltip = "Encounter area (catalog) rolled on every step" )
        CatalogKey<JRPGAreaDef> _area{};
        PROPERTY( Category = "Trail", DisplayName = "Boss", Tooltip = "Enemy ids (catalog) waiting at the goal" )
        vector<CatalogKey<JRPGEnemyDef>> _listBoss{};
        PROPERTY( Category = "Trail", DisplayName = "Start", Tooltip = "Absolute ground-plane position (X, Z) the party starts at" )
        float2 _startPosition{ 0.0f, 0.0f };
        PROPERTY( Category = "Trail", DisplayName = "Goal", Tooltip = "Absolute ground-plane position (X, Z) of the boss" )
        float2 _goalPosition{ 12.0f, 0.0f };
        PROPERTY( Category = "Trail", DisplayName = "Rest", Tooltip = "Absolute ground-plane position (X, Z) of the inn" )
        float2 _restPosition{ 0.0f, 2.0f };
        PROPERTY( Category = "Trail", DisplayName = "Trail Min", Tooltip = "Lowest ground-plane corner the party can walk to" )
        float2 _trailMin{ -2.0f, -3.0f };
        PROPERTY( Category = "Trail", DisplayName = "Trail Max", Tooltip = "Highest ground-plane corner the party can walk to" )
        float2 _trailMax{ 14.0f, 3.0f };
        PROPERTY( Category = "Trail", DisplayName = "Use Radius", Tooltip = "Distance at which the inn and the boss react", Min = 0.1, Units = m )
        float32 _useRadius{ 1.0f };
        PROPERTY( Category = "Trail", DisplayName = "Move Speed", Min = 0.0, Units = "m/s" )
        float32 _moveSpeed{ 4.0f };
        PROPERTY( Category = "Trail", DisplayName = "Body Radius", Tooltip = "Radius of the walking body against the static bodies of the scene", Min = 0.05, Units = m )
        float32 _bodyRadius{ 0.3f };
        PROPERTY( Category = "Trail", DisplayName = "Step Length", Tooltip = "Distance walked per encounter step", Min = 0.1, Units = m )
        float32 _stepLength{ 1.0f };
        PROPERTY( Category = "Battle", DisplayName = "Battle Settings" )
        JRPGBattleRules _battleSettings{};
        PROPERTY( Category = "Timing", DisplayName = "Timing Windows", Tooltip = "Windows that count as a timed hit or block; empty = rounds run without timing" )
        vector<TimingWindow> _listTimingWindow{};
        PROPERTY( Category = "Timing", DisplayName = "Timing Target", Tooltip = "Time after a swing starts at which to press", Min = 0.0, Units = s )
        Duration _timingTargetSeconds{ Duration::fromMilliseconds( 400 ) };
        PROPERTY( Category = "Timing", DisplayName = "Timing Duration", Tooltip = "Time one swing waits for the press", Min = 0.1, Units = s )
        Duration _timingDurationSeconds{ Duration::fromMilliseconds( 700 ) };
        PROPERTY( Category = "Battle", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 7 };
        PROPERTY( Category = "Economy", DisplayName = "Start Gold", Min = 0 )
        int32 _startGold{ 0 };
        PROPERTY( Category = "Economy", DisplayName = "Inn Price", Tooltip = "Gold per living member to rest", Min = 0 )
        int32 _innPrice{ 4 };
        PROPERTY( Category = "Economy", DisplayName = "Revive Price", Tooltip = "Gold per level to revive a fallen member", Min = 0 )
        int32 _revivePrice{ 10 };
        PROPERTY( Category = "Equipment", DisplayName = "Start Items", Tooltip = "Item ids (item catalog) in the bag at the start; gear is equipped from here and a class change may need one" )
        vector<CatalogKey<ItemDef>> _listStartItem{};
        PROPERTY( Category = "Equipment", DisplayName = "Bag Slots", Min = 1 )
        int32 _bagSlotCount{ 8 };
        PROPERTY( Category = "Class", DisplayName = "Rest Class", Tooltip = "Class (catalog) taught at the inn; empty = no class change" )
        CatalogKey<JRPGClassDef> _restClass{};
        PROPERTY( Category = "Class", DisplayName = "Class Change Level", Tooltip = "Lowest level that may change class", Min = 1 )
        int32 _classChangeLevel{ JRPGParty::kClassChangeMinLevel };
        PROPERTY( Required, Category = "Sound", DisplayName = "JRPGBattleEventKind Sounds", Tooltip = "Sound event per JRPGBattleEventKind; an empty value is silent (every key must be written)" )
        EnumArray<JRPGBattleEventKind, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound", Tooltip = "Sound event when an enemy damages the party" )
        hashed_string _hurtSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Encounter Sound" )
        hashed_string _encounterSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Heal Sound" )
        hashed_string _healSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Level Up Sound" )
        hashed_string _levelUpSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Equip Sound" )
        hashed_string _equipSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Learned Sound" )
        hashed_string _learnedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Class Change Sound" )
        hashed_string _classChangeSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Rest Sound" )
        hashed_string _restSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Won Sound" )
        hashed_string _wonSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Lost Sound" )
        hashed_string _lostSound;

        BoundAssetRef<JRPGCatalog> _pCatalog;
        BoundAssetRef<ItemCatalog> _pItemCatalog;
        PROPERTY( CustomState )
        Inventory _bag; ///< 이 판의 가방(파티가 빌린다)
        PROPERTY( Transient )
        TimingJudge _judge; ///< 판정 창(전투가 빌린다). `startGame` 이 설정 창으로 세운다
        PROPERTY( CustomState )
        JRPGParty _party;
        PROPERTY( RuntimeState )
        Wallet _wallet{}; ///< 이 판의 돈(파티가 빌린다) — 결과 값으로만 바탕 판에 나간다
        PROPERTY( CustomState )
        JRPGEncounterWalker _walker;
        PROPERTY( CustomState )
        JRPGBattle _battle;
        PROPERTY( Transient )
        vector<JRPGBattleEvent> _listBattleEvent;
        PROPERTY( Transient )
        vector<JRPGPartyEvent> _listPartyEvent;
        PROPERTY( RuntimeState )
        float2 _playerPosition{ 0.0f, 0.0f };
        PROPERTY( Transient )
        float2 _commandMove; ///< 마지막 입력 명령의 이동 축 — 클라이언트가 프레임마다 덮는 입력이라 싣지 않는다
        PROPERTY( RuntimeState )
        RateAccumulator _stride{}; ///< 다음 걸음까지 걸은 몫(걸음 단위, 0 이상 1 미만 — 상태 코덱이 밖의 값 · NaN 을 거절한다)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _commandMember{ 0 }; ///< 전투 중 명령을 기다리는 멤버
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.BattleCount", Tooltip = "Battles opened in this run" )
        int32 _battleCount{ 0 }; ///< 연 전투 수 — 전투마다의 난수 시드가 된다(저장을 거쳐도 같은 전투가 나온다)
        PROPERTY( RuntimeState )
        vector<float32> _listTimingOffset{}; ///< 타이밍 차례마다 누른 시각 - 누를 때(초)
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        vector<uint8> _listTimingPressed{}; ///< 그 차례에 눌렀다
        PROPERTY( RuntimeState, Min = 0.0, Watch = "JRPG.TimingElapsed", Tooltip = "Seconds since the awaited swing started" )
        float32 _timingElapsed{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _timingStep{ 0 }; ///< 지금 차례(멤버 번호, 멤버 수와 같으면 막기)
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.TimedCount", Tooltip = "Timed hits and blocks landed in this run" )
        int32 _timedCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "JRPG.ClassChanges", Tooltip = "Class changes in this run" )
        int32 _classChangeCount{ 0 };
        PROPERTY( RuntimeState )
        JRPGGamePhase _phase{ JRPGGamePhase::Explore };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bBossBattle{ SW_FALSE };
    };
} // namespace sw
